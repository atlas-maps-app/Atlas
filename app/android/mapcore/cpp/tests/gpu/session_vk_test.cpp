// The core's session (standin/Session.hpp) on the host's Vulkan, driven in VK bench's own order
// (MV/vk/VkBenchScreen.kt's execute): the matrix at the frame's 8 bits, a host switch, the pipelines' timing, then the
// colour stage over the configurations at 10 bits and at 8 beside them, with a window lost and back, a refused attach,
// a resize and a device loss inside it, mode 0, and the close; through offscreen windows (and, where the host has one,
// a headless surface, whose queries are the surface stage's). After each step the crash guard (gpu/Guard.hpp) holds
// what the step left open and nothing else: the colour stage exactly while something of 10 bits is alive, the frames
// stage over each renderer's first 120 frames only, never while the frame loop rests and always naming the frame drawn
// now (a switch within the last frame's first 120 included), no marker between steps after them, none after the close
// nor while the frame loop rests (a trim from TRIM_MEMORY_UI_HIDDEN among its reasons, inside the colour stage too);
// the marker never names a module, a pipeline or a thing going once its call has returned, and names VK bench's cell
// whenever the frame is one the facts would not pick; a cell the guard turned off is refused, the pick never; mode 0
// lets go of everything whatever it names and makes nothing; and the pipeline cache is written back only where a
// pipeline was made through it since its last write and the driver's data is not what its file holds (launches one
// after another on its folder: the second writes nothing, a third with more pipelines once where the driver keeps them
// in its data). ATLAS_SESSION_FULL=1 takes the colour stage over every configuration, as VK bench does (the layer
// run's order, which notes the guard's marker at every driver call: every call is behind one, and named only while it
// runs).
#include "base/durable.hpp"
#include "gpu/Guard.hpp"
#include "gpu/PipelineCache.hpp"
#include "standin/City.hpp"
#include "standin/Session.hpp"
#include "standin/SessionMap.hpp"
#include "standin/View.hpp"
#include "tests/gpu/gpu_fixture.hpp"
#include "tests/gpu/session_fixture.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <tuple>
#include <unistd.h>
#include <vector>

using namespace atlas;

#if !defined(__ANDROID__)

