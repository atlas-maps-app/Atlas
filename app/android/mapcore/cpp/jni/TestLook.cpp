// The app's map drawn on the host as the phone draws it (ENGINE.md, "On the user's phone first"), for :mapcorecheck's
// phone look tool (MT/likeness/PhoneLook.kt): the map frame the phone's Bridge drives (frame/MapFrame.hpp, through the
// stand-in's session, jni/Bridge.cpp), its packs listed with their kinds and numbers as the app lists them (PackList:
// windows the core takes into their frame cells' packs, render packs, the APK's), the screen's haze, vignette and grain
// as the Look settings hand them over, the user's palette, the moment's theme block and each frame's camera state as
// Kotlin writes them (PaletteBlock, CoreMoment, MapCameraSource), drawn into offscreen images the session made in the
// frame's colour (10 bits a channel where the device draws in them, as the phone's swapchain) on the host's Vulkan
// (lavapipe on this Mac and on CI) until the picture is final, then read back at 8 bits a channel. The windows the
// map's world wants are given back, nearest first, so the tool takes them from their country's tiles as the phone's
// Windows does. They bind to the Kotlin object app.atlas.mapcorecheck.likeness.LookHost by JNI's names; nothing of them
// is in the phone's library.
#include "frame/Chosen.hpp"
#include "frame/MapFrame.hpp"
#include "frame/Still.hpp"
#include "fx/FieldCache.hpp"
#include "gen/spirv/modules.hpp"
#include "gpu/Guard.hpp"
#include "gpu/Offscreen.hpp"
#include "gpu/PipelineCache.hpp"
#include "jni/TestFrame.hpp"
#include "labels/Names.hpp"
#include "labels/Sprites.hpp"
#include "load/Window.hpp"
#include "markers/Markers.hpp"
#include "scene/World.hpp"
#include "scene/WorldTiles.hpp"
#include "standin/Session.hpp"
#include "style/CameraState.hpp"
#include "style/Theme.hpp"

#include <jni.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace atlas;
namespace fs = std::filesystem;

/// The layout of this file's calls; MT/likeness/PhoneLook.kt's LookHost.ABI. 2: screen takes no painter switch (the
/// phone draws true depth alone); 4: palette, the user's palette; 5: chosen, markers and passes (the chosen job's
/// pictures).
constexpr jint look_abi = 5;

thread_local std::string last_error; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): per thread

/// An offscreen window that keeps its images, to read the frames back.
class KeptWindow final : public standin::SessionWindow {
public:
    [[nodiscard]] gpu::Result<vk::raii::SurfaceKHR> surface(const gpu::Instance& /*instance*/) override {
        return vk::raii::SurfaceKHR{nullptr};
    }
    [[nodiscard]] gpu::Result<std::unique_ptr<gpu::Output>> output(const gpu::Device& device,
                                                                   vk::SurfaceKHR /*surface*/, vk::Extent2D wanted,
                                                                   const gpu::Output* /*old*/, gpu::Depth depth,
                                                                   gpu::Compression /*compression*/) override {
        auto images = gpu::Offscreen::create(device, wanted, 3, depth);
        if (!images) return std::unexpected(images.error());
        kept = images->get();
        return std::unique_ptr<gpu::Output>(std::move(*images));
    }
    gpu::Offscreen* kept = nullptr;
};

/// One map on the host: the started device, the map, the session that draws it, and its window's images. Declared in
/// the order they are made; they go in the reverse (the session lets go of the map before the map goes).
struct Look {
    gpu::Started started;
    std::unique_ptr<frame::MapFrame> map;
    std::unique_ptr<standin::Session> session;
    KeptWindow* window = nullptr;
    vk::Extent2D size{};

    Look() = default;
    Look(const Look&) = delete;
    Look& operator=(const Look&) = delete;
    Look(Look&&) = delete;
    Look& operator=(Look&&) = delete;
    ~Look() {
        if (session) {
            (void)session->map(nullptr);
            session->close();
        }
        session.reset();
        map.reset();
    }
};

