// The frame core's test entry points in the host build (plan-vector K7), for :mapcorecheck's MT/frame tests on the JVM:
// the counts of the frame drawn over render packs, for a camera state and a theme block as the app writes them
// (jni/TestFrame.hpp's host_frame::draw, whose pixels and owner map jni/TestCases.cpp hands out). They bind to the
// Kotlin object app.atlas.mapcorecheck.frame.FrameHost by JNI's names; nothing of them is in the phone's library.
#include "jni/TestFrame.hpp"

#include "frame/Counters.hpp"
#include "frame/FrameBuilder.hpp"
#include "frame/PassRegistry.hpp"
#include "frame/Ranks.hpp"
#include "fx/FieldCache.hpp"
#include "gpu/Device.hpp"
#include "gpu/Frames.hpp"
#include "gpu/Instance.hpp"
#include "gpu/Offscreen.hpp"
#include "gpu/PipelineCache.hpp"
#include "passes/Walls.hpp"
#include "scene/World.hpp"
#include "style/CameraState.hpp"
#include "style/Theme.hpp"
#include "tiles/Error.hpp"

#include <jni.h>

#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

/// The layout version of these entry points; FrameHost refuses another.
constexpr jint test_frame_abi = 2;

std::string string_of(JNIEnv* env, jstring s) {
    const char* chars = env->GetStringUTFChars(s, nullptr);
    std::string out = chars != nullptr ? chars : "";
    env->ReleaseStringUTFChars(s, chars);
    return out;
}

jstring text(JNIEnv* env, const std::string& s) { return env->NewStringUTF(s.c_str()); }

/// A direct ByteBuffer's bytes, or an empty span after throwing IllegalArgumentException.
std::span<const std::byte> bytes_of(JNIEnv* env, jobject buffer) {
    void* p = buffer != nullptr ? env->GetDirectBufferAddress(buffer) : nullptr;
    const jlong n = buffer != nullptr ? env->GetDirectBufferCapacity(buffer) : -1;
    if (p == nullptr || n < 0) {
        env->ThrowNew(env->FindClass("java/lang/IllegalArgumentException"), "a direct ByteBuffer is needed");
        return {};
    }
    return {static_cast<const std::byte*>(p), static_cast<std::size_t>(n)};
}

/// Why the last frame drawn on this thread failed, and what it noted.
thread_local std::string last_error; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): per thread
thread_local std::string last_notes; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): per thread

/// Render packs given as `id=path` strings, in lookup order.
std::vector<std::pair<std::string, std::string>> packs_of(JNIEnv* env, jobjectArray packs) {
    std::vector<std::pair<std::string, std::string>> out;
    const jsize n = packs != nullptr ? env->GetArrayLength(packs) : 0;
    for (jsize i = 0; i < n; ++i) {
        auto* item = static_cast<jstring>( // NOLINT(cppcoreguidelines-pro-type-static-cast-downcast): JNI's
            env->GetObjectArrayElement(packs, i));
        const std::string spec = string_of(env, item);
        env->DeleteLocalRef(item);
        const auto eq = spec.find('=');
        if (eq != std::string::npos) out.emplace_back(spec.substr(0, eq), spec.substr(eq + 1));
    }
    return out;
}

} // namespace