namespace {

namespace fs = std::filesystem;

[[nodiscard]] std::string read(const fs::path& p) {
    std::ifstream in(p);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

/// The stage the guard's marker on disk names ("" for none).
[[nodiscard]] std::string marked(const fs::path& dir) {
    const std::string text = read(dir / "guard");
    if (!text.starts_with("stage ")) return {};
    return text.substr(6, text.find('\n') - 6);
}

/// What the marker on disk names besides its stage: a module, a pipeline or a thing going ("" for none). Between the
/// session's calls nothing is being made or destroyed, so it is always "".
[[nodiscard]] std::string named(const fs::path& dir) {
    const std::string text = read(dir / "guard");
    const std::size_t first = text.find('\n');
    if (first == std::string::npos) return {};
    const std::string line = text.substr(first + 1, text.find('\n', first + 1) - first - 1);
    return line.starts_with("pipeline ") || line.starts_with("module ") || line.starts_with("release ") ? line
                                                                                                        : std::string();
}

/// The value of the marker's line `key …` on disk ("" for none, or no marker).
[[nodiscard]] std::string marker_field(const fs::path& dir, std::string_view key) {
    const std::string text = read(dir / "guard");
    const std::string head = std::format("\n{} ", key);
    const std::size_t at = text.find(head);
    if (at == std::string::npos) return {};
    const std::size_t from = at + head.size();
    return text.substr(from, text.find('\n', from) - from);
}

/// The frame the frames stage's marker on disk names as drawn (its `drawing …` line), "" for none.
[[nodiscard]] std::string drawing(const fs::path& dir) { return marker_field(dir, "drawing"); }

/// The VK bench cell the marker on disk names (its `cell …` line: a configuration the facts would not pick), "" for
/// none.
[[nodiscard]] std::string cell_in(const fs::path& dir) { return marker_field(dir, "cell"); }

[[nodiscard]] bool has(std::string_view text, std::string_view part) { return text.find(part) != std::string::npos; }

[[nodiscard]] bool env_on(const char* name) {
    const char* v = std::getenv(name); // NOLINT(concurrency-mt-unsafe): read before the test's threads
    return v != nullptr && std::string_view(v) == "1";
}

/// The configurations VK bench's matrix draws on this device (MV/vk/VkBench.kt's matrix): per configuration both forms
/// through each route, and off a tiler the render pass's composite straight into the 1x image.
[[nodiscard]] std::vector<gpu::Configuration> matrix(const gpu::Device& device) {
    const gpu::Facts& f = device.facts();
    std::vector<gpu::Configuration> out;
    for (const gpu::FrameConfig c :
         {gpu::FrameConfig::a, gpu::FrameConfig::b, gpu::FrameConfig::c, gpu::FrameConfig::x1}) {
        if (!f.supports(c)) continue;
        const bool one = c == gpu::FrameConfig::x1;
        for (const gpu::Route route : {gpu::Route::renderpass, gpu::Route::dynamic}) {
            if (route == gpu::Route::dynamic && !device.enabled().local_read) continue;
            out.push_back({.config = c,
                           .route = route,
                           .form = gpu::FrameForm::onepass,
                           .target = gpu::CompositeTarget::resolve});
            if (one) {
                out.push_back({.config = c,
                               .route = route,
                               .form = gpu::FrameForm::composite,
                               .target = gpu::CompositeTarget::direct});
            } else {
                out.push_back({.config = c,
                               .route = route,
                               .form = gpu::FrameForm::composite,
                               .target = gpu::CompositeTarget::resolve});
                if (route == gpu::Route::renderpass && !f.tiler) {
                    out.push_back({.config = c,
                                   .route = route,
                                   .form = gpu::FrameForm::composite,
                                   .target = gpu::CompositeTarget::direct});
                }
            }
        }
    }
    return out;
}

/// A guarded start in `dir`, as the façade starts (it presents), with this test's build and plant.
[[nodiscard]] gpu::StartOptions start_in(const fs::path& dir, std::string plant = {}) {
    return {.guard_dir = dir,
            .cache_file = dir / "pipelines.bin",
            .system = "host-test-system",
            .build = "session-test",
            .plant = std::move(plant),
            .validation = true,
            .require_validation = test::vulkan_required(),
            .present = true,
            .force_local_read = true, // both routes for coverage (tests/gpu/gpu_fixture.hpp's open_session says why)
            .spirv = 42};
}

[[nodiscard]] standin::SessionOptions session_in(const fs::path& dir) {
    return {.cache_file = dir / "pipelines.bin",
            .spirv = 42,
            .ci_log = false,
            .city = std::make_shared<const standin::City>(standin::City::generate(32, 13.0))};
}

constexpr vk::Extent2D size{.width = 96, .height = 160};
constexpr vk::Extent2D wider{.width = 128, .height = 160};

/// Draws `n` frames of the board's view; how many went out.
int draw(standin::Session& session, int n) {
    const style::CameraState camera = standin::board_view(size.width, size.height, 1.0);
    int drawn = 0;
    for (int i = 0; i < n; ++i) {
        const standin::Drawn d = session.draw(camera, {});
        drawn += d.drawn ? 1 : 0;
        if (d.drawn) {
            // its waits within its time: the rest is the render thread's own work (the ADPF hint's, jni/Bridge.cpp)
            CHECK(d.wait_ns >= 0);
            CHECK(d.wait_ns <= d.record.end_ns - d.record.start_ns);
        }
        if (d.stale) session.remake();
    }
    return drawn;
}

constexpr std::uint32_t pills = standin::bench_flag::pills;

/// The frame rates a window was told, each with its compatibility (test::OffscreenWindow::rates).
using Rates = std::vector<std::string>;
constexpr std::uint32_t ten = standin::bench_flag::ten_bit;

/// Whether the host's Vulkan opens the façade's start (a device that presents): else the test skips, saying why (the
/// arm64 runner's lavapipe has no window system), or fails where Vulkan is required and presentation expected.
[[nodiscard]] bool can_start(const fs::path& dir) {
    const auto probe = gpu::start_guarded(start_in(dir));
    if (probe) return true;
    if (auto instance = test::open_instance({}); instance) test::cannot_present(*instance, probe.error().reason);
    return false;
}

/// A fresh guard folder for a test case, removed when it ends.
class Folder {
public:
    explicit Folder(std::string_view name)
        : path_(fs::temp_directory_path() / std::format("atlas-session-{}-{}", name, ::getpid())) {
        std::error_code ec;
        fs::remove_all(path_, ec);
        fs::create_directories(path_);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
    Folder(Folder&&) = delete;
    Folder& operator=(Folder&&) = delete;
    ~Folder() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

/// The core's log lines while it lives: base/log.hpp writes them to stderr on hosts, which goes into `file` meanwhile
/// (the test's own report is doctest's, on stdout). lines() gives stderr back and the lines written.
class LogLines {
public:
    explicit LogLines(fs::path file) : file_(std::move(file)) {
        (void)std::fflush(stderr);
        std::FILE* to = std::fopen(file_.c_str(), "w");
        if (to == nullptr) return;
        saved_ = ::dup(STDERR_FILENO);
        if (saved_ >= 0) (void)::dup2(::fileno(to), STDERR_FILENO);
        (void)std::fclose(to);
    }
    LogLines(const LogLines&) = delete;
    LogLines& operator=(const LogLines&) = delete;
    LogLines(LogLines&&) = delete;
    LogLines& operator=(LogLines&&) = delete;
    ~LogLines() { restore(); }

    /// Every line written since, stderr given back first.
    [[nodiscard]] std::vector<std::string> lines() {
        restore();
        std::vector<std::string> out;
        std::ifstream in(file_);
        for (std::string line; std::getline(in, line);) out.push_back(line);
        return out;
    }

private:
    void restore() noexcept {
        if (saved_ < 0) return;
        (void)std::fflush(stderr);
        (void)::dup2(saved_, STDERR_FILENO);
        (void)::close(saved_);
        saved_ = -1;
    }

    fs::path file_;
    int saved_ = -1;
};

/// Whether one of `lines` holds `part`.
[[nodiscard]] bool any_holds(const std::vector<std::string>& lines, std::string_view part) {
    return std::ranges::any_of(lines, [part](const std::string& l) { return l.find(part) != std::string::npos; });
}

/// Whether this device draws the frame in 10 bits offscreen (lavapipe does): the colour stage's tests need it.
[[nodiscard]] bool ten_bits_here(const gpu::Started& started) {
    const gpu::Facts& f = started.device->facts();
    if (f.deepest.ten_bit()) return true;
    MESSAGE("skipped: no 10 bits here (" << gpu::colour_stage(f) << ")");
    return false;
}

/// The file at `path` as it is: its bytes and its inode (each write of the pipeline cache renames a new file into
/// place, so a file written again is a new inode however alike its bytes); nothing and 0 where there is none.
struct OnDisk {
    std::vector<char> bytes;
    std::uint64_t inode = 0;
};
[[nodiscard]] OnDisk on_disk(const fs::path& path) {
    OnDisk d;
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0) return d;
    d.inode = static_cast<std::uint64_t>(st.st_ino);
    std::ifstream in(path, std::ios::binary);
    d.bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return d;
}
/// The driver's data a cache file holds behind its header.
[[nodiscard]] std::vector<char> body_of(const OnDisk& file) {
    if (file.bytes.size() < sizeof(gpu::CacheHeader)) return {};
    return {file.bytes.begin() + static_cast<std::ptrdiff_t>(sizeof(gpu::CacheHeader)), file.bytes.end()};
}

/// A frame that only clears (the main pass's begin, next, end), its targets held apart as the map's frame builder holds
/// them (a resize keeps the frame); the next makings of its targets, or of it whole, refused as a device out of memory
/// refuses them.
class ClearFrame final : public gpu::Content {
public:
    [[nodiscard]] gpu::Result<void> prepare(const gpu::MainPass& /*pass*/, const gpu::Output& /*output*/) override {
        if (refuse_frames_ == 0) return {};
        --refuse_frames_;
        return gpu::fail("planted: the device refused the frame");
    }
    void release() override {}
    void record(const gpu::FrameContext& f) override {
        f.frames.mark(f.slot, gpu::Mark::offscreen);
        f.pass.begin(f.cmd, f.sync, f.image, {0.25F, 0.5F, 0.75F, 1.0F});
        if (f.pass.composite()) f.pass.next(f.cmd, f.sync);
        f.pass.end(f.cmd, f.sync, f.image);
        f.frames.mark(f.slot, gpu::Mark::main);
        f.frames.mark(f.slot, gpu::Mark::after);
    }
    [[nodiscard]] bool resizes() const noexcept override { return true; }
    [[nodiscard]] gpu::Result<void> prepare_targets(const gpu::MainPass& /*pass*/,
                                                    const gpu::Output& /*output*/) override {
        if (refuse_targets_ == 0) return {};
        --refuse_targets_;
        return gpu::fail("planted: the device refused the frame's targets");
    }
    /// The next `n` makings of its targets refused.
    void refuse_targets(int n) noexcept { refuse_targets_ = n; }
    /// The next `n` prepares of it whole refused.
    void refuse_frames(int n) noexcept { refuse_frames_ = n; }

private:
    int refuse_targets_ = 0;
    int refuse_frames_ = 0;
};

/// The app's map as the session draws it (Session::map), its frame a ClearFrame: made at once, ready once made.
class ClearMap final : public standin::SessionMap {
public:
    [[nodiscard]] std::string make(const gpu::Device& /*device*/, const gpu::PipelineCache& /*cache*/,
                                   gpu::PipelineWatch* /*watch*/) override {
        made_ = true;
        return {};
    }
    [[nodiscard]] bool made() const noexcept override { return made_; }
    void release(gpu::PipelineWatch* /*watch*/) noexcept override { made_ = false; }
    [[nodiscard]] gpu::Content& content() noexcept override { return frame_; }
    [[nodiscard]] bool ready() const noexcept override { return made_; }
    void next(const style::CameraState& /*camera*/, double /*seconds*/) override {}
    [[nodiscard]] standin::MapCounts counts() const noexcept override { return {}; }
    [[nodiscard]] ClearFrame& frame() noexcept { return frame_; }

private:
    ClearFrame frame_;
    bool made_ = false;
};

} // namespace

TEST_CASE("the core's session runs VK bench's order with every stage closed behind it, the colour stage holding "
          "10-bit work alone") {
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("order");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        standin::Session session(*started, session_in(dir));
        std::string why;
        ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
        CHECK(marked(dir).empty());

        // VK bench's first facts: Android's profiles read behind their own stage, after the start.
        const std::string facts = session.facts();
        CHECK(has(facts, "profiles: VP_ANDROID_"));
        CHECK(has(facts, "guard: clear\n"));
        CHECK(marked(dir).empty());

        // 1. The matrix at the frame's 8 bits: the first configuration draws past its first 120 frames, behind the
        // frames stage until then; each other configuration's first frames are behind it again (a new frame's first
        // draws). Nothing is named between steps.
        const std::vector<gpu::Configuration> configurations = matrix(*started->device);
        ATLAS_REQUIRE(!configurations.empty(), "the device draws no configuration");
        const gpu::Configuration pick = started->device->facts().choice;
        MESSAGE(configurations.size() << " configurations, the device picks " << gpu::name_of(pick));
        // A configuration the facts would not pick is a VK bench cell: the marker of its frame's work names it.
        const auto cell_of = [&](const gpu::Configuration& c) { return c == pick ? std::string() : gpu::name_of(c); };
        ATLAS_REQUIRE(session.bench(1, configurations.front(), pills).empty(), "the first configuration");
        CHECK(named(dir).empty());
        CHECK(draw(session, 60) == 60);
        CHECK(marked(dir) == "frames"); // the first 120 frames are guarded
        CHECK(named(dir).empty());
        CHECK(cell_in(dir) == cell_of(configurations.front()));
        CHECK(draw(session, 61) == 61);
        CHECK(marked(dir).empty()); // and after them, nothing
        for (const gpu::Configuration& c : configurations) {
            const std::string refused = session.bench(1, c, pills);
            CHECK_MESSAGE(refused.empty(), gpu::name_of(c) << ": " << refused);
            CHECK(named(dir).empty());
            CHECK(draw(session, 3) == 3);
            // A configuration other than the one drawn: a new frame, whose first draws the frames stage holds.
            CHECK(marked(dir) == (c == configurations.front() ? "" : "frames"));
            CHECK(named(dir).empty());
            CHECK(cell_in(dir) == (c == configurations.front() ? std::string() : cell_of(c)));
            CHECK_FALSE(session.output()->colour().ten_bit());
        }
        // The frame loop at rest: the frames stage ends, and the next draw opens it again.
        session.rest();
        CHECK(marked(dir).empty());
        CHECK(draw(session, 1) == 1);
        CHECK(marked(dir) == "frames");

        // 2. A host switch: the window goes and another comes, the bench drawing the same configuration on it.
        session.detach();
        CHECK_FALSE(session.attached());
        CHECK(marked(dir).empty());
        ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
        CHECK(session.drawing()); // the bench's renderer made again on the new window
        CHECK(named(dir).empty());
        CHECK(draw(session, 3) == 3);
        CHECK(marked(dir) == "frames"); // a new renderer: its first frames guarded
        CHECK(session.bench(1, configurations.front(), pills | standin::bench_flag::texture).empty());

        // 3. The pipelines' timing, as VK bench asks for it after the soak: its caches in the cache stage, its stand-in
        // in the pipelines stage, each named only as it goes.
        const std::string timed = session.pipelines();
        CHECK_MESSAGE(timed.starts_with("vkbench pipelines: this launch "), timed);
        CHECK_FALSE(has(timed, "failed"));
        CHECK(named(dir).empty());
        CHECK(draw(session, 130) == 130);
        CHECK(marked(dir).empty());

        // 4. The colour stage, where the device draws the frame in 10 bits (lavapipe does, offscreen).
        const gpu::Facts& f = started->device->facts();
        if (!f.deepest.ten_bit()) {
            MESSAGE("the colour stage skipped: " << gpu::colour_stage(f));
        } else {
            const bool full = env_on("ATLAS_SESSION_FULL");
            const std::size_t cells = full ? configurations.size() : std::min<std::size_t>(3, configurations.size());
            for (std::size_t i = 0; i < cells; ++i) {
                const gpu::Configuration& c = configurations[i];
                for (const bool at_ten : (i % 2 == 0) ? std::vector{true, false} : std::vector{false, true}) {
                    const std::string refused = session.bench(1, c, pills | (at_ten ? ten : 0U));
                    ATLAS_REQUIRE(refused.empty(), gpu::name_of(c)
                                                       << (at_ten ? " at 10 bits: " : " at 8 bits: ") << refused);
                    CHECK(session.output()->colour().ten_bit() == at_ten);
                    // Open exactly while something of 10 bits is alive.
                    CHECK(session.colour_open() == at_ten);
                    CHECK(named(dir).empty());
                    CHECK(draw(session, 3) == 3);
                    CHECK(marked(dir) == (at_ten ? "colour" : "frames"));
                }
            }
            // Inside the stage again: the window goes (the stage closes with the 10-bit frame and output) and comes
            // back (it opens again); a step while it is gone changes nothing.
            ATLAS_REQUIRE(session.bench(1, configurations.front(), pills | ten).empty());
            CHECK(session.colour_open());
            session.detach();
            CHECK_FALSE(session.colour_open());
            CHECK(marked(dir).empty());
            CHECK(session.bench(1, configurations.front(), pills | ten) ==
                  "no surface is attached (the window went away)");
            CHECK(marked(dir).empty());
            // The window back: the stage opens again for its 10-bit output and frame.
            ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
            CHECK(session.colour_open());
            CHECK(session.output()->colour().ten_bit());
            CHECK(named(dir).empty());
            CHECK(draw(session, 3) == 3);
            session.detach();
            // A window that comes back refused (its swapchain, at 10 bits and at the 8 made in their place): nothing
            // held, the stage closed, nothing on disk. The next window draws at 8, and the next 10-bit step opens the
            // stage again on it.
            CHECK_FALSE(session.attach(std::make_unique<test::OffscreenWindow>(2), size, why));
            CHECK(has(why, "planted: the driver refused the swapchain"));
            CHECK_FALSE(session.attached());
            CHECK_FALSE(session.colour_open());
            CHECK(marked(dir).empty());
            auto last = std::make_unique<test::OffscreenWindow>();
            const test::OffscreenWindow* w = last.get();
            ATLAS_REQUIRE(session.attach(std::move(last), size, why), why);
            CHECK_FALSE(session.colour_open());
            CHECK_FALSE(session.output()->colour().ten_bit());
            ATLAS_REQUIRE(session.bench(1, configurations.front(), pills | ten).empty());
            CHECK(session.colour_open());
            CHECK(session.output()->colour().ten_bit());
            CHECK(named(dir).empty());
            CHECK(draw(session, 3) == 3);
            // A resize inside it: the 10-bit output made again, still inside.
            session.resize({.width = 120, .height = 200});
            CHECK(session.output()->extent().width == 120);
            CHECK(session.output()->colour().ten_bit());
            CHECK(marked(dir) == "colour");
            CHECK(named(dir).empty());
            CHECK(draw(session, 3) == 3);
            session.resize(size);
            // A device loss inside it: the 10-bit frame and output go inside it, it closes, the device is made again
            // behind the start's stages, and the stage opens again for the 10-bit output and frame.
            session.lose_device();
            CHECK(session.drawing());
            CHECK(session.colour_open());
            CHECK(session.output()->colour().ten_bit());
            CHECK(marked(dir) == "colour");
            CHECK(named(dir).empty());
            CHECK(draw(session, 3) == 3);
            CHECK(has(session.facts(), "profiles: VP_ANDROID_")); // read of the physical device, kept across the loss
            // Out of it as VK bench leaves it, in mode 0: nothing of 10 bits is left, the stage is closed, and no
            // output is made in its place (the next step that draws makes the one it needs).
            const int made = w->made();
            CHECK(session.bench(0, configurations.front(), 0).empty());
            CHECK_FALSE(session.colour_open());
            CHECK(session.output() == nullptr);
            CHECK(w->made() == made);
            CHECK(marked(dir).empty());
        }
        CHECK(session.bench(0, configurations.front(), 0).empty());
        CHECK(marked(dir).empty());
        const std::vector<std::string> messages = started->instance->messages().take();
        CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));