[[nodiscard]] Look* look_of(jlong handle) {
    return reinterpret_cast<Look*>(handle); // NOLINT(performance-no-int-to-ptr): the handle open() gave
}

[[nodiscard]] std::span<const std::byte> bytes_of(JNIEnv* env, jobject buffer) {
    void* p = buffer != nullptr ? env->GetDirectBufferAddress(buffer) : nullptr;
    const jlong n = buffer != nullptr ? env->GetDirectBufferCapacity(buffer) : -1;
    if (p == nullptr || n < 0) return {};
    return {static_cast<const std::byte*>(p), static_cast<std::size_t>(n)};
}

[[nodiscard]] std::string string_of(JNIEnv* env, jstring s) {
    if (s == nullptr) return {};
    const char* chars = env->GetStringUTFChars(s, nullptr);
    std::string out = chars != nullptr ? chars : "";
    if (chars != nullptr) env->ReleaseStringUTFChars(s, chars);
    return out;
}

/// Element `i` of a String[], as the Bridge reads its packs' ids and files.
[[nodiscard]] std::string string_at(JNIEnv* env, jobjectArray a, jsize i) {
    auto* s = reinterpret_cast<jstring>(env->GetObjectArrayElement(a, i));
    std::string out = string_of(env, s);
    env->DeleteLocalRef(s);
    return out;
}

[[nodiscard]] jstring java(JNIEnv* env, const std::string& s) { return env->NewStringUTF(s.c_str()); }

/// `text` split at `sep`, the empty pieces left out.
[[nodiscard]] std::vector<std::string_view> pieces(std::string_view text, char sep) {
    std::vector<std::string_view> out;
    while (!text.empty()) {
        const std::size_t at = text.find(sep);
        const std::string_view piece = text.substr(0, at);
        if (!piece.empty()) out.push_back(piece);
        if (at == std::string_view::npos) break;
        text.remove_prefix(at + 1);
    }
    return out;
}

/// `text` as a number in `base` (a double for base 0), or none where it is not one whole.
[[nodiscard]] std::optional<double> number_of(std::string_view text, int base = 0) {
    const std::string s(text);
    char* end = nullptr;
    const double v =
        base == 0 ? std::strtod(s.c_str(), &end) : static_cast<double>(std::strtoull(s.c_str(), &end, base));
    if (s.empty() || end != s.c_str() + s.size()) return std::nullopt;
    return v;
}