namespace atlas::jni::host_frame {

namespace {

/// Settling: frames 20 ms apart until nothing is pending, at most this many.
constexpr int max_settle_frames = 300;

/// The session's handles, closed in order however a draw ends.
struct Session {
    std::unique_ptr<gpu::Instance> instance;
    std::unique_ptr<gpu::Device> device;
    Session() = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;
    ~Session() {
        if (device) device->wait_idle();
        device.reset();
        instance.reset();
    }
};

} // namespace

void folders_from_jvm(JNIEnv* env, Request& request) {
    // A system property of the JVM ("" when it is not set or cannot be read).
    auto property = [env](const char* name) -> std::string {
        jclass system = env->FindClass("java/lang/System");
        if (system == nullptr) {
            env->ExceptionClear();
            return {};
        }
        jmethodID get = env->GetStaticMethodID(system, "getProperty", "(Ljava/lang/String;)Ljava/lang/String;");
        jstring key = env->NewStringUTF(name);
        auto* value = get != nullptr && key != nullptr
                          ? static_cast<jstring>(env->CallStaticObjectMethod(system, get, key)) // NOLINT
                          : nullptr;
        if (key != nullptr) env->DeleteLocalRef(key);
        env->DeleteLocalRef(system);
        if (env->ExceptionCheck() == JNI_TRUE) {
            env->ExceptionClear();
            return {};
        }
        if (value == nullptr) return {};
        const char* chars = env->GetStringUTFChars(value, nullptr);
        std::string out = chars != nullptr ? chars : "";
        if (chars != nullptr) env->ReleaseStringUTFChars(value, chars);
        env->DeleteLocalRef(value);
        return out;
    };
    if (const std::string repo = property("atlas.repo"); !repo.empty()) {
        request.resources = repo + "/app/android/mapview/src/main/assets";
    }
    if (const std::string temporary = property("java.io.tmpdir"); !temporary.empty()) {
        request.cache = temporary + "/atlas-host-frame";
    }
}

Result draw(const Request& r) {
    Result out;
    const auto camera = style::read_camera_state(r.camera);
    if (!camera) {
        out.error = std::string("the camera state: ") + style::name_of(camera.error());
        return out;
    }
    const auto theme = style::read_theme_block(r.theme);
    if (!theme) {
        out.error = std::string("the theme block: ") + style::name_of(theme.error());
        return out;
    }
    Session session;
    auto instance =
        gpu::Instance::open({.validation = true, .require_validation = false, .app_name = "atlas host frame"});
    if (!instance) {
        out.error = "no Vulkan: " + instance.error().text();
        return out;
    }
    session.instance = std::move(*instance);
    auto device = gpu::Device::open(*session.instance, gpu::DeviceOptions{});
    if (!device) {
        out.error = "no device: " + device.error().text();
        return out;
    }
    session.device = std::move(*device);
    const gpu::Device& d = *session.device;
    auto cache = gpu::PipelineCache::open(d.handle(), d.facts(), {}, 0, false);
    if (!cache) {
        out.error = "the pipeline cache: " + cache.error().text();
        return out;
    }
    const gpu::PipelineCache& pipelines = *cache;
    auto made = frame::FrameBuilder::create(d, pipelines, frame::make_passes(), {.overdraw = false, .clear = r.clear});
    if (!made) {
        out.error = "the frame builder: " + made.error().text();
        return out;
    }
    frame::FrameBuilder& builder = **made;
    for (const auto& p : builder.passes()) out.passes += (out.passes.empty() ? "" : ",") + std::string(p->name());
    double now = 0;
    auto world =
        scene::World::create(d, builder.passes(),
                             {.workers = 2,
                              .resources = r.resources.empty() ? frame::Resources{} : frame::files_under(r.resources),
                              .clock = [&now] { return now; }});
    if (!world) {
        out.error = "the world: " + world.error().text();
        return out;
    }
    scene::World& w = **world;
    // K17a's noise fields and byte tables, as the app's map holds them; a full-mode frame waits for its fields.
    auto fields = fx::FieldCache::create(
        d,
        {.dir = r.cache.empty() ? std::filesystem::path() : std::filesystem::path(r.cache) / "fields", .threads = 2});
    if (!fields) {
        out.error = "the noise fields: " + fields.error().text();
        return out;
    }
    fx::FieldCache& field_cache = **fields;
    if (auto added = w.add_globals(std::shared_ptr<frame::GlobalProvider>(std::move(*fields))); !added) {
        out.error = "the noise fields: " + added.error().text();
        return out;
    }
    for (const auto& [id, path] : r.packs) {
        if (auto added = w.store().add({.id = id, .kind = tiles::PackKind::render, .path = path}); !added) {
            out.error = std::format("the pack {} at {}: {}", id, path, tiles::describe(added.error()));
            return out;
        }
    }
    if (!r.active.empty()) w.set_active(r.active);
    frame::FrameInputs inputs{.camera = *camera,
                              .theme = *theme,
                              .seconds = 0,
                              .mode = r.full ? frame::Mode::full : frame::Mode::structural,
                              .scene = &w};
    out.width = camera->width_px;
    out.height = camera->height_px;
    const vk::Extent2D extent{.width = camera->width_px, .height = camera->height_px};
    auto output = gpu::Offscreen::create(d, extent, 2, gpu::Depth::deepest);
    if (!output) {
        out.error = "the output: " + output.error().text();
        return out;
    }
    const gpu::Configuration config = d.facts().choice;
    gpu::Offscreen& target = **output;
    auto renderer = gpu::Renderer::create(d, target, builder, config);
    if (!renderer) {
        out.error = std::format("the renderer ({}): {}", gpu::name_of(config), renderer.error().text());
        return out;
    }
    gpu::Renderer& drawer = **renderer;
    out.device = std::format("{} ({}, {})", d.facts().name, gpu::name_of(config), gpu::colour_name(target.format()));
    auto frame_at = [&](double t) -> bool {
        now = t;
        inputs.seconds = t;
        builder.set_inputs(inputs);
        auto report = drawer.draw(0);
        if (!report) out.error = "a frame: " + report.error().text();
        return report.has_value();
    };
    if (r.full) {
        // The frame's fields made (or read from the cache) before its first frame, which binds them.
        field_cache.worker().request(fx::size_of(camera->width_px, camera->height_px, camera->density));
        field_cache.worker().wait_idle();
    }
    // Frames until the world settles: the cover's tiles built and drawn, the sun's bits in; or nothing is under way,
    // what is missing waits for room in the heaps (a tile that failed to build), and every resident tile is drawn (no
    // idle tile the world may yet let go of to make room), a few frames running.
    int frames = 0;
    int waiting = 0;
    for (; frames < max_settle_frames; ++frames) {
        if (!frame_at(0.02 * frames)) return out;
        w.residency().wait_idle();
        if (w.sun() != nullptr) w.sun()->wait_idle();
        w.pack_stage().wait_idle(); // the packs' own stage T (scene/Packs.hpp)
        const scene::ResidencyStats residency = w.residency().stats();
        if (frames >= 2 && residency.pending == 0 && w.cover()->missing() == 0) break;
        const bool stuck =
            residency.pending == 0 && residency.waiting > 0 && residency.resident <= w.cover()->tiles().size();
        waiting = stuck ? waiting + 1 : 0;
        if (waiting >= 3) break;
    }
    // Then a second on, past every fade, twice (the frame slots).
    const double settled = (0.02 * frames) + 1.0;
    if (!frame_at(settled) || !frame_at(settled + 0.02)) return out;
    drawer.drain();
    for (const frame::PassCounters& c : builder.counters()) {
        out.counters.push_back(std::format("pass {} {}", c.pass(), frame::text_of(c.total())));
        for (const frame::KindCount& k : c.kinds()) {
            out.counters.push_back(std::format("kind {} {} {}", c.pass(), k.kind, frame::text_of(k.count)));
        }
    }
    out.counters.push_back(std::format("total {}", frame::text_of(builder.total())));
    // What the GPU's cull kept of the walls', near cells' and roofs' triangles submitted (passes/Kept.cpp), the frame
    // done: "kept buildings walls <kept> of <submitted> near cells ... roofs ...".
    for (const std::unique_ptr<frame::Pass>& p : builder.passes()) {
        if (p->name() != "buildings") continue;
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): "buildings" is passes::Buildings
        const passes::Buildings::KeptCounts k = static_cast<const passes::Buildings&>(*p).kept_counts();
        out.counters.push_back(std::format("kept buildings walls {} of {} near cells {} of {} roofs {} of {}",
                                           k.kept[0], k.submitted[0], k.kept[1], k.submitted[1], k.kept[2],
                                           k.submitted[2]));
    }
    out.notes = std::format("{} frames to settle; {} tiles drawn, {} resident, {} failed and waiting, {} items",
                            frames + 1, w.cover()->tiles().size(), w.residency().stats().resident,
                            w.residency().stats().waiting, w.items()->live());
    // the painter slots the frame gave out (of painter.slang's PAINTER_SLOTS) and its stage F's CPU time
    out.notes +=
        std::format("; {} painter slots; stage F {:.2f} ms",
                    builder.state().ranks != nullptr ? builder.state().ranks->slots() : 0U, builder.stage_f_ms());
    {
        // What the heaps hold: their use of their capacity, and the use by kind, in MiB.
        const scene::HeapStats heaps = w.heaps()->stats();
        const auto mib = [](vk::DeviceSize n) { return static_cast<double>(n) / (1024.0 * 1024.0); };
        out.notes += std::format("; heaps {:.1f} of {:.1f} MiB", mib(heaps.total_used()), mib(heaps.capacity));
        for (std::size_t k = 0; k < scene::heap_kinds; ++k) {
            out.notes += std::format("{} {} {:.1f}", k == 0 ? " (" : ", ",
                                     scene::name_of(static_cast<scene::HeapKind>(k)), mib(heaps.used[k]));
        }
        out.notes += ")";
    }
    if (r.pixels) {
        auto pixels = target.read(target.latest());
        if (!pixels) {
            out.error = "the read back: " + pixels.error().text();
            return out;
        }
        out.rgba = std::move(pixels->rgba);
    }
    renderer->reset();
    if (r.owners) {
        // The owner mode at one sample: each pixel's latest painter slot, mapped to its item's owner.
        auto owners_made = frame::FrameBuilder::create(d, pipelines, frame::make_passes(),
                                                       {.overdraw = false, .clear = {0, 0, 0, 1}, .owners = true});
        if (!owners_made) {
            out.error = "the owner mode's builder: " + owners_made.error().text();
            return out;
        }
        frame::FrameBuilder& owners_builder = **owners_made;
        auto owners_output = gpu::Offscreen::create(d, extent, 2);
        if (!owners_output) {
            out.error = "the owner mode's output: " + owners_output.error().text();
            return out;
        }
        gpu::Offscreen& owners_target = **owners_output;
        const gpu::Configuration one{.config = gpu::FrameConfig::x1, .target = gpu::CompositeTarget::direct};
        auto owners_renderer = gpu::Renderer::create(d, owners_target, owners_builder, one);
        if (!owners_renderer) {
            out.error = "the owner mode's renderer: " + owners_renderer.error().text();
            return out;
        }
        gpu::Renderer& owners_frames = **owners_renderer;
        inputs.seconds = settled + 0.04;
        owners_builder.set_inputs(inputs);
        for (int k = 0; k < 2; ++k) {
            if (auto report = owners_frames.draw(0); !report) {
                out.error = "an owner frame: " + report.error().text();
                return out;
            }
        }
        owners_frames.drain();
        auto pixels = owners_target.read(owners_target.latest());
        if (!pixels) {
            out.error = "the owner map's read back: " + pixels.error().text();
            return out;
        }
        out.owners.resize(static_cast<std::size_t>(extent.width) * extent.height);
        owners_builder.owner_map(pixels->rgba, out.owners);
        owners_renderer->reset();
    }
    if (r.overdraw) {
        // The overdraw mode at one sample: each opaque fragment adds a level of red, each translucent one of green.
        auto overdraw_made =
            frame::FrameBuilder::create(d, pipelines, frame::make_passes(), {.overdraw = true, .clear = {0, 0, 0, 1}});
        if (!overdraw_made) {
            out.error = "the overdraw mode's builder: " + overdraw_made.error().text();
            return out;
        }
        frame::FrameBuilder& overdraw_builder = **overdraw_made;
        auto overdraw_output = gpu::Offscreen::create(d, extent, 2);
        if (!overdraw_output) {
            out.error = "the overdraw mode's output: " + overdraw_output.error().text();
            return out;
        }
        gpu::Offscreen& overdraw_target = **overdraw_output;
        const gpu::Configuration one{.config = gpu::FrameConfig::x1, .target = gpu::CompositeTarget::direct};
        auto overdraw_renderer = gpu::Renderer::create(d, overdraw_target, overdraw_builder, one);
        if (!overdraw_renderer) {
            out.error = "the overdraw mode's renderer: " + overdraw_renderer.error().text();
            return out;
        }
        gpu::Renderer& overdraw_frames = **overdraw_renderer;
        inputs.seconds = settled + 0.06;
        overdraw_builder.set_inputs(inputs);
        for (int k = 0; k < 2; ++k) {
            if (auto report = overdraw_frames.draw(0); !report) {
                out.error = "an overdraw frame: " + report.error().text();
                return out;
            }
        }
        overdraw_frames.drain();
        auto pixels = overdraw_target.read(overdraw_target.latest());
        if (!pixels) {
            out.error = "the overdraw frame's read back: " + pixels.error().text();
            return out;
        }
        std::uint64_t opaque = 0;
        std::uint64_t translucent = 0;
        for (std::size_t i = 0; i + 3 < pixels->rgba.size(); i += 4) {
            opaque += pixels->rgba[i];
            translucent += pixels->rgba[i + 1];
        }
        const auto area = static_cast<double>(extent.width) * static_cast<double>(extent.height);
        out.opaque_fse = static_cast<double>(opaque) / area;
        out.translucent_fse = static_cast<double>(translucent) / area;
        overdraw_renderer->reset();
    }
    if (const auto messages = session.instance->messages().take(); !messages.empty()) {
        out.notes += std::format("; the validation layer: {} (and {} more)", messages.front(), messages.size() - 1);
    }
    return out;
}

} // namespace atlas::jni::host_frame