        // 5. The close: every stage behind it, its own last; nothing on disk after it.
        session.close();
        CHECK_FALSE(fs::exists(dir / "guard"));
        CHECK(started->device == nullptr);
        CHECK(started->instance == nullptr);
        CHECK(fs::exists(dir / "pipelines.bin")); // its last write
    }
}

TEST_CASE("each renderer's first frames are the frames stage's: a new configuration, a new size, a rebuilt device") {
    // D5.10 guards the first draws, where drivers crash: of every frame the core makes, not of the session's first
    // alone, so a crash in VK bench's second configuration's first frame, or in the first frame after a device loss,
    // leaves a marker. The stage ends after a renderer's 120 frames, when the frame loop rests and with the renderer.
    if (!test::open_session()) return;
    const Folder folder("frames");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        standin::Session session(*started, session_in(dir));
        std::string why;
        ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
        const std::vector<gpu::Configuration> configurations = matrix(*started->device);
        ATLAS_REQUIRE(configurations.size() >= 2, "the device draws " << configurations.size() << " configurations");
        ATLAS_REQUIRE(session.bench(1, configurations[0], pills).empty());
        CHECK(draw(session, 120) == 120);
        CHECK(marked(dir).empty());
        // The panel's health between frames: nothing failed, lost or left undrawn.
        CHECK(session.health() == "vk drawing no failed 0 lost 0 undrawn 0");
        // A second configuration: its first frame is guarded, until its own 120th, the marker naming the frame drawn.
        ATLAS_REQUIRE(session.bench(1, configurations[1], pills).empty());
        CHECK(marked(dir).empty()); // nothing drawn yet
        CHECK(draw(session, 1) == 1);
        CHECK(marked(dir) == "frames");
        CHECK(has(read(dir / "guard"),
                  std::format("\ndrawing frame (configuration {} rgba8)\n", gpu::name_of(configurations[1]))));
        CHECK(draw(session, 118) == 118);
        CHECK(marked(dir) == "frames");
        CHECK(draw(session, 1) == 1);
        CHECK(marked(dir).empty());
        // A new size: the frame made again, its first frames guarded.
        session.resize({.width = 100, .height = 150});
        CHECK(draw(session, 1) == 1);
        CHECK(marked(dir) == "frames");
        // At rest: the stage ends, and opens again at the next draw (still within the 120).
        session.rest();
        CHECK(marked(dir).empty());
        CHECK(draw(session, 1) == 1);
        CHECK(marked(dir) == "frames");
        CHECK(draw(session, 118) == 118);
        CHECK(marked(dir).empty());
        // A device lost and made again: the rebuilt renderer's first frames are guarded, and the health counts it.
        session.lose_device();
        CHECK(session.drawing());
        CHECK(has(session.health(), " failed 0 lost 1 "));
        CHECK(marked(dir).empty());
        CHECK(draw(session, 1) == 1);
        CHECK(marked(dir) == "frames");
        // The renderer gone (mode 0): the stage ends with it.
        CHECK(session.bench(0, configurations[0], 0).empty());
        CHECK(marked(dir).empty());
        session.close();
        CHECK_FALSE(fs::exists(dir / "guard"));
    }
}

TEST_CASE("the frames stage's marker names the frame drawn now, after a switch within the last frame's first 120 too") {
    // VK bench's CI cells draw far fewer than 120 frames (0.8 s), and so does a phone's cell below 30 frames a second,
    // so the next configuration comes while the last one's frames stage is still open. That stage ends with the frame
    // it guarded: nothing of it is on disk until the new frame draws (inside the colour stage, the colour stage's
    // marker alone, naming no frame), and then its marker names the configuration and colour drawn now, at 8 bits and
    // at 10. A frame made again for a new size, within its first 120, the same.
    if (!test::open_session()) return;
    const Folder folder("named");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        standin::Session session(*started, session_in(dir));
        std::string why;
        ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
        const std::vector<gpu::Configuration> configurations = matrix(*started->device);
        ATLAS_REQUIRE(configurations.size() >= 2, "the device draws " << configurations.size() << " configurations");
        const bool ten_here = started->device->facts().deepest.ten_bit();
        if (!ten_here) MESSAGE("at 8 bits alone: " << gpu::colour_stage(started->device->facts()));
        for (const bool at_ten : ten_here ? std::vector{false, true} : std::vector{false}) {
            const std::uint32_t flags = pills | (at_ten ? ten : 0U);
            const std::string between = at_ten ? "colour" : ""; // what is on disk before the new frame draws
            const std::string stage = at_ten ? "colour" : "frames";
            for (const gpu::Configuration& c : {configurations[0], configurations[1], configurations[0]}) {
                ATLAS_REQUIRE(session.bench(1, c, flags).empty(), gpu::name_of(c) << (at_ten ? " at 10 bits" : ""));
                CHECK(marked(dir) == between);
                CHECK(drawing(dir).empty());
                CHECK(draw(session, 3) == 3);
                const std::string frame = std::format("frame (configuration {} {})", gpu::name_of(c),
                                                      gpu::colour_name(session.output()->format()));
                CHECK(marked(dir) == stage);
                CHECK_MESSAGE(drawing(dir) == frame, "the marker: " << read(dir / "guard"));
                CHECK(session.output()->colour().ten_bit() == at_ten);
            }
            // A new size within the frame's first 120: made again, the stage ends, and the next draw names it.
            session.resize({.width = 120, .height = 200});
            CHECK(marked(dir) == between);
            CHECK(drawing(dir).empty());
            CHECK(draw(session, 2) == 2);
            CHECK(marked(dir) == stage);
            CHECK(has(drawing(dir), std::format("(configuration {} ", gpu::name_of(configurations[0]))));
            session.resize(size);
        }
        CHECK(session.bench(0, configurations[0], 0).empty());
        CHECK(marked(dir).empty());
        session.close();
        CHECK_FALSE(fs::exists(dir / "guard"));
    }
}