/// The chosen set a spec says (LookHost.chosen): `;`-separated, `look=<bits>` (frame::chosen_look's), a building
/// `b=<id>,<w|r>,<rrggbb>,<c|l>` (a way's or a relation's, the chosen one or a listed one), a ground shape
/// `s=<p|l>,<fill aarrggbb>,<stroke aarrggbb>,<width dp>,<rings>` (a polygon or a line, its rings `|`-separated, each
/// its points' `<lat> <lon>` space-separated); or why not.
[[nodiscard]] std::expected<frame::Chosen, std::string> chosen_of(std::string_view spec) {
    frame::Chosen out;
    for (const std::string_view entry : pieces(spec, ';')) {
        const std::size_t eq = entry.find('=');
        if (eq == std::string_view::npos) return std::unexpected(std::format("'{}' says nothing", entry));
        const std::string_view key = entry.substr(0, eq);
        const std::string_view value = entry.substr(eq + 1);
        if (key == "look") {
            const auto bits = number_of(value, 10);
            if (!bits) return std::unexpected(std::format("a look of '{}'", value));
            out.look = static_cast<std::uint32_t>(*bits);
        } else if (key == "b") {
            const auto f = pieces(value, ',');
            const auto id = f.size() == 4 ? number_of(f[0], 10) : std::nullopt;
            const auto rgb = f.size() == 4 ? number_of(f[2], 16) : std::nullopt;
            if (!id || !rgb || (f[1] != "w" && f[1] != "r") || (f[3] != "c" && f[3] != "l"))
                return std::unexpected(std::format("a building of '{}'", value));
            out.buildings.push_back({.id = static_cast<std::int64_t>(*id),
                                     .relation = f[1] == "r",
                                     .rgb = static_cast<std::uint32_t>(*rgb),
                                     .listed = f[3] == "l"});
        } else if (key == "s") {
            const auto f = pieces(value, ',');
            const auto fill = f.size() == 5 ? number_of(f[1], 16) : std::nullopt;
            const auto stroke = f.size() == 5 ? number_of(f[2], 16) : std::nullopt;
            const auto width = f.size() == 5 ? number_of(f[3]) : std::nullopt;
            if (!fill || !stroke || !width || (f[0] != "p" && f[0] != "l"))
                return std::unexpected(std::format("a shape of '{}'", value));
            frame::GroundShape shape{.line = f[0] == "l",
                                     .fill = static_cast<std::uint32_t>(*fill),
                                     .stroke = static_cast<std::uint32_t>(*stroke),
                                     .width_dp = static_cast<float>(*width)};
            for (const std::string_view ring : pieces(f[4], '|')) {
                const auto n = pieces(ring, ' ');
                if (n.size() < 4 || n.size() % 2 != 0) return std::unexpected(std::format("a ring of '{}'", ring));
                auto& points = shape.rings.emplace_back();
                for (std::size_t i = 0; i < n.size(); i += 2) {
                    const auto lat = number_of(n[i]);
                    const auto lon = number_of(n[i + 1]);
                    if (!lat || !lon) return std::unexpected(std::format("a point of '{} {}'", n[i], n[i + 1]));
                    points.push_back({*lat, *lon});
                }
            }
            out.shapes.push_back(std::move(shape));
        } else {
            return std::unexpected(std::format("no '{}' in a chosen set", key));
        }
    }
    return out;
}

} // namespace

extern "C" {

JNIEXPORT jint JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_abi(JNIEnv* /*env*/, jclass /*unused*/) {
    return look_abi;
}

/// Why the last call on this thread failed.
JNIEXPORT jstring JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_lastError(JNIEnv* env, jclass /*unused*/) {
    return java(env, last_error);
}

/// The version of a window built now (load::window_version, MapCore.Window.version): its stage P's and its style's.
JNIEXPORT jstring JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_windowVersion(JNIEnv* env, jclass /*unused*/) {
    return java(env, load::window_version());
}

/// A map of `width` × `height` px drawn as the phone's (its device started as the Bridge starts it, without the crash
/// guard; the pipeline cache and the noise fields under `cache`): a handle, or 0 with lastError set.
JNIEXPORT jlong JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_open(JNIEnv* env, jclass /*unused*/, jint width,
                                                                           jint height, jstring cache) {
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384) {
        last_error = std::format("a map of {} × {} px", width, height);
        return 0;
    }
    const fs::path dir = string_of(env, cache);
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::uint64_t spirv = gpu::spirv_hash(spirv::hashes);
    auto started = gpu::start_guarded({.cache_file = dir / "pipelines.bin",
                                       .system = "host-phone-look",
                                       .build = "phone-look",
                                       .present = true,
                                       .spirv = spirv});
    if (!started) {
        last_error = "the device: " + started.error().reason;
        return 0;
    }
    auto look = std::make_unique<Look>();
    look->started = std::move(*started);
    // The passes' fonts from the repo's mapview assets, as the host frame takes them (the phone, from its assets).
    atlas::jni::host_frame::Request folders;
    atlas::jni::host_frame::folders_from_jvm(env, folders);
    look->map = std::make_unique<frame::MapFrame>(
        2, [] {},
        frame::MapOptions{.cache_dir = dir,
                          .resources =
                              folders.resources.empty() ? frame::Resources{} : frame::files_under(folders.resources)});
    look->session = std::make_unique<standin::Session>(
        look->started, standin::SessionOptions{.cache_file = dir / "pipelines.bin", .spirv = spirv});
    if (std::string why = look->session->map(look->map.get()); !why.empty()) {
        last_error = "the map: " + why;
        return 0;
    }
    auto window = std::make_unique<KeptWindow>();
    look->window = window.get();
    look->size = {.width = static_cast<std::uint32_t>(width), .height = static_cast<std::uint32_t>(height)};
    std::string why;
    if (!look->session->attach(std::move(window), look->size, why)) {
        last_error = "the window: " + why;
        return 0;
    }
    last_error.clear();
    return reinterpret_cast<jlong>(look.release()); // NOLINT(performance-no-int-to-ptr): the handle
}