extern "C" {

JNIEXPORT jint JNICALL Java_app_atlas_mapcorecheck_frame_FrameHost_abi(JNIEnv* /*env*/, jclass /*unused*/) {
    return test_frame_abi;
}

/// The frame's counts over render packs (`id=path`, in lookup order; `active` the one to draw, or empty) at a camera
/// state and a theme block, drawn until the world settles, and the fragments its overdraw mode shades: a `pass`,
/// `kind` and `total` line each (host_frame::Result::counters), then `fse opaque <x> translucent <x>`; null on a
/// failure, named by lastError.
JNIEXPORT jstring JNICALL Java_app_atlas_mapcorecheck_frame_FrameHost_stats(JNIEnv* env, jclass /*unused*/,
                                                                            jobjectArray packs, jstring active,
                                                                            jobject camera, jobject theme,
                                                                            jboolean full) {
    atlas::jni::host_frame::Request request;
    request.packs = packs_of(env, packs);
    request.active = active != nullptr ? string_of(env, active) : std::string();
    request.camera = bytes_of(env, camera);
    if (env->ExceptionCheck() == JNI_TRUE) return nullptr;
    request.theme = bytes_of(env, theme);
    if (env->ExceptionCheck() == JNI_TRUE) return nullptr;
    request.full = full == JNI_TRUE;
    request.pixels = false;
    request.overdraw = true;
    atlas::jni::host_frame::folders_from_jvm(env, request);
    const atlas::jni::host_frame::Result result = atlas::jni::host_frame::draw(request);
    last_error = result.error;
    last_notes = result.device + "; " + result.notes + "; passes " + result.passes;
    if (!result.error.empty()) return nullptr;
    std::string out;
    for (const std::string& line : result.counters) out += line + "\n";
    out += std::format("fse opaque {:.6f} translucent {:.6f}\n", result.opaque_fse, result.translucent_fse);
    return text(env, out);
}

/// Why the last frame drawn on this thread failed ("" when it did not).
JNIEXPORT jstring JNICALL Java_app_atlas_mapcorecheck_frame_FrameHost_lastError(JNIEnv* env, jclass /*unused*/) {
    return text(env, last_error);
}

/// What the last frame drawn on this thread noted: the device and configuration, settling, the passes.
JNIEXPORT jstring JNICALL Java_app_atlas_mapcorecheck_frame_FrameHost_lastNotes(JNIEnv* env, jclass /*unused*/) {
    return text(env, last_notes);
}

} // extern "C"