namespace {

/// Forgets the steps base/durable.hpp's replace() took so far.
void gpu_durable_clear() {
    atlas::durable::Steps& s = atlas::durable::steps();
    const std::scoped_lock lock(s.mutex);
    s.taken.clear();
}

/// Whether replace() put `file` in place since the last clear as it should: its temporary file synced, renamed over
/// it, then its folder synced.
[[nodiscard]] bool gpu_durable_wrote(const fs::path& file) {
    atlas::durable::Steps& s = atlas::durable::steps();
    const std::scoped_lock lock(s.mutex);
    const std::string path = file.string();
    const std::string rename = std::format("rename {}", path);
    const std::string sync_file = std::format("sync {}.tmp", path);
    const std::string sync_folder = std::format("sync {}", atlas::durable::folder_of(path));
    for (std::size_t i = 1; i + 1 < s.taken.size(); ++i) {
        if (s.taken[i] == rename) return s.taken[i - 1] == sync_file && s.taken[i + 1] == sync_folder;
    }
    return false;
}

} // namespace

TEST_CASE("the pipeline cache is written back only where a pipeline was made through it since its last write") {
    // A trim at each level from TRIM_MEMORY_UI_HIDDEN on (BACKGROUND, MODERATE and COMPLETE come as the system makes
    // ready to kill cached processes), the close and the session's first 120 frames ask for a write: each writes only
    // what is new, else nothing, behind no marker.
    if (!test::open_session()) return;
    const Folder folder("cache");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        standin::Session session(*started, session_in(dir));
        std::string why;
        ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
        const std::vector<gpu::Configuration> configurations = matrix(*started->device);
        ATLAS_REQUIRE(configurations.size() >= 2, "the device draws " << configurations.size() << " configurations");
        ATLAS_REQUIRE(session.bench(1, configurations[0], pills).empty());
        CHECK(fs::exists(dir / "pipelines.bin")); // written after the renderer's pipelines were made
        const fs::path file = dir / "pipelines.bin";
        fs::remove(file);
        session.save_cache(); // nothing new: nothing written
        CHECK_FALSE(fs::exists(file));
        CHECK(draw(session, 121) == 121); // the session's first 120 frames ask for one too
        CHECK_FALSE(fs::exists(file));
        CHECK(marked(dir).empty());
        // Another configuration's pipelines: written back as soon as they are made (the write that first holds a VK
        // bench cell's pipelines is the cell's, under its marker), and nothing is new after it. The file synced before
        // its rename and its folder after it (base/durable.hpp).
        gpu_durable_clear();
        ATLAS_REQUIRE(session.bench(1, configurations[1], pills).empty());
        CHECK(fs::exists(file));
        CHECK(gpu_durable_wrote(file));
        fs::remove(file);
        session.save_cache();
        CHECK_FALSE(fs::exists(file));
        // The close writes nothing new either.
        session.close();
        CHECK_FALSE(fs::exists(file));
        CHECK_FALSE(fs::exists(dir / "guard"));
    }
}

TEST_CASE("the pipeline cache is written only where the driver's data is not what its file holds: a second launch "
          "on its folder writes nothing and leaves the first's file byte for byte, a third with one more "
          "configuration's pipelines writes once where the driver keeps them") {
    if (!test::open_session()) return;
    const Folder folder("launches");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    const fs::path file = dir / "pipelines.bin";
    const std::vector<gpu::Configuration> configurations = [&] {
        auto started = gpu::start_guarded(start_in(dir));
        return started ? matrix(*started->device) : std::vector<gpu::Configuration>{};
    }();
    ATLAS_REQUIRE(configurations.size() >= 2, "the device draws " << configurations.size() << " configurations");
    // A launch as the app's: a guarded start on the folder, a session that draws `configuration`'s frame and its first
    // 120 frames (each asks for a write), a trim's write, the close; what the start found of the file, the file after
    // the frame's pipelines were made (the session's first write), and the driver's data then, which the file holds.
    // With `forget`, the file goes once the start has read it, as when the system clears an app's cache folder.
    struct Launch {
        std::string status;
        OnDisk made;
        std::vector<char> driver;
    };
    const auto launch = [&](const gpu::Configuration& configuration, bool forget = false) -> std::optional<Launch> {
        auto started = gpu::start_guarded(start_in(dir));
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, started.has_value(), started.error().reason);
        Launch l{.status = started->cache->status()};
        if (forget) {
            const bool gone = fs::remove(file);
            CHECK(gone);
        }
        standin::Session session(*started, session_in(dir));
        std::string why;
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, session.attach(std::make_unique<test::OffscreenWindow>(), size, why),
                                why);
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, session.bench(1, configuration, pills).empty());
        l.made = on_disk(file);
        const auto data = started->cache->handle().getData();
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, data.has_value(), "the pipeline cache's data");
        l.driver.assign(data->begin(), data->end());
        CHECK(body_of(l.made) == l.driver);
        CHECK(draw(session, 121) == 121);
        session.save_cache();
        session.close();
        // nothing new after the frame's pipelines: the first 120 frames, the trim and the close wrote nothing
        const OnDisk closed = on_disk(file);
        CHECK(closed.inode == l.made.inode);
        CHECK(closed.bytes == l.made.bytes);
        CHECK(marked(dir).empty());
        return l;
    };
    // the first launch finds no file and writes one
    const auto first = launch(configurations[0]);
    ATLAS_REQUIRE(first.has_value());
    CHECK(first->status == "miss: no file");
    ATLAS_REQUIRE(!first->made.bytes.empty());
    // the second finds it, makes every pipeline through it, and writes nothing: the first's file, byte for byte
    const auto second = launch(configurations[0]);
    ATLAS_REQUIRE(second.has_value());
    CHECK(second->status == "hit");
    CHECK(second->made.inode == first->made.inode);
    CHECK(second->made.bytes == first->made.bytes);
    CHECK(second->driver == first->driver);
    // The third makes another configuration's pipelines besides. Where the driver keeps them in its data, the data is
    // not the file's and is written once: a new file, holding it (each launch checks that). Where the driver keeps
    // nothing more (lavapipe's data is its 32-byte header whatever it makes), the data is the file's: nothing written.
    const auto third = launch(configurations[1]);
    ATLAS_REQUIRE(third.has_value());
    CHECK(third->status == "hit");
    const bool more = third->driver != first->driver;
    if (more) {
        CHECK(third->made.inode != first->made.inode);
        CHECK(third->made.bytes != first->made.bytes);
    } else {
        CHECK(third->made.inode == first->made.inode);
        CHECK(third->made.bytes == first->made.bytes);
    }
    MESSAGE("the driver's data: " << first->driver.size() << " bytes after the first launch, the same after the "
                                  << "second, " << third->driver.size() << " after the third ("
                                  << gpu::name_of(configurations[0]) << ", then " << gpu::name_of(configurations[1])
                                  << "), "
                                  << (more ? std::string_view("written once")
                                           : std::string_view("the same as the file's: the driver kept nothing more, "
                                                              "and nothing was written")));
    // A fourth as the third, its file gone once the start read it: the driver's data is the one the start loaded, and
    // still written again, the file it was in being gone (a stat at the save). The same bytes as the third's.
    const auto fourth = launch(configurations[1], true);
    ATLAS_REQUIRE(fourth.has_value());
    CHECK(fourth->status == "hit");
    CHECK(fourth->driver == third->driver);
    CHECK(fourth->made.bytes == third->made.bytes);
}