/// The packs the app lists from now on (MapCore.packs: numbers, kinds as MapCore.PackRef's, ids and files): a line per
/// pack, as the Bridge's.
JNIEXPORT jstring JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_packs(JNIEnv* env, jclass /*unused*/,
                                                                              jlong handle, jlongArray numbers,
                                                                              jintArray kinds, jobjectArray ids,
                                                                              jobjectArray paths) {
    Look* look = look_of(handle);
    const jsize n = env->GetArrayLength(numbers);
    std::vector<jlong> number(static_cast<std::size_t>(n));
    std::vector<jint> kind(static_cast<std::size_t>(n));
    env->GetLongArrayRegion(numbers, 0, n, number.data());
    env->GetIntArrayRegion(kinds, 0, n, kind.data());
    std::vector<frame::MapPack> packs;
    std::string refused;
    for (jsize i = 0; i < n; ++i) {
        const auto at = static_cast<std::size_t>(i);
        frame::MapPack p;
        p.number = static_cast<std::uint64_t>(number[at]);
        p.ref.id = string_at(env, ids, i);
        p.ref.path = string_at(env, paths, i);
        if (kind[at] < 0 || kind[at] > static_cast<jint>(tiles::PackKind::terrain_country) || p.ref.id.empty() ||
            number[at] <= 0) {
            refused += std::format("{}: not a pack the map can list\n", p.ref.id);
            continue;
        }
        p.ref.kind = static_cast<tiles::PackKind>(kind[at]);
        // the file's time and size as the app lists them (PackList.refs): a window built again is new bytes
        std::error_code ec;
        const auto bytes = fs::file_size(p.ref.path, ec);
        p.ref.length = ec ? 0 : bytes;
        const auto time = fs::last_write_time(p.ref.path, ec);
        p.ref.offset = ec ? 0 : static_cast<std::uint64_t>(time.time_since_epoch().count());
        // a world pack by its file is that file whole (tiles::PackRef: a world_mid's offset and length are its range)
        if (p.ref.kind == tiles::PackKind::world_mid) p.ref.offset = 0;
        packs.push_back(std::move(p));
    }
    return java(env, refused + look->map->set_packs(std::move(packs)));
}

/// The moment's theme from now on (a theme block as CoreMoment writes it): false where it does not read.
JNIEXPORT jboolean JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_theme(JNIEnv* env, jclass /*unused*/,
                                                                               jlong handle, jobject theme) {
    const auto block = style::read_theme_block(bytes_of(env, theme));
    if (!block) {
        last_error = std::string("the theme block: ") + style::name_of(block.error());
        return JNI_FALSE;
    }
    look_of(handle)->map->set_theme(*block);
    return JNI_TRUE;
}

/// The user's palette from now on (MapCore.palette: a palette block as PaletteBlock.kt writes it, as the Bridge's
/// native_palette hands it to the map); "" or why it was refused.
JNIEXPORT jstring JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_palette(JNIEnv* env, jclass /*unused*/,
                                                                                jlong handle, jobject palette) {
    const auto block = style::read_palette_block(bytes_of(env, palette));
    if (!block) return java(env, std::string("the palette was refused: ") + style::name_of(block.error()));
    look_of(handle)->map->set_palette(*block);
    return java(env, "");
}

/// The screen's haze, vignette and grain (MapCore.screenEffects).
JNIEXPORT void JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_screen(JNIEnv* /*env*/, jclass /*unused*/,
                                                                            jlong handle, jboolean haze,
                                                                            jboolean vignette, jboolean grain) {
    Look* look = look_of(handle);
    look->map->set_screen(haze == JNI_TRUE, vignette == JNI_TRUE, grain == JNI_TRUE);
}

/// What the app has chosen from now on (frame/Chosen.hpp, MapFrame::set_chosen), as a spec says it (chosen_of; ""
/// for nothing): "" or why it was refused.
JNIEXPORT jstring JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_chosen(JNIEnv* env, jclass /*unused*/,
                                                                               jlong handle, jstring spec) {
    const std::string text = string_of(env, spec);
    if (text.empty()) {
        look_of(handle)->map->set_chosen(nullptr);
        return java(env, "");
    }
    auto chosen = chosen_of(text);
    if (!chosen) return java(env, "the chosen set was refused: " + chosen.error());
    look_of(handle)->map->set_chosen(std::make_shared<const frame::Chosen>(std::move(*chosen)));
    return java(env, "");
}

/// The app's markers from now on, as the Bridge's native_markers takes them (MarkerBlock's block in a direct buffer;
/// an empty block takes them away): "" or why they were refused.
JNIEXPORT jstring JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_markers(JNIEnv* env, jclass /*unused*/,
                                                                                jlong handle, jobject block,
                                                                                jlong revision) {
    auto read = markers::read_marker_block(bytes_of(env, block));
    if (!read) return java(env, std::format("the markers were refused: {}", read.error()));
    frame::MapFrame& map = *look_of(handle)->map;
    if (read->markers.empty()) {
        map.set_markers(nullptr);
        return java(env, "");
    }
    auto set = markers::MarkerSet::make(std::move(read->markers), std::move(read->looks), std::move(read->counts),
                                        read->density, static_cast<std::uint64_t>(revision));
    if (!set) return java(env, std::format("the markers were refused: {}", markers::describe(set.error())));
    map.set_markers(std::move(*set));
    return java(env, "");
}

/// The last frame's counts by pass (MapFrame::passes_line: `<name> <draws> <dispatches> <triangles>` a line each),
/// then `outlines <read> of <chosen>`: the chosen buildings whose outlines the map has read.
JNIEXPORT jstring JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_passes(JNIEnv* env, jclass /*unused*/,
                                                                               jlong handle) {
    const frame::MapFrame& map = *look_of(handle)->map;
    const auto outlines = map.outlines();
    const auto read = std::ranges::count_if(outlines, [](const auto& o) { return o != nullptr; });
    return java(env, std::format("{}outlines {} of {}\n", map.passes_line(), read, outlines.size()));
}