TEST_CASE("the colour stage closes as soon as nothing of 10 bits is left: refused outputs, a refused remake, a refused "
          "rebuild") {
    // A 10-bit swapchain the driver refuses: the stage closes, and the frame's 8-bit one is made in its place outside
    // it (so the stage never holds 8-bit work); VK bench is told there are no 10 bits here, and is not refused again on
    // this window until it is attached again or the device made again (each reads the surface afresh). A remake refused
    // inside the stage leaves nothing of 10 bits (the old output and the frame went), so the stage closes; the next
    // step opens it again. A device lost inside the stage and made again with its 10-bit output refused goes on at 8
    // bits outside it, or, with the 8-bit one refused too, turns the session off with nothing open and no marker on
    // disk.
    if (!test::open_session()) return;
    const Folder folder("colour");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        standin::Session session(*started, session_in(dir));
        if (!ten_bits_here(*started)) return;
        const gpu::Configuration c = started->device->facts().choice;
        std::string why;

        // 1. The 10-bit output refused as the stage opens: closed, the 8-bit output made outside it.
        auto refusing = std::make_unique<test::OffscreenWindow>(1, true);
        ATLAS_REQUIRE(session.attach(std::move(refusing), size, why), why); // at 8 bits: not refused
        ATLAS_REQUIRE(session.bench(1, c, pills).empty());
        CHECK(draw(session, 2) == 2);
        why = session.bench(1, c, pills | ten);
        MESSAGE("the 10-bit output refused: " << why);
        CHECK(why.starts_with("no 10 bits here: the driver refused a swapchain of "));
        CHECK(has(why, "planted: the driver refused the 10-bit swapchain"));
        CHECK_FALSE(session.colour_open());
        ATLAS_REQUIRE(session.output() != nullptr);
        CHECK_FALSE(session.output()->colour().ten_bit());
        CHECK(marked(dir).empty());
        CHECK(has(session.facts(), "colour.stage: none (the driver refused a swapchain of "));
        // Not tried again on this window while it stays: the next 10-bit step is told at once, nothing made.
        CHECK(session.bench(1, c, pills | ten).starts_with("no 10 bits here: the driver refused"));
        CHECK_FALSE(session.colour_open());
        // The 8-bit steps draw as before, outside the stage.
        CHECK(session.bench(1, c, pills).empty());
        CHECK(draw(session, 2) == 2);
        CHECK(marked(dir) == "frames");
        CHECK_FALSE(session.colour_open());
        session.detach();
        CHECK(marked(dir).empty());

        // 2. A remake refused inside the stage (a resize): the 10-bit frame and output gone, the stage closed, nothing
        // on disk; the next step opens it again with a 10-bit output.
        auto window = std::make_unique<test::OffscreenWindow>();
        test::OffscreenWindow* w = window.get();
        ATLAS_REQUIRE(session.attach(std::move(window), size, why), why); // a new window: 10 bits tried again
        ATLAS_REQUIRE(session.bench(1, c, pills | ten).empty(), "10 bits on a new window");
        CHECK(session.colour_open());
        CHECK(draw(session, 2) == 2);
        w->refuse(1);
        session.resize({.width = 120, .height = 200});
        CHECK(session.output() == nullptr);
        CHECK_FALSE(session.drawing());
        CHECK_FALSE(session.colour_open());
        CHECK(marked(dir).empty());
        ATLAS_REQUIRE(session.bench(1, c, pills | ten).empty(), "10 bits again after a refused remake");
        CHECK(session.colour_open());
        CHECK(session.output()->colour().ten_bit());
        CHECK(draw(session, 2) == 2);
        CHECK(marked(dir) == "colour");

        // 3. A device lost inside the stage, made again with its 10-bit output refused: on at 8 bits, outside it.
        w->refuse(1);
        session.lose_device();
        CHECK(session.drawing());
        CHECK_FALSE(session.colour_open());
        CHECK_FALSE(session.output()->colour().ten_bit());
        CHECK(draw(session, 2) == 2);
        CHECK(marked(dir) == "frames");

        // 4. Into the stage again, then a device lost with every output refused: the session is off, nothing open,
        // nothing on disk, and VK bench's mode 0 has nothing left to close.
        session.detach();
        auto last = std::make_unique<test::OffscreenWindow>();
        test::OffscreenWindow* l = last.get();
        ATLAS_REQUIRE(session.attach(std::move(last), size, why), why);
        ATLAS_REQUIRE(session.bench(1, c, pills | ten).empty(), "10 bits on the last window");
        CHECK(session.colour_open());
        l->refuse(2);
        session.lose_device();
        CHECK_FALSE(session.drawing());
        CHECK_FALSE(session.colour_open());
        CHECK(marked(dir).empty());
        CHECK(
            has(session.facts(), "vulkan.session: off (the swapchain could not be made again after the device's loss"));
        CHECK_FALSE(session.bench(0, c, 0).empty()); // the session is off
        CHECK(marked(dir).empty());
        session.close();
        CHECK_FALSE(fs::exists(dir / "guard"));
    }
}

TEST_CASE("on a headless surface the session's surface, its queries and its outputs are the surface stage's") {
    test::Session probe;
    probe.instance = test::open_instance({.validation = true, .require_validation = test::vulkan_required()});
    if (!probe.instance) return;
    if (!probe.instance->has_extension(vk::EXTHeadlessSurfaceExtensionName)) {
        test::cannot_present(*probe.instance, "the loader offers no VK_EXT_headless_surface");
        return;
    }
    probe.instance.reset();
    const Folder folder("headless");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        standin::Session session(*started, session_in(dir));
        std::string why;
        ATLAS_REQUIRE(session.attach(std::make_unique<test::HeadlessWindow>(test::headless_swapchains()), size, why),
                      why);
        CHECK(marked(dir).empty());
        const std::string facts = session.facts();
        CHECK(has(facts, "surface.formats: "));
        CHECK(has(facts, "surface.present: yes"));
        const gpu::Configuration c = started->device->facts().choice;
        ATLAS_REQUIRE(session.bench(1, c, pills).empty());
        CHECK(draw(session, 5) == 5);
        CHECK(named(dir).empty());
        // The headless surface offers no 10 bits in sRGB: the colour stage refuses, opening nothing.
        const std::string refused = session.bench(1, c, pills | ten);
        if (!refused.empty()) {
            MESSAGE("the colour stage on a headless surface: " << refused);
            CHECK(refused.starts_with("no 10 bits here: "));
        }
        CHECK(session.bench(0, c, 0).empty());
        CHECK_FALSE(session.colour_open());
        session.detach();
        CHECK(marked(dir).empty());
        session.close();
        CHECK_FALSE(fs::exists(dir / "guard"));
    }
}

TEST_CASE("VK bench's mode 0 lets go of the frame and of 10 bits whatever configuration it names, and makes nothing") {
    // VkBenchScreen calls mode 0 as the app leaves (its pause, at ON_STOP) and at the run's end. Whatever configuration
    // it names, one this device lacks included, the renderer goes, and inside the colour stage the 10-bit output too,
    // the stage closing after them; no output is made in their place, so nothing reaches the driver while the app
    // leaves but what goes (on Android 14 the SurfaceView keeps its window in the background, and a swapchain made then
    // would be the surface stage's for nothing). The next step that draws makes the output it needs.
    if (!test::open_session()) return;
    const Folder folder("mode0");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        standin::Session session(*started, session_in(dir));
        if (!ten_bits_here(*started)) return;
        const gpu::Configuration c = started->device->facts().choice;
        const gpu::Configuration lacking{.config = gpu::FrameConfig::d}; // FA's, not built: no device has it
        auto window = std::make_unique<test::OffscreenWindow>();
        const test::OffscreenWindow* w = window.get();
        std::string why;
        ATLAS_REQUIRE(session.attach(std::move(window), size, why), why);
        CHECK(session.bench(1, lacking, pills) == "this device has no configuration D"); // a step is refused it
        // At 8 bits: the renderer goes, the output stays, nothing is made.
        ATLAS_REQUIRE(session.bench(1, c, pills).empty());
        CHECK(draw(session, 2) == 2);
        int made = w->made();
        CHECK(session.bench(0, lacking, 0).empty());
        CHECK_FALSE(session.drawing());
        CHECK(session.output() != nullptr);
        CHECK(w->made() == made);
        CHECK(marked(dir).empty());
        // Inside the colour stage: the 10-bit frame and output go, the stage closes, and no 8-bit output is made in
        // their place, though the configuration named is one the device lacks.
        ATLAS_REQUIRE(session.bench(1, c, pills | ten).empty());
        CHECK(session.colour_open());
        CHECK(draw(session, 2) == 2);
        CHECK(marked(dir) == "colour");
        made = w->made();
        CHECK(session.bench(0, lacking, 0).empty());
        CHECK_FALSE(session.colour_open());
        CHECK(session.output() == nullptr);
        CHECK(w->made() == made);
        CHECK(marked(dir).empty());
        CHECK_FALSE(session.drawing());
        // The next step that draws makes its output, at the depth it asks for.
        ATLAS_REQUIRE(session.bench(1, c, pills).empty());
        CHECK(w->made() == made + 1);
        CHECK_FALSE(session.output()->colour().ten_bit());
        CHECK(draw(session, 2) == 2);
        ATLAS_REQUIRE(session.bench(1, c, pills | ten).empty());
        CHECK(session.output()->colour().ten_bit());
        CHECK(session.bench(0, c, 0).empty());
        CHECK_FALSE(session.colour_open());
        const std::vector<std::string> messages = started->instance->messages().take();
        CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
        session.close();
        CHECK_FALSE(fs::exists(dir / "guard"));
    }
}