/// Draws at `camera` (a camera state as MapCameraSource writes it) until the picture is final (frame/Still.hpp:
/// complete and the sun's shadows in) and a few frames on, as the phone's frame loop draws at rest, the last with the
/// frame's fields (fields_in), or until it cannot be complete with the packs listed (no tile under way and no fade:
/// windows it wants that no pack holds, which the tool takes and draws again with, or none within reach), or `seconds`
/// pass. Says "<frames> frames, complete <yes|no>, final <yes|no>, <how it ended>, pack <drawn>; <tiles line>; the
/// last frame: <its draws, triangles, fragments and recording time>", or "" with lastError set. Final says whether the
/// frame read back is the picture at rest: yes where the frames came to rest final (with the frame's fields, or
/// without them where they did not come), no where the packs listed could not make it complete or the time ran out
/// first, whatever complete says (complete() alone is the app's word, which draws a tile by day until its bits come).
JNIEXPORT jstring JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_draw(JNIEnv* env, jclass /*unused*/,
                                                                             jlong handle, jobject camera,
                                                                             jdouble seconds) {
    Look* look = look_of(handle);
    const auto cam = style::read_camera_state(bytes_of(env, camera));
    if (!cam) {
        last_error = std::string("the camera state: ") + style::name_of(cam.error());
        return java(env, "");
    }
    frame::MapFrame& map = *look->map;
    standin::Session& session = *look->session;
    const auto until =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<std::int64_t>(seconds * 1000));
    int frames = 0;
    int complete_frames = 0;
    standin::FrameRecord last{};
    // The frame's fields where it wants them, before the frame read: the noise fields bound, and the sky's
    // (FieldCache::update_sky) bound or made. Those the GPU does not make come from workers, and a frame read before
    // they come is drawn without them, its grain and cloud shadows otherwise over the whole frame (the keep's first
    // view in one of four draws, World run 43542899593). A frame whose sky does not show leaves the sky's made and not
    // taken, so made is enough: where the sky shows, the next frame takes it before its passes.
    const auto fields_in = [&map] {
        fx::FieldCache* f = map.fields();
        if (f == nullptr || !f->wanted()) return true;
        const fx::FieldSize size = *f->wanted();
        if (!f->bound_for(size)) return false;
        fx::FieldWorker* sky = f->sky_worker();
        return sky == nullptr || f->sky_bound_for(size) || sky->idle();
    };
    // the longest the picture at rest waits for its fields: where they never come, the frame as it is
    constexpr auto fields_most = std::chrono::seconds(120);
    std::optional<std::chrono::steady_clock::time_point> rest; // when the picture came to rest
    // how the frames ended: final at rest, or not final where they ended otherwise
    const char* ended = nullptr;
    while (std::chrono::steady_clock::now() < until) {
        const bool fields = fields_in(); // before the frame, which draws with them
        frame::Still still(map);         // the sun's work before it
        const standin::Drawn d = session.draw(*cam, {});
        if (d.stale) session.remake();
        frames += d.drawn ? 1 : 0;
        if (d.drawn) last = d.record;
        // final: complete and the sun's shadows in (frame/Still.hpp; complete() alone draws a tile by day until its
        // bits come, which a slow host reads)
        complete_frames = still.final_frame() ? complete_frames + 1 : 0;
        // final, and the fades over: a few frames more at rest, the last drawn with the frame's fields
        if (complete_frames > 4 && !map.animating()) {
            const auto now = std::chrono::steady_clock::now();
            if (!rest) rest = now;
            if (fields) {
                ended = "final yes, at rest";
                break;
            }
            if (now - *rest > fields_most) {
                ended = "final yes, at rest without the frame's fields";
                break;
            }
            continue;
        }
        rest.reset();
        if (map.animating() || map.world() == nullptr) continue;
        map.world()->residency().wait_idle();
        // the world's tiles the frame wanted are built before the next one (its globe's pinned levels at the first)
        if (scene::WorldTiles* tiles = map.world()->world_tiles(); tiles != nullptr) tiles->wait_idle();
        // as far as it gets with these packs: nothing under way (windows wanted that are not listed, or none within the
        // finest level's reach)
        if (frames > 4 && !map.complete() && map.world()->residency().stats().pending == 0) {
            ended = "final no, not complete with the packs listed";
            break;
        }
    }
    // at the time limit: at rest still waiting for the frame's fields, or never at rest (never final, or final with
    // the fades not over)
    if (ended == nullptr) {
        ended =
            rest ? "final yes, at rest without the frame's fields by the time limit" : "final no, at the time limit";
    }
    last_error.clear();
    return java(env,
                std::format("{} frames, complete {}, {}, pack {}; {}; the last frame: {} draws, {}k triangles, {}k "
                            "fragments, record {:.1f} ms",
                            frames, map.complete() ? "yes" : "no", ended, map.drawn_pack(), map.tiles_line(),
                            last.draws, last.triangles_k, last.fragments_k, last.record_ms));
}