TEST_CASE("the Map look's compression switch makes the output again with it, once a change, and the next window's") {
    // The user, 2 November: the swapchain's images with the driver's framebuffer compression by default, and a switch
    // that makes them without it (gpu::Compression), as a phone's swapchain takes it where the driver lets an app ask.
    if (!test::open_session()) return;
    const Folder folder("compression");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        standin::Session session(*started, session_in(dir));
        auto window = std::make_unique<test::OffscreenWindow>();
        const test::OffscreenWindow* w = window.get();
        std::string why;
        ATLAS_REQUIRE(session.attach(std::move(window), size, why), why);
        ATLAS_REQUIRE(session.bench(1, started->device->facts().choice, pills).empty());
        CHECK(draw(session, 2) == 2);
        CHECK(w->compression() == gpu::Compression::driver);
        const int made = w->made();
        session.set_compression(gpu::Compression::off);
        CHECK(w->made() == made + 1);
        CHECK(w->compression() == gpu::Compression::off);
        CHECK(draw(session, 2) == 2);
        session.set_compression(gpu::Compression::off); // no change: nothing is made
        CHECK(w->made() == made + 1);
        // A window come back is made with the switch as it stands, and switched back with the next change.
        auto next = std::make_unique<test::OffscreenWindow>();
        const test::OffscreenWindow* n = next.get();
        ATLAS_REQUIRE(session.attach(std::move(next), size, why), why);
        CHECK(n->compression() == gpu::Compression::off);
        session.set_compression(gpu::Compression::driver);
        CHECK(n->made() == 2);
        CHECK(n->compression() == gpu::Compression::driver);
        CHECK(draw(session, 2) == 2);
        const std::vector<std::string> messages = started->instance->messages().take();
        CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
        session.close();
    }
}

TEST_CASE("a detach on its way (leave): no frame begins on the window going and no output is made for it, until it "
          "goes or another is attached; then the frames are drawn again") {
    // jni/Bridge.cpp's detach says so before it posts the detach and waits: the frame in its acquire gives the wait up
    // within a slice (tests/gpu/frames_vk_test, swapchain_vk_test), and no frame begins from the word to the detach.
    if (!test::open_session()) return;
    const Folder folder("leave");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        standin::Session session(*started, session_in(dir));
        std::string why;
        auto window = std::make_unique<test::OffscreenWindow>();
        const test::OffscreenWindow& going = *window;
        ATLAS_REQUIRE(session.attach(std::move(window), size, why), why);
        ATLAS_REQUIRE(session.bench(1, started->device->facts().choice, pills).empty());
        CHECK(draw(session, 2) == 2);
        session.leave();
        CHECK(draw(session, 3) == 0);
        CHECK(has(session.health(), "undrawn 3 (the window is going)"));
        // nor is an output made for it: a resize posted before its destroy, the remake of a frame that came back out of
        // date (jni/Bridge.cpp's resize and draw)
        CHECK(going.made() == 1);
        session.resize(wider);
        session.remake();
        CHECK(going.made() == 1);
        session.detach();
        // the word went with the window: the next one draws
        ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
        CHECK(draw(session, 2) == 2);
        // another window attached over the one going (attach lets go of the old one first): the word goes with it
        session.leave();
        CHECK(draw(session, 1) == 0);
        ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
        CHECK(draw(session, 2) == 2);
        const std::vector<std::string> messages = started->instance->messages().take();
        CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
        session.close();
    }
}

TEST_CASE("the app's map after a resize refused (its frame's targets at the new size, or the swapchain): the frame is "
          "made afresh at the next frame into the window, once; refused there too, the map is off for the session") {
    if (!test::open_session()) return;
    const Folder folder("refused-resize");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        ClearMap map;
        standin::Session session(*started, session_in(dir));
        CHECK(session.map(&map).empty());
        auto made = std::make_unique<test::OffscreenWindow>();
        test::OffscreenWindow& window = *made;
        std::string why;
        ATLAS_REQUIRE(session.attach(std::move(made), size, why), why);
        CHECK(draw(session, 2) == 2);
        // the frame's targets refused at a new size: it goes, and the next frame makes it afresh
        map.frame().refuse_targets(1);
        session.resize(wider);
        CHECK(session.drawing());
        CHECK(draw(session, 2) == 2);
        // the swapchain refused at a new size: the frame goes with it, and the next frame into the next one makes it
        window.refuse(1);
        session.resize(size);
        CHECK_FALSE(session.drawing());
        session.remake();
        CHECK(session.drawing());
        CHECK(draw(session, 2) == 2);
        // refused at a new size and again at the next frame: one try, then the map is off, as at its first frame
        map.frame().refuse_targets(1);
        map.frame().refuse_frames(1);
        session.resize(wider);
        CHECK(draw(session, 2) == 0);
        CHECK(session.off_reason().starts_with("the map's frame could not be made"));
        const std::vector<std::string> messages = started->instance->messages().take();
        CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
        session.close();
    }
}

TEST_CASE("a window going while its swapchain is made again, and the making refused: the app's map keeps its frame "
          "for the next window, which makes no module and no pipeline, and no frame is let go of") {
    // jni/Bridge.cpp's resize posted before the window's destroy, and its detach's leave() said from the UI thread
    // while the session makes the swapchain again for it (Session::remake_output's check of the word came first); the
    // making gives up once the word is said, refused. The detach that follows keeps the frame (keep_renderer).
    if (!test::open_session()) return;
    const Folder folder("leave-while-made");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        const gpu::Guard& guard = *started->guard;
        ClearMap map;
        standin::Session session(*started, session_in(dir));
        CHECK(session.map(&map).empty());
        auto made = std::make_unique<test::OffscreenWindow>();
        test::OffscreenWindow& window = *made;
        std::string why;
        ATLAS_REQUIRE(session.attach(std::move(made), size, why), why);
        CHECK(draw(session, 2) == 2);
        const gpu::Guard::Made before = guard.made();
        const std::size_t frames = guard.noted("release frame ");
        window.during_next([&session] { session.leave(); });
        session.resize(wider);
        CHECK(window.made() == 1); // the first, the second refused
        CHECK_FALSE(session.drawing());
        CHECK(guard.noted("release frame ") == frames); // the frame stays, for the window's detach to keep
        session.detach();
        ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
        CHECK(draw(session, 2) == 2);
        CHECK(guard.made().modules == before.modules);
        CHECK(guard.made().pipelines == before.pipelines);
        CHECK(guard.noted("release frame ") == frames);
        CHECK(session.off_reason().empty());
        MESSAGE("the window going while its swapchain was made: "
                << before.modules << " modules and " << before.pipelines << " pipelines before, "
                << guard.made().pipelines - before.pipelines
                << " made since; frames let go of: " << guard.noted("release frame ") - frames);
        const std::vector<std::string> messages = started->instance->messages().take();
        CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
        session.close();
    }
}

TEST_CASE("the app's map after a run of resizes to a card and back, each output made at the window's size before it: "
          "at the next frame its output is made again at the window's size, once, and the map draws into it") {
    // The quests page lays the one map out in a card of 380 x 230 dp and back (mapview/MapStage.kt), each change of the
    // surface a resize (VkSurface.surfaceChanged, jni/Bridge.cpp's resize). The user, 2 December: "sometimes the whole
    // map is a lower resolution not native anymore and trees vanish until you restart". On the emulator (D9, Android
    // run 47998198337) each swapchain made at a resize took the window's size before it: the surface still reported its
    // last size (the swapchain's currentExtent), nothing came back out of date, and the card's output stayed.
    if (!test::open_session()) return;
    const Folder folder("card-and-back");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        constexpr vk::Extent2D card{.width = 64, .height = 40};
        constexpr vk::Extent2D between{.width = 80, .height = 100};
        ClearMap map;
        standin::Session session(*started, session_in(dir));
        CHECK(session.map(&map).empty());
        auto made = std::make_unique<test::OffscreenWindow>();
        test::OffscreenWindow& window = *made;
        std::string why;
        ATLAS_REQUIRE(session.attach(std::move(made), size, why), why);
        CHECK(draw(session, 2) == 2);
        window.lag();
        const auto extent = [&session] {
            const gpu::Output* output = session.output();
            return output != nullptr ? output->extent() : vk::Extent2D{};
        };
        const auto shown = [](vk::Extent2D e) { return std::format("{}x{}", e.width, e.height); };
        // to the card, and back in steps, as the card's bounds grow each frame of the way back
        for (const vk::Extent2D to : {card, between, size}) {
            session.resize(to);
            const vk::Extent2D after_resize = extent();
            const int before = window.made();
            const int drawn = draw(session, 3);
            CHECK(extent() == to);
            CHECK(window.made() - before == 1); // made again at the first frame, and not after
            CHECK(drawn == 3);
            MESSAGE("resized to " << shown(to) << ": the output " << shown(after_resize) << " at the resize, "
                                  << shown(extent()) << " after 3 frames (" << window.made() - before
                                  << " made at them), " << drawn << " drawn");
        }
        CHECK(session.off_reason().empty());
        const std::vector<std::string> messages = started->instance->messages().take();
        CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
        session.close();
    }
}

TEST_CASE("an output that never comes at the window's size is made again a few times at most for a size, not at every "
          "frame, and the map draws into it meanwhile; the next size may have it made again as many") {
    // A surface whose size is never the window's (a clamp, or the quarter turn of a phone's display misread): the frame
    // makes its output again at most 3 times for one size of the window (Session::remake_misfit), then draws into the
    // one it has.
    if (!test::open_session()) return;
    const Folder folder("misfit-bound");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        ClearMap map;
        standin::Session session(*started, session_in(dir));
        CHECK(session.map(&map).empty());
        auto made = std::make_unique<test::OffscreenWindow>();
        test::OffscreenWindow& window = *made;
        std::string why;
        ATLAS_REQUIRE(session.attach(std::move(made), size, why), why);
        CHECK(draw(session, 2) == 2);
        window.pin({.width = 72, .height = 120});
        for (const vk::Extent2D to : {wider, size}) {
            session.resize(to);
            const int before = window.made();
            const int drawn = draw(session, 10);
            CHECK(window.made() - before == 3);
            CHECK(drawn == 10);
            MESSAGE("a window of " << to.width << "x" << to.height << " whose outputs are 72x120: "
                                   << window.made() - before << " made again in 10 frames, " << drawn << " drawn");
        }
        CHECK(session.off_reason().empty());
        const std::vector<std::string> messages = started->instance->messages().take();
        CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
        session.close();
    }
}

TEST_CASE("a frame whose try leaves the output at another size asks for the next frame while tries remain: a window "
          "two makes behind is right at the second, and one never given stops asking at the third try") {
    // Engine's cardresize review, 14 December, 2: a try runs only when a frame is drawn, and the bridge draws only when
    // something asks (jni/Bridge.cpp). A frame whose try still left another size than the window's says so (Drawn's
    // again), and the bridge takes it as a skipped frame's: the picture is due again, until the output fits or the
    // tries for the size are spent. Each try's warning says what its remake took (3).
    if (!test::open_session()) return;
    const Folder folder("misfit-again");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        constexpr vk::Extent2D card{.width = 64, .height = 40};
        ClearMap map;
        standin::Session session(*started, session_in(dir));
        CHECK(session.map(&map).empty());
        auto made = std::make_unique<test::OffscreenWindow>();
        test::OffscreenWindow& window = *made;
        std::string why;
        ATLAS_REQUIRE(session.attach(std::move(made), size, why), why);
        CHECK(draw(session, 2) == 2);
        const style::CameraState camera = standin::board_view(size.width, size.height, 1.0);
        // each frame's again, as the bridge reads it; how many went out
        const auto frames = [&session, &camera](int n, int& drawn) {
            std::vector<bool> again;
            for (int i = 0; i < n; ++i) {
                const standin::Drawn d = session.draw(camera, {});
                drawn += d.drawn ? 1 : 0;
                again.push_back(d.again);
            }
            return again;
        };
        const auto extent = [&session] {
            const gpu::Output* output = session.output();
            return output != nullptr ? output->extent() : vk::Extent2D{};
        };
        LogLines log(dir / "log.txt");
        // two makes behind: the resize's and the first try's outputs at the old size, the second try's at the card's
        window.lag(2);
        session.resize(card);
        int before = window.made();
        int drawn = 0;
        const std::vector<bool> lagging = frames(4, drawn);
        CHECK(lagging == std::vector<bool>{true, false, false, false});
        CHECK(extent() == card);
        CHECK(window.made() - before == 2);
        CHECK(drawn == 4);
        // a size never given: the first two tries ask again, the third is the last for the size
        window.pin({.width = 72, .height = 120});
        session.resize(size);
        before = window.made();
        drawn = 0;
        const std::vector<bool> pinned = frames(5, drawn);
        CHECK(pinned == std::vector<bool>{true, true, false, false, false});
        CHECK(window.made() - before == 3);
        CHECK(drawn == 5);
        const std::vector<std::string> lines = log.lines();
        CHECK(any_holds(lines, "made again at the frame (1 of 3) in "));
        CHECK(any_holds(lines, "made again at the frame (3 of 3, the last for this size) in "));
        MESSAGE("two makes behind, each frame's again: " << lagging[0] << lagging[1] << lagging[2] << lagging[3]
                                                         << "; a size never given: " << pinned[0] << pinned[1]
                                                         << pinned[2] << pinned[3] << pinned[4]);
        CHECK(session.off_reason().empty());
        const std::vector<std::string> messages = started->instance->messages().take();
        CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
        session.close();
    }
}

TEST_CASE("an output turned a quarter, as a phone held sideways has, at the window's size turned is no misfit: nothing "
          "is made again at the frames, and its line gives the window's own numbers") {
    // Engine's cardresize review, 14 December, 3: the swapchain's images keep the display's natural orientation (the
    // window's size turned) and the frame turns its own projection. The check, the line and the warning take the
    // output's size as the window sees it (gpu::window_extent): on a phone held sideways a right output read
    // `vk output remade 1080 x 2400 for a window of 2400 x 1080`, D9's own signature to ci/smoke.sh's card pass.
    if (!test::open_session()) return;
    const Folder folder("turned");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        ClearMap map;
        standin::Session session(*started, session_in(dir));
        CHECK(session.map(&map).empty());
        auto made = std::make_unique<test::OffscreenWindow>();
        test::OffscreenWindow& window = *made;
        window.turn();
        std::string why;
        ATLAS_REQUIRE(session.attach(std::move(made), size, why), why);
        CHECK(draw(session, 2) == 2);
        LogLines log(dir / "log.txt");
        session.resize(wider);
        const int before = window.made();
        const int drawn = draw(session, 3);
        const gpu::Output* output = session.output();
        REQUIRE(output != nullptr);
        CHECK(output->extent() == vk::Extent2D{.width = wider.height, .height = wider.width});
        CHECK(gpu::window_extent(*output) == wider);
        CHECK(window.made() - before == 0);
        CHECK(drawn == 3);
        const std::vector<std::string> lines = log.lines();
        CHECK_MESSAGE(any_holds(lines, std::format("vk output remade {} x {} for a window of {} x {}", wider.width,
                                                   wider.height, wider.width, wider.height)),
                      (lines.empty() ? std::string("no line") : lines.back()));
        CHECK(session.off_reason().empty());
        const std::vector<std::string> messages = started->instance->messages().take();
        CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
        session.close();
    }
}

TEST_CASE("the window is told 120 frames a second while the map moves and 60 at rest, once a change, and a window "
          "come back as it stands") {
    // ENGINE.md gain 11: the frame loop says the map moves from its second new camera since it last rested, and that
    // it has come to rest (Session::set_moving). A phone's window is told at once (ANativeWindow_setFrameRate, fixed
    // source, the Map look's Fast refresh on as by default), and only on a change.
    if (!test::open_session()) return;
    const Folder folder("rates");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        standin::Session session(*started, session_in(dir));
        session.set_moving(true); // no window yet: nothing to tell
        session.set_moving(false);
        auto window = std::make_unique<test::OffscreenWindow>();
        window->take_rates();
        const test::OffscreenWindow* w = window.get();
        std::string why;
        ATLAS_REQUIRE(session.attach(std::move(window), size, why), why);
        CHECK(w->rates() == Rates{"60 fixed-source"});
        session.set_moving(true);
        session.set_moving(true); // no change: nothing told
        CHECK(w->rates() == Rates{"60 fixed-source", "120 fixed-source"});
        session.set_moving(false);
        session.set_moving(false);
        CHECK(w->rates() == Rates{"60 fixed-source", "120 fixed-source", "60 fixed-source"});
        // A window come back while the map moves is told 120 at once, and 60 at rest.
        session.set_moving(true);
        auto next = std::make_unique<test::OffscreenWindow>();
        next->take_rates();
        const test::OffscreenWindow* n = next.get();
        ATLAS_REQUIRE(session.attach(std::move(next), size, why), why);
        CHECK(n->rates() == Rates{"120 fixed-source"});
        session.set_moving(false);
        CHECK(n->rates() == Rates{"120 fixed-source", "60 fixed-source"});
        // One that cannot be told (Android 10's) is asked once, when attached, and no more.
        auto deaf = std::make_unique<test::OffscreenWindow>();
        const test::OffscreenWindow* d = deaf.get();
        ATLAS_REQUIRE(session.attach(std::move(deaf), size, why), why);
        session.set_moving(true);
        session.set_moving(false);
        CHECK(d->asked() == 1);
        CHECK(d->rates().empty());
        const std::vector<std::string> messages = started->instance->messages().take();
        CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
        session.close();
    }
}

TEST_CASE("the Map look's Fast refresh off tells the window 60 with default compatibility whatever the map does, on "
          "again as the map stands, once a change, the output untouched") {
    // ENGINE.md gain 11 (the user, 3 November: "Give it a toggle?"): off, the vote of alphas up to 27, so that a rate
    // switch's step in brightness can be told from the driver's flicker; a change tells the window at once, and its
    // swapchain is not made again.
    if (!test::open_session()) return;
    const Folder folder("fastrefresh");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        standin::Session session(*started, session_in(dir));
        session.set_fast_refresh(false); // no window yet: nothing to tell
        auto window = std::make_unique<test::OffscreenWindow>();
        window->take_rates();
        const test::OffscreenWindow* w = window.get();
        std::string why;
        ATLAS_REQUIRE(session.attach(std::move(window), size, why), why);
        ATLAS_REQUIRE(session.bench(1, started->device->facts().choice, pills).empty());
        CHECK(draw(session, 2) == 2);
        CHECK(w->rates() == Rates{"60 default"});
        const int made = w->made();
        // The map moves and rests: nothing more is told, no 120 and so no hold.
        session.set_moving(true);
        session.set_moving(false);
        session.set_fast_refresh(false); // no change: nothing told
        CHECK(w->rates() == Rates{"60 default"});
        // On while the map moves: 120 at once, and the vote follows the move again.
        session.set_moving(true);
        session.set_fast_refresh(true);
        session.set_fast_refresh(true);
        CHECK(w->rates() == Rates{"60 default", "120 fixed-source"});
        session.set_moving(false);
        CHECK(w->rates() == Rates{"60 default", "120 fixed-source", "60 fixed-source"});
        // Off at rest: 60 with default compatibility at once.
        session.set_fast_refresh(false);
        CHECK(w->rates() == Rates{"60 default", "120 fixed-source", "60 fixed-source", "60 default"});
        // The output was never made again, and the frames go on.
        CHECK(w->made() == made);
        CHECK(draw(session, 2) == 2);
        // A window come back while the map moves, the Fast refresh off: 60 with default compatibility, and 120 once on.
        session.set_moving(true);
        auto next = std::make_unique<test::OffscreenWindow>();
        next->take_rates();
        const test::OffscreenWindow* n = next.get();
        ATLAS_REQUIRE(session.attach(std::move(next), size, why), why);
        CHECK(n->rates() == Rates{"60 default"});
        session.set_fast_refresh(true);
        CHECK(n->rates() == Rates{"60 default", "120 fixed-source"});
        const std::vector<std::string> messages = started->instance->messages().take();
        CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
        session.close();
    }
}