/// The world's names the map's frames show without a sprite, by rank, as Native.namesWanted gives them: little-endian,
/// their count (u32), then each one's id (u32), its look (u32) and its text's bytes (u32, then UTF-8).
JNIEXPORT jbyteArray JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_namesWanted(JNIEnv* env, jclass /*unused*/,
                                                                                       jlong handle) {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const std::vector<labels::NameWant> wants = look_of(handle)->map->names().ask(now);
    std::vector<jbyte> out;
    const auto put = [&out](std::uint32_t v) {
        for (unsigned k = 0; k < 4; ++k) out.push_back(static_cast<jbyte>((v >> (8U * k)) & 0xFFU));
    };
    put(static_cast<std::uint32_t>(wants.size()));
    for (const labels::NameWant& w : wants) {
        put(w.id);
        put(w.style);
        put(static_cast<std::uint32_t>(w.text.size()));
        for (const char c : w.text) out.push_back(static_cast<jbyte>(c));
    }
    jbyteArray array = env->NewByteArray(static_cast<jsize>(out.size()));
    if (array != nullptr) env->SetByteArrayRegion(array, 0, static_cast<jsize>(out.size()), out.data());
    return array;
}

/// The names' sprites, as Native.names takes them (LabelBlock's block in a direct buffer, each sprite without
/// points), their text no smaller than `floor_dp`; "" or why they were refused.
JNIEXPORT jstring JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_names(JNIEnv* env, jclass /*unused*/,
                                                                              jlong handle, jobject block,
                                                                              jfloat floor_dp) {
    frame::MapFrame& map = *look_of(handle)->map;
    auto read = labels::read_label_block(bytes_of(env, block));
    if (!read) return java(env, std::format("the names were refused: {}", read.error()));
    const auto kept = map.names().give(std::move(read->sprites), read->large_scale, floor_dp, map.seconds());
    return java(env, kept ? std::string() : std::format("the names were refused: {}", labels::describe(kept.error())));
}

/// The windows the map's world wants built, nearest first (MapCore.wantedWindows), packed z << 48 | x << 24 | y.
JNIEXPORT jlongArray JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_wanted(JNIEnv* env, jclass /*unused*/,
                                                                                  jlong handle) {
    const std::vector<tiles::TileKey> keys = look_of(handle)->map->wanted_windows();
    std::vector<jlong> packed(keys.size());
    for (std::size_t i = 0; i < keys.size(); ++i) packed[i] = static_cast<jlong>(keys[i].packed());
    jlongArray out = env->NewLongArray(static_cast<jsize>(packed.size()));
    if (out != nullptr && !packed.empty())
        env->SetLongArrayRegion(out, 0, static_cast<jsize>(packed.size()), packed.data());
    return out;
}

/// The last frame drawn into `pixels` (width · height · 4 bytes: R, G, B, A rows at 8 bits a channel): false with
/// lastError set where it could not be read.
JNIEXPORT jboolean JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_read(JNIEnv* env, jclass /*unused*/,
                                                                              jlong handle, jobject pixels) {
    Look* look = look_of(handle);
    if (look->window == nullptr || look->window->kept == nullptr) {
        last_error = "no frame drawn yet";
        return JNI_FALSE;
    }
    auto read = look->window->kept->read(look->window->kept->latest());
    if (!read) {
        last_error = "the read back: " + read.error().text();
        return JNI_FALSE;
    }
    void* out = env->GetDirectBufferAddress(pixels);
    const jlong capacity = env->GetDirectBufferCapacity(pixels);
    if (out == nullptr || std::cmp_less(capacity, read->rgba.size())) {
        last_error = std::format("the pixel buffer holds {} bytes, the frame {}", capacity, read->rgba.size());
        return JNI_FALSE;
    }
    std::memcpy(out, read->rgba.data(), read->rgba.size());
    return JNI_TRUE;
}

/// Lets go of the map, its session and its device.
JNIEXPORT void JNICALL Java_app_atlas_mapcorecheck_likeness_LookHost_close(JNIEnv* /*env*/, jclass /*unused*/,
                                                                           jlong handle) {
    delete look_of(handle); // NOLINT(cppcoreguidelines-owning-memory): the handle open() released
}

} // extern "C"