TEST_CASE("the frame loop at rest leaves no marker on disk, inside VK bench's colour stage too: a trim from "
          "TRIM_MEMORY_UI_HIDDEN rests it") {
    // So that a routine kill of a cached process rarely finds a marker (D5.10): the frame loop rests when nothing
    // changes and when the app's windows are hidden (a trim at TRIM_MEMORY_UI_HIDDEN, 20, or deeper: BACKGROUND 40,
    // MODERATE 60 and COMPLETE 80 come as the system makes ready to kill cached processes). At rest the frames stage
    // ends, and inside VK bench's colour stage the stage is left as mode 0 leaves it: its 10-bit frame and output go
    // and it closes, so the core alone leaves no marker behind, whatever VK bench's own pause does. A trim below
    // UI_HIDDEN (the app in the foreground) only writes back what is new.
    if (!test::open_session()) return;
    const Folder folder("rest");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        standin::Session session(*started, session_in(dir));
        if (!ten_bits_here(*started)) return;
        const gpu::Configuration c = started->device->facts().choice;
        auto window = std::make_unique<test::OffscreenWindow>();
        const test::OffscreenWindow* w = window.get();
        std::string why;
        ATLAS_REQUIRE(session.attach(std::move(window), size, why), why);
        // At 8 bits: a trim in the foreground goes on drawing; from UI_HIDDEN the frames stage ends, and the frame and
        // its output stay for the frame loop's return.
        ATLAS_REQUIRE(session.bench(1, c, pills).empty());
        CHECK(draw(session, 2) == 2);
        CHECK(marked(dir) == "frames");
        CHECK_FALSE(session.trim(15)); // TRIM_MEMORY_RUNNING_CRITICAL
        CHECK(marked(dir) == "frames");
        CHECK(session.trim(20));
        CHECK(marked(dir).empty());
        CHECK(session.drawing());
        CHECK(draw(session, 1) == 1);
        CHECK(marked(dir) == "frames"); // the frame loop back, within the frame's first 120
        // Inside the colour stage: the frame loop at rest leaves it, as mode 0 does, and nothing is made.
        ATLAS_REQUIRE(session.bench(1, c, pills | ten).empty());
        CHECK(draw(session, 2) == 2);
        CHECK(marked(dir) == "colour");
        int made = w->made();
        session.rest();
        CHECK_FALSE(session.colour_open());
        CHECK_FALSE(fs::exists(dir / "guard"));
        CHECK(session.output() == nullptr);
        CHECK_FALSE(session.drawing());
        CHECK(w->made() == made);
        // VK bench's next 10-bit step opens it again.
        ATLAS_REQUIRE(session.bench(1, c, pills | ten).empty());
        CHECK(session.colour_open());
        CHECK(draw(session, 2) == 2);
        // A trim in the foreground inside it changes nothing; each from UI_HIDDEN leaves nothing on disk, the first
        // leaving the stage, and none writes the pipeline cache (nothing new: the stage's pipelines went through its
        // own).
        CHECK_FALSE(session.trim(15));
        CHECK(session.colour_open());
        CHECK(marked(dir) == "colour");
        const fs::path file = dir / "pipelines.bin";
        ATLAS_REQUIRE(fs::exists(file), "the 8-bit frame's pipelines were written back");
        const auto written = fs::last_write_time(file);
        made = w->made();
        for (const int level : {20, 40, 60, 80}) {
            CHECK(session.trim(level));
            CHECK_FALSE(session.colour_open());
            CHECK_FALSE(fs::exists(dir / "guard"));
        }
        CHECK(fs::last_write_time(file) == written);
        CHECK(w->made() == made);
        CHECK(session.bench(0, c, 0).empty());
        const std::vector<std::string> messages = started->instance->messages().take();
        CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
        session.close();
        CHECK_FALSE(fs::exists(dir / "guard"));
    }
}

TEST_CASE("VK bench's cells: the marker of a cell's work names it, the pick's never; a cell turned off is refused, the "
          "pick never") {
    // VK bench draws configurations, routes, forms and targets the facts would not pick, to measure them (its cells):
    // a crash in a cell's pipelines, its first 120 frames, its going or the pipeline cache's write after its pipelines
    // proves only that cell bad on that driver, so its marker names the cell (gpu/Guard.hpp), and the pick's (the
    // map's frame) never does. A cell the guard turned off is refused before anything is made for it, VK bench going on
    // without it; an off line can never refuse the pick, which follows Vulkan's ladder.
    if (!test::open_session()) return;
    const Folder folder("cells");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    std::string driver;
    std::string version;
    gpu::Configuration pick;
    std::optional<gpu::Configuration> first_cell;
    {
        auto started = gpu::start_guarded(start_in(dir));
        ATLAS_REQUIRE(started.has_value(), started.error().reason);
        std::tie(driver, version) = gpu::guard_key(started->device->facts());
        pick = started->device->facts().choice;
        standin::Session session(*started, session_in(dir));
        std::string why;
        ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
        // Each configuration's first frames: the marker names the cell, or no cell for the pick.
        const std::vector<gpu::Configuration> configurations = matrix(*started->device);
        ATLAS_REQUIRE(configurations.size() >= 2, "the device draws " << configurations.size() << " configurations");
        for (const gpu::Configuration& c : configurations) {
            ATLAS_REQUIRE(session.bench(1, c, pills).empty(), gpu::name_of(c));
            CHECK(draw(session, 2) == 2);
            CHECK(marked(dir) == "frames");
            CHECK_MESSAGE(cell_in(dir) == (c == pick ? std::string() : gpu::name_of(c)), read(dir / "guard"));
            if (c != pick && !first_cell) first_cell = c;
        }
        ATLAS_REQUIRE(first_cell.has_value(), "no configuration besides the pick");
        // At rest: no marker, the cell's with it.
        session.rest();
        CHECK_FALSE(fs::exists(dir / "guard"));
        session.close();
    }
    // An earlier run's crash in that cell turned it off for this driver and build; a line naming the pick as a cell
    // (left by a build whose facts picked another) cannot refuse the pick.
    const gpu::Configuration cell = *first_cell;
    std::ofstream(dir / "off", std::ios::trunc)
        << std::format("{}|{}|session-test|cell|{}|1\n", driver, version, gpu::name_of(cell))
        << std::format("{}|{}|session-test|cell|{}|1\n", driver, version, gpu::name_of(pick));
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), "a cell turned off turned Vulkan off: " << started.error().line);
    CHECK(started->guard_line.empty());
    const std::string off =
        std::format("vk guard cell {} {} attempt 1 {} build session-test", driver, version, gpu::name_of(cell));
    CHECK(started->guard->cell_off(cell) == off);
    CHECK(started->guard->cell_off(pick).empty());
    {
        standin::Session session(*started, session_in(dir));
        const std::string facts = session.facts();
        CHECK_MESSAGE(
            has(facts, std::format("guard.off: {} {} at cell, {} build session-test (this driver and build: VK "
                                   "bench's cell {} is off)\n",
                                   driver, version, gpu::name_of(cell), gpu::name_of(cell))),
            facts);
        auto window = std::make_unique<test::OffscreenWindow>();
        const test::OffscreenWindow* w = window.get();
        std::string why;
        ATLAS_REQUIRE(session.attach(std::move(window), size, why), why);
        ATLAS_REQUIRE(session.bench(1, pick, pills).empty(), "the pick refused");
        CHECK(draw(session, 2) == 2);
        const int made = w->made();
        // The cell is refused with the guard's line, nothing made: the pick's frame goes on.
        CHECK(session.bench(1, cell, pills) == std::format("off (the driver crashed in it: {})", off));
        CHECK(w->made() == made);
        CHECK(draw(session, 1) == 1);
        CHECK(has(drawing(dir), std::format("(configuration {} ", gpu::name_of(pick))));
        CHECK(cell_in(dir).empty());
        // At 10 bits too: an off cell is refused before anything of the colour stage opens.
        CHECK(session.bench(1, cell, pills | ten).starts_with("off (the driver crashed in it: "));
        CHECK_FALSE(session.colour_open());
        CHECK(session.bench(0, pick, 0).empty());
        session.close();
        CHECK_FALSE(fs::exists(dir / "guard"));
    }
}

#else

TEST_CASE("the core's session runs VK bench's order with every stage closed behind it, the colour stage holding "
          "10-bit work alone") {
    MESSAGE("skipped: the Android build has no offscreen output to draw the session's frames into");
}

#endif
