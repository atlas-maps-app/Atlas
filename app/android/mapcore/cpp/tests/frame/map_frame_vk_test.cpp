// The app's map through the core's session on the host's Vulkan (plan-vector K11; frame/MapFrame.hpp,
// standin/Session.hpp's map): the packs the app lists (the bundled render packs, ATLAS_TILES_DIR, as the scene's tests
// take them) opened in the world when it is made and kept across a device's loss; the moment's theme; the pack the
// camera state names drawn, with its profile's rules (TONE off for the living map, on for the regions'; on for every
// pack in the Netherlands); the picture complete once every tile the cover wants is resident and drawn and every fade
// is done, and nothing more due at the same camera after that; the world's wake called as tiles land, and at rest a
// frame for each picture the workers finish (a run of the sun's bits wakes it once), a pan ending in the rest picture;
// the map off and on again; VK bench taking the window and giving it back; a resize with the same formats making no
// shader module and no pipeline, its pictures by day and at night a new session's at that size, and so a window gone
// (no marker on disk meanwhile) and another given; and after the close, no marker of the crash guard on disk. And the
// windows alone, as alpha 22 lists them: at a corner of four frame cells, every cell drawn with its own sun, and a cell
// crossed placing no item again, its picture that of every item placed in the new frame.
#include "base/pymath/PyMath.hpp"
#include "frame/FrameBlock.hpp"
#include "frame/FrameBuilder.hpp"
#include "frame/MapFrame.hpp"
#include "frame/Still.hpp"
#include "fx/FieldCache.hpp"
#include "fx/GpuFields.hpp"
#include "gpu/Guard.hpp"
#include "gpu/Offscreen.hpp"
#include "passes/Labels.hpp"
#include "passes/Walls.hpp"
#include "scene/Cover.hpp"
#include "scene/Heaps.hpp"
#include "scene/ItemTable.hpp"
#include "scene/Residency.hpp"
#include "scene/SunGlobals.hpp"
#include "scene/World.hpp"
#include "standin/Session.hpp"
#include "sun/Buckets.hpp"
#include "tests/gpu/gpu_fixture.hpp"
#include "tests/gpu/session_fixture.hpp"
#include "tests/load/corner.hpp"
#include "text/Fonts.hpp"
#include "view/Camera.hpp"
#include "view/Frames.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace atlas;

#if !defined(__ANDROID__)

namespace {

namespace fs = std::filesystem;
namespace flag = style::theme_flag;

[[nodiscard]] std::string environment(const char* name) {
    const char* v = std::getenv(name); // NOLINT(concurrency-mt-unsafe): read before the test's threads
    return v == nullptr ? std::string() : std::string(v);
}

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

/// A fresh guard folder, removed when the test case ends.
class Folder {
public:
    explicit Folder(std::string_view name)
        : path_(fs::temp_directory_path() / std::format("atlas-map-{}-{}", name, ::getpid())) {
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

/// A guarded start in `dir`, as the façade starts (it presents).
[[nodiscard]] gpu::StartOptions start_in(const fs::path& dir) {
    return {.guard_dir = dir,
            .cache_file = dir / "pipelines.bin",
            .system = "host-test-system",
            .build = "map-test",
            .validation = true,
            .require_validation = test::vulkan_required(),
            .present = true,
            .spirv = 42};
}

/// Whether the host's Vulkan opens the façade's start (a device that presents); else the test skips, saying why.
[[nodiscard]] bool can_start(const fs::path& dir) {
    const auto probe = gpu::start_guarded(start_in(dir));
    if (probe) return true;
    if (auto instance = test::open_instance({}); instance) test::cannot_present(*instance, probe.error().reason);
    return false;
}

/// amsterdam.py's sunny moment of 1 October 2026, 16:00, as Kotlin writes it (tests/style/ThemeTest.cpp's).
[[nodiscard]] style::ThemeBlock sunny() {
    style::ThemeBlock b{};
    b.version = style::theme_block_version;
    b.flags = flag::weather | flag::shadow_blur | flag::cloud_shadows | flag::water_gradient | flag::wet_set;
    b.year = 2026;
    b.month = 10;
    b.day = 1;
    b.hour = 16;
    b.minute = 0;
    b.moment = style::MomentName::sunny;
    b.weather_code = 2;
    b.sky_top = {.r = 0x7F, .g = 0xA6, .b = 0xDA, .a = 255};
    b.sky_horizon = {.r = 0xDC, .g = 0xE7, .b = 0xF2, .a = 255};
    b.haze = {.r = 0xDF, .g = 0xE6, .b = 0xEE, .a = 255};
    b.sun = {.r = 0xFF, .g = 0xEB, .b = 0xCB, .a = 255};
    b.ambient = {.r = 0x93, .g = 0xA6, .b = 0xCC, .a = 255};
    b.ground = {.r = 0xD6, .g = 0xCF, .b = 0xC2, .a = 255};
    b.road = {.r = 0xC9, .g = 0xC1, .b = 0xB4, .a = 255};
    b.water = {.r = 0x4F, .g = 0x75, .b = 0x90, .a = 255};
    b.water_top = {.r = 0xA6, .g = 0xBF, .b = 0xD4, .a = 255};
    b.water_bottom = {.r = 0x2D, .g = 0x50, .b = 0x6C, .a = 255};
    b.shadow = {.r = 0x27, .g = 0x30, .b = 0x5A, .a = 255};
    b.haze_max = 0.22 * 0.85;
    b.sun_k = 1.0;
    b.amb_k = 0.6;
    b.sky_k = 1.0;
    b.shadow_opacity = 0.32;
    b.shadow_blur = 0.6;
    b.cloud_shadows = 0.42;
    const double len = std::sqrt((0.5307 * 0.5307) + (0.2779 * 0.2779) + (0.8006 * 0.8006));
    b.sun_vector = {0.5307 / len, 0.2779 / len, 0.8006 / len};
    b.sun_azimuth = 213.5;
    b.sun_elevation = 16.1;
    b.cloud = 0.42;
    b.cloud_low = 0.1;
    b.wind = 14.0;
    b.gust = 27.0;
    b.wind_direction = 225.0;
    b.temperature = 14.2;
    b.pressure = 1012.5;
    b.visibility = 24000.0;
    b.humidity = 72.0;
    return b;
}

constexpr vk::Extent2D size{.width = 180, .height = 400};

/// The Westerkerk home (amsterdam.py's main camera, tests/frame/scene_vk_test.cpp's) on a 180 × 400 px window at
/// density 1, naming pack `pack`.
[[nodiscard]] style::CameraState home(std::uint64_t pack) {
    style::CameraState c{};
    c.version = style::camera_state_version;
    const double kx = 111320 * pymath::cos(pymath::radians(52.3746));
    c.latitude = 52.3746 + 30.0 / 110540.0;
    c.longitude = 4.8840 - 10.0 / kx;
    c.bearing = 52.0;
    c.pitch = 52.0;
    c.distance = 430.0;
    c.principal_x = 90.0;
    c.principal_y = 192.0;
    c.density = 1.0;
    c.width_px = size.width;
    c.height_px = size.height;
    c.width_dp = size.width;
    c.height_dp = size.height;
    c.flags = style::camera_flag::rest;
    c.pack_id = pack;
    return c;
}

/// The bundled render packs of ATLAS_TILES_DIR as the app lists them: the Westerkerk (1), the canal ring (2).
[[nodiscard]] std::vector<frame::MapPack> bundled(const fs::path& dir) {
    std::vector<frame::MapPack> out;
    std::uint64_t number = 0;
    for (const char* id : {"amsterdam", "grachten"}) {
        frame::MapPack p;
        p.number = ++number;
        p.ref.id = id;
        p.ref.kind = tiles::PackKind::bundled;
        p.ref.path = (dir / (std::string(id) + ".atlas")).string();
        out.push_back(std::move(p));
    }
    return out;
}

/// The tiles the map's last frame drew: each one's handle, its cells and whether its fade is done.
[[nodiscard]] std::vector<std::uint64_t> drawn_tiles(frame::MapFrame& map) {
    std::vector<std::uint64_t> out;
    for (const scene::CoverTile& t : map.world()->cover()->tiles()) {
        out.push_back(t.drawn != nullptr ? t.drawn->handle : 0U);
        out.push_back(t.cells);
        out.push_back(t.fade >= 1.0F ? 1U : 0U);
    }
    return out;
}

/// Draws `camera` until the map's picture is complete (tiles built by the workers, their fades done) and stays so, at
/// most `seconds`; how many frames went out, or -1 when it never completed. A complete picture waits on the named
/// pack's tiles alone, and the packs drawn under it or beside it may take theirs in after (on a slow build, as
/// TSan's, a frame or more after): the workers finish, and the next frame draws the same tiles. The bound catches a
/// picture that never completes, not a slow one (timing gates hold only with ATLAS_TIMED=1, on a quiet machine): 240 s,
/// as look_compare_vk_test's and pinch_audit_vk_test's own loops wait. 30 s was too short for a case in a process of
/// its own on CI's runners, beside other tests (ci/flow, 30 October: the clouds' case under ASan, the Prinsengracht
/// on a wet night under TSan).
int draw_until_complete(standin::Session& session, frame::MapFrame& map, const style::CameraState& camera,
                        double seconds = 240.0) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    int drawn = 0;
    std::optional<std::vector<std::uint64_t>> complete; // the tiles of the last frame, when it was complete
    while (std::chrono::steady_clock::now() < until) {
        const standin::Drawn d = session.draw(camera, {});
        if (d.stale) session.remake();
        drawn += d.drawn ? 1 : 0;
        if (!map.complete()) {
            complete.reset();
            // Nothing fading: the cover waits on the workers' tiles.
            if (!map.animating() && map.world() != nullptr) map.world()->residency().wait_idle();
            continue;
        }
        std::vector<std::uint64_t> tiles = drawn_tiles(map);
        if (complete == tiles) return drawn;
        complete = std::move(tiles);
        map.world()->residency().wait_idle();
    }
    return -1;
}

/// Draws `camera` until the last frame leaves nothing mid-transition (MapFrame::animating: the world's fades, the
/// frame's blend and the passes' own, a label's among them), at most `seconds`; whether it came to rest. A complete
/// picture may still hold a label fading where the camera left it (250 ms of the steady clock), which a fast build
/// draws inside its fade. The bound catches a map that never comes to rest, as draw_until_complete's does: a frame
/// under TSan beside other tests on CI's runners takes seconds, and a fade's end may wait for the frame after it.
bool draw_until_still(standin::Session& session, frame::MapFrame& map, const style::CameraState& camera,
                      double seconds = 240.0) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (map.animating()) {
        if (std::chrono::steady_clock::now() >= until) return false;
        if (session.draw(camera, {}).stale) session.remake();
    }
    return true;
}

/// The theme the last frame drew with.
[[nodiscard]] std::uint32_t drawn_flags(const frame::MapFrame& map) { return map.builder()->state().theme.flags; }

/// What the map's last frame kept of the buildings' triangles and drew from shape records (passes/Kept.cpp's counts),
/// once the GPU is done with it; none without a frame builder or a buildings pass.
[[nodiscard]] passes::Buildings::KeptCounts kept_counts(const frame::MapFrame& map, const gpu::Device& device) {
    device.wait_idle();
    const frame::FrameBuilder* b = map.builder();
    if (b == nullptr) return {};
    for (const std::unique_ptr<frame::Pass>& p : b->passes()) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): "buildings" is passes::Buildings
        if (p->name() == "buildings") return static_cast<const passes::Buildings&>(*p).kept_counts();
    }
    return {};
}

} // namespace

TEST_CASE("the theme takes the profile's rules: TONE off for the living map, on for every other profile") {
    const style::ThemeBlock t = sunny();
    CHECK((frame::with_profile(t, tiles::Profile::living).flags & flag::tone) == 0);
    CHECK((frame::with_profile(t, tiles::Profile::region).flags & flag::tone) != 0);
    // the user's Tone off (a strength of 0) lights every profile without TONE; any other strength keeps the rule
    style::ThemeBlock off = t;
    off.flags |= flag::tone_strength;
    off.tone = 0.0F;
    CHECK((frame::with_profile(off, tiles::Profile::region).flags & flag::tone) == 0);
    off.tone = 0.5F;
    CHECK((frame::with_profile(off, tiles::Profile::region).flags & flag::tone) != 0);
    CHECK((frame::with_profile(off, tiles::Profile::living).flags & flag::tone) == 0);
    CHECK((frame::with_profile(t, tiles::Profile::world_base).flags & flag::tone) != 0);
    style::ThemeBlock toned = t;
    toned.flags |= flag::tone;
    CHECK((frame::with_profile(toned, tiles::Profile::living).flags & flag::tone) == 0);
    // Nothing else changes.
    CHECK((frame::with_profile(toned, tiles::Profile::living).flags | flag::tone) == toned.flags);
}

TEST_CASE("the app's map lists its packs before its world: listed, kept, dropped") {
    frame::MapFrame map(2, nullptr);
    std::vector<frame::MapPack> packs = bundled("/nowhere");
    CHECK(map.set_packs(packs) == "amsterdam listed\ngrachten listed\n");
    CHECK(map.set_packs(bundled("/nowhere")) == "amsterdam kept\ngrachten kept\n");
    std::vector<frame::MapPack> one = bundled("/nowhere");
    one.pop_back();
    CHECK(map.set_packs(std::move(one)) == "amsterdam kept\n");
    // Another file under the same id: a new pack, not the same bytes.
    std::vector<frame::MapPack> moved = bundled("/elsewhere");
    moved.pop_back();
    CHECK(map.set_packs(std::move(moved)) == "amsterdam listed\n");
    CHECK_FALSE(map.made());
    CHECK_FALSE(map.ready());
    CHECK_FALSE(map.complete());
    CHECK(map.drawn_pack().empty());
}

TEST_CASE("the app's map matches thousands of windows listed again by their ids: each kept once, in the listing's "
          "order, one new, one gone and one written again listed anew") {
    // A phone's folder after a long while holds thousands of windows, and each one landing lists them all again
    // (MapController's repack): matched by id, the listing is as before, kept, listed and dropped alike.
    const auto window = [](int i, std::uint64_t time) {
        frame::MapPack p;
        p.number = static_cast<std::uint64_t>(i) + 1U;
        p.ref.id = std::format("window/14/{}/{}", 8400 + (i % 100), 5300 + (i / 100));
        p.ref.kind = tiles::PackKind::window;
        p.ref.path = "/nowhere/" + p.ref.id + ".atlas";
        p.ref.offset = time; // the file's time and size, as the app lists a window
        p.ref.length = 1000U + static_cast<std::uint64_t>(i);
        return p;
    };
    constexpr int n = 5000;
    frame::MapFrame map(2, nullptr);
    std::vector<frame::MapPack> first;
    std::string listed;
    for (int i = 0; i < n; ++i) {
        first.push_back(window(i, 1));
        listed += first.back().ref.id + " listed\n";
    }
    // the same window twice, the same bytes: listed twice, then kept twice
    first.push_back(window(7, 1));
    listed += first.back().ref.id + " listed\n";
    CHECK(map.set_packs(std::move(first)) == listed);
    // backwards, after a new one, without window 3, and window 5 written again (another time)
    std::vector<frame::MapPack> again{window(n, 1)};
    std::string said = again.back().ref.id + " listed\n";
    for (int i = n - 1; i >= 0; --i) {
        if (i == 3) continue;
        again.push_back(window(i, i == 5 ? 2U : 1U));
        said += again.back().ref.id + (i == 5 ? " listed\n" : " kept\n");
    }
    again.push_back(window(7, 1));
    said += again.back().ref.id + " kept\n";
    std::vector<frame::MapPack> same = again;
    CHECK(map.set_packs(std::move(again)) == said);
    // the same listing once more: every pack kept, the twice listed one twice
    std::string kept;
    for (const frame::MapPack& p : same) kept += p.ref.id + " kept\n";
    CHECK(map.set_packs(std::move(same)) == kept);
}

TEST_CASE("the app's map draws through the session: the pack the camera names, complete pictures, rest, a device's "
          "loss, VK bench between, the map off and on, and the close") {
    const std::string tiles_dir = environment("ATLAS_TILES_DIR");
    if (tiles_dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the map is not drawn over the bundled packs here");
        return;
    }
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("draw");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        // The map outlives the session that draws it (the bridge's Core closes its session first): declared before it.
        std::atomic<int> wakes{0};
        frame::MapFrame map(2, [&wakes] { wakes.fetch_add(1); }, {.cache_dir = dir});
        standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
        CHECK(map.set_packs(bundled(tiles_dir)) == "amsterdam listed\ngrachten listed\n");

        // On before a window and before its moment: made, nothing to draw yet.
        CHECK(session.map(&map).empty());
        CHECK(map.made());
        CHECK_FALSE(map.ready());
        CHECK(marked(dir).empty());
        std::string why;
        ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
        CHECK_FALSE(session.drawing()); // no moment yet
        // the attach left the map's pipelines to its first frame: it waits on the app's main thread
        CHECK_FALSE(session.renderer_made());
        map.set_theme(sunny());
        CHECK(session.drawing());

        // The Westerkerk home, the living map named: complete once its tiles are built and faded in, lit with TONE as
        // every pack in the Netherlands (frame::with_pack), though the living map's own profile has none.
        const int first = draw_until_complete(session, map, home(1));
        CHECK(first > 0);
        CHECK(session.renderer_made());
        CHECK(map.drawn_pack() == "amsterdam");
        CHECK((drawn_flags(map) & flag::tone) != 0);
        CHECK(wakes.load() > 0);
        // the picture is final once its tiles' first sun bits have faded in from by day (300 ms from their
        // publication, which may come after the complete picture): nothing more at this camera
        for (int i = 0; i < 120 && map.animating(); ++i) {
            if (session.draw(home(1), {}).stale) session.remake();
        }
        CHECK_FALSE(map.animating());
        // The world holds K17a's noise fields, kept under the app's cache once made for the frame's size.
        {
            const std::span<frame::GlobalProvider* const> globals = map.world()->globals();
            const auto fields =
                std::ranges::find_if(globals, [](frame::GlobalProvider* g) { return g->name() == "fields"; });
            ATLAS_REQUIRE(fields != globals.end(), "the map's world has no noise fields");
            // The provider named "fields" is the map's FieldCache (no RTTI in the core's builds).
            auto* cache =
                static_cast<fx::FieldCache*>(*fields); // NOLINT(cppcoreguidelines-pro-type-static-cast-downcast)
            cache->worker().wait_idle();
            CHECK(fs::exists(dir / "fields"));
        }
        MESSAGE("the Westerkerk complete after " << first << " frames, " << wakes.load() << " wakes; "
                                                 << map.tiles_line());

        // The canal ring named for the same camera: its tiles, lit as the Westerkerk around it (frame::with_pack: in
        // the Netherlands, where the windows draw the New looks, every pack takes TONE).
        const int ring = draw_until_complete(session, map, home(2));
        CHECK(ring > 0);
        CHECK(map.drawn_pack() == "grachten");
        CHECK((drawn_flags(map) & flag::tone) != 0);

        // Past the first 120 frames the frames stage is closed; nothing is named between calls.
        for (int i = 0; i < 130; ++i) (void)session.draw(home(2), {});
        CHECK(marked(dir).empty());

        // Nowhere (mid-Atlantic), no pack named: none drawn, never complete.
        style::CameraState away = home(0);
        away.latitude = 40.0;
        away.longitude = -30.0;
        CHECK(session.draw(away, {}).drawn);
        CHECK(map.drawn_pack().empty());
        CHECK_FALSE(map.complete());

        // A device's loss: the map made again on the new device with its packs, and complete again.
        session.lose_device();
        CHECK(map.made());
        CHECK(session.drawing());
        CHECK(draw_until_complete(session, map, home(1)) > 0);
        CHECK(map.drawn_pack() == "amsterdam");

        // A listing whose bytes are not a pack: refused, saying why, and not kept, so the next listing opens the real
        // one again.
        {
            std::ofstream(dir / "junk.atlas") << "not a pack";
            std::vector<frame::MapPack> junk = bundled(tiles_dir);
            junk[1].ref.path = (dir / "junk.atlas").string();
            const std::string said = map.set_packs(std::move(junk));
            CHECK(said.starts_with("amsterdam kept\ngrachten: "));
            CHECK(map.set_packs(bundled(tiles_dir)) == "amsterdam kept\ngrachten opened\n");
        }
        // The same packs listed again stay open; the canal ring dropped, its number leaves the choice to the world.
        CHECK(map.set_packs(bundled(tiles_dir)) == "amsterdam kept\ngrachten kept\n");
        std::vector<frame::MapPack> one = bundled(tiles_dir);
        one.pop_back();
        CHECK(map.set_packs(std::move(one)) == "amsterdam kept\n");
        CHECK(draw_until_complete(session, map, home(2)) > 0);
        CHECK(map.drawn_pack() == "amsterdam"); // number 2 is gone: the world's own choice holds the target

        // VK bench takes the window, then gives it back to the map.
        const gpu::Configuration pick = started->device->facts().choice;
        CHECK(session.bench(1, pick, 0).empty());
        CHECK(session.draw(home(1), {}).drawn); // the stand-in
        CHECK(session.bench(0, pick, 0).empty());
        CHECK(session.map(&map).empty());
        CHECK(draw_until_complete(session, map, home(1)) > 0);
        // VK bench's mode 0 (its end, its pause) is not the map's to switch off.
        CHECK(session.bench(0, pick, 0).empty());
        CHECK(session.drawing());
        CHECK(session.draw(home(1), {}).drawn);

        // Off: nothing drawn, and what it drew with gone; on again: made again, drawing.
        CHECK(session.map(nullptr).empty());
        CHECK_FALSE(session.drawing());
        CHECK_FALSE(map.made());
        CHECK(session.map(&map).empty());
        CHECK(session.drawing());
        CHECK(draw_until_complete(session, map, home(1)) > 0);
        session.rest();
        CHECK(marked(dir).empty());
    }
    // The session's close let go of the map's world and frame behind the close stage: nothing on disk.
    CHECK(marked(dir).empty());
    CHECK_FALSE(fs::exists(dir / "guard"));
}

TEST_CASE("VK bench's switch of the kept walls' shape records: taken before the map is made and before its first "
          "frame, which say why there is no answer yet; then on lavapipe the same walls kept, none drawn from records "
          "off and the walls' first chunks on, and the next frame builder made takes it") {
    const std::string tiles_dir = environment("ATLAS_TILES_DIR");
    if (tiles_dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the map is not drawn over the bundled packs here");
        return;
    }
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("records");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    {
        frame::MapFrame map(2, nullptr, {.cache_dir = dir});
        standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
        CHECK(map.set_packs(bundled(tiles_dir)) == "amsterdam listed\ngrachten listed\n");
        CHECK(map.set_shape_records(false) == "no map");
        CHECK(session.map(&map).empty());
        CHECK(map.set_shape_records(false) == "no frame drawn yet (the passes not prepared)");
        std::string why;
        ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
        map.set_theme(sunny());
        // A few frames more at the Westerkerk home, each frame slot's last frame known, then the last one's counts.
        const auto drawn = [&] {
            for (int i = 0; i < 3; ++i) CHECK(session.draw(home(1), {}).drawn);
            return kept_counts(map, *started->device);
        };
        // Off from before the first frame: walls kept, none drawn from records.
        CHECK(draw_until_complete(session, map, home(1)) > 0);
        const passes::Buildings::KeptCounts off = drawn();
        CHECK(off.kept[0] > 0);
        CHECK(off.shaped == std::array<std::uint64_t, 3>{});
        CHECK(off.shape_bytes == 0);
        // On (lavapipe makes the records' pipelines): the same walls kept, theirs drawn from records, the roofs' not.
        CHECK(map.set_shape_records(true).empty());
        const passes::Buildings::KeptCounts on = drawn();
        CHECK(on.kept == off.kept);
        CHECK(on.shaped[0] > 0);
        CHECK(on.shaped[2] == 0);
        CHECK(on.shape_bytes > 0);
        // Off again, then the map off and on: its new frame builder takes the switch as it is.
        CHECK(map.set_shape_records(false).empty());
        CHECK(session.map(nullptr).empty());
        CHECK(session.map(&map).empty());
        CHECK(map.set_shape_records(false) == "no frame drawn yet (the passes not prepared)");
        CHECK(draw_until_complete(session, map, home(1)) > 0);
        const passes::Buildings::KeptCounts again = drawn();
        CHECK(again.kept[0] > 0);
        CHECK(again.shape_bytes == 0);
        CHECK(map.set_shape_records(true).empty());
        CHECK(drawn().shape_bytes > 0);
        MESSAGE(std::format("walls kept {} of {} triangles, {} drawn from records ({:.2f} MiB of them)", on.kept[0],
                            on.submitted[0], on.shaped[0], static_cast<double>(on.shape_bytes) / (1 << 20)));
        session.close();
    }
    CHECK_FALSE(fs::exists(dir / "guard"));
}

TEST_CASE("the app's map makes a size the disk does not hold on the GPU before its first frame, which draws with its "
          "fields, where the session has the GPU's noise on; on lavapipe the session takes the CPU's") {
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("noise");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    const style::CameraState camera = home(0); // no pack: the frame's fields alone
    const fx::FieldSize s = fx::size_of(camera.width_px, camera.height_px, camera.density);
    {
        // On a CPU implementation only where the session is told to (the hosts' tests): the phone's GPU's path.
        auto started = gpu::start_guarded(start_in(dir));
        ATLAS_REQUIRE(started.has_value(), started.error().reason);
        frame::MapFrame map(2, nullptr, {.cache_dir = dir});
        standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42, .noise_on_cpu = true});
        CHECK(session.map(&map).empty());
        ATLAS_REQUIRE(map.fields() != nullptr, "the map's world has no noise fields");
        std::string why;
        ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
        map.set_theme(sunny());
        CHECK(map.noise_due(camera));
        CHECK(session.draw(camera, {}).drawn);
        // The first frame drew with them: made on the GPU, behind the noise stage, before it.
        CHECK((map.builder()->state().block.info.x & shaders::FRAME_FIELDS) != 0U);
        CHECK(map.fields()->bound_for(s));
        CHECK(map.fields()->gpu_off().empty());
        CHECK_FALSE(map.noise_due(camera));
        map.fields()->worker().wait_idle();
        CHECK(fx::FieldDisk(dir / "fields").holds(s));
        // VK facts' fields line on the session's device, the GPU's fields among it.
        const std::string line = session.noise([](const gpu::Started& st, std::string_view off) {
            return off.empty()
                       ? fx::fields_line(fx::size_of(96, 64, 2.0), 2, *st.device, *st.cache, st.guard.get(), off)
                       : std::string(off);
        });
        CHECK(line.starts_with("fields 96x64 cpu "));
        CHECK(line.ends_with(" unchecked"));
        CHECK_FALSE(line.contains(" gpu off"));
        session.close();
    }
    {
        // As the emulator's lavapipe and SwiftShader: the CPU's, the GPU making nothing.
        auto started = gpu::start_guarded(start_in(dir));
        ATLAS_REQUIRE(started.has_value(), started.error().reason);
        frame::MapFrame map(2, nullptr);
        standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
        CHECK(session.map(&map).empty());
        std::string why;
        ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
        map.set_theme(sunny());
        CHECK_FALSE(map.noise_due(camera));
        CHECK(session.draw(camera, {}).drawn);
        CHECK(session.noise([](const gpu::Started&, std::string_view off) { return std::string(off); }) ==
              (started->device->facts().hardware ? "" : "a CPU implementation"));
        session.close();
    }
    CHECK_FALSE(fs::exists(dir / "guard"));
}

namespace {

namespace part = style::camera_part;

/// A camera of the map over the bundled packs (home()'s window and pack 1), its target at (`lat`, `lon`).
[[nodiscard]] style::CameraState camera_at(double lat, double lon, double bearing, double pitch, double distance,
                                           std::uint64_t pack = 1) {
    style::CameraState c = home(pack);
    c.latitude = lat;
    c.longitude = lon;
    c.bearing = bearing;
    c.pitch = pitch;
    c.distance = distance;
    return c;
}

/// The hour's weather on a wet night (the night's tones, the sun below the horizon, rain in the hour): the lit
/// streets and their wet cores, the lamps' pools, halos and wet streaks, the streaks on the water, the drizzle's rings
/// and the rain.
[[nodiscard]] style::ThemeBlock wet_night() {
    style::ThemeBlock b = sunny();
    b.flags = (b.flags | flag::night | flag::wet | flag::wet_set) & ~(flag::shadow_blur | flag::cloud_shadows);
    b.moment = style::MomentName::night;
    b.weather_code = 61;
    b.sky_top = {.r = 0x05, .g = 0x08, .b = 0x14, .a = 255};
    b.sky_horizon = {.r = 0x1C, .g = 0x23, .b = 0x40, .a = 255};
    b.haze = {.r = 0x16, .g = 0x1D, .b = 0x36, .a = 255};
    b.ground = {.r = 0x12, .g = 0x15, .b = 0x1F, .a = 255};
    b.road = {.r = 0x1B, .g = 0x1F, .b = 0x2C, .a = 255};
    b.water = {.r = 0x0B, .g = 0x14, .b = 0x22, .a = 255};
    b.water_top = {.r = 0x13, .g = 0x1B, .b = 0x2A, .a = 255};
    b.water_bottom = {.r = 0x03, .g = 0x06, .b = 0x0B, .a = 255};
    b.shadow_opacity = 0.0;
    b.shadow_blur = 0.0;
    b.cloud_shadows = 0.0;
    b.sun_k = 0.0;
    b.sun_vector = {0.0, -1.0, 0.0};
    b.sun_elevation = -21.4;
    b.rain = 1.2;
    return b;
}

/// The golden moment: the wash over the frame.
[[nodiscard]] style::ThemeBlock golden() {
    style::ThemeBlock b = sunny();
    b.flags |= flag::golden;
    b.moment = style::MomentName::golden;
    return b;
}

/// One part of the map's picture as the frame's counters show it: the kinds it alone draws or dispatches (none with it
/// left out), the kinds it shares with other parts (fewer triangles or dispatches with it left out), the composite's
/// step or the frame's mode bit it takes, the parts it is drawn with (left out with any of them), and those whose
/// switch draws it another way (its own draws then others).
struct Part {
    const char* name;
    std::uint64_t bit;
    std::vector<std::string_view> own;
    std::vector<std::string_view> shared;
    std::uint32_t step = 0;     // its composite step, off with it left out
    std::uint32_t mode_bit = 0; // a mode bit the frame takes with it left out
    std::uint64_t needs = 0;
    std::uint64_t changes = 0;
};

/// The kinds a stage that keeps its result runs only where what the result is made of changed since the frame before
/// (the ripple's layer and fused stages, the lit glow's layers and boxes, the soft shadows' mask: Ground's
/// key_shadow_mask): a frame may make its result anew for the frame before's sake, an input that changed at rest (on a
/// slow machine a tile's sun bits that came meanwhile, say), and the next frame keep it.
constexpr std::array<std::string_view, 9> made_anew{"ripple layer", "ripple fused",    "lit glow layer",
                                                    "lit glow box", "lit cores layer", "shadow box",
                                                    "shadow grid",  "shadow mask",     "shadow blur"};

/// A part's work in the last frame: its own kinds' draws and dispatches (and of them, those of the kinds made anew),
/// its shared kinds' triangles and dispatches but those of the kinds made anew, which a frame makes or keeps as their
/// inputs changed whatever the part (at the golden moment, where no streaks are drawn, the water's streaks once showed
/// 27,638 such triangles with everything on, the ripple's layer made anew in that frame, and 1 with their switch),
/// whether its step ran or its mode bit is clear.
struct Work {
    std::uint64_t own = 0;
    std::uint64_t anew = 0;
    std::uint64_t shared = 0;
    bool step = false;
    [[nodiscard]] bool any() const noexcept { return own > 0 || shared > 0 || step; }
};

[[nodiscard]] Work work_of(const frame::FrameBuilder& b, const Part& p) {
    Work w;
    for (const frame::PassCounters& c : b.counters()) {
        for (const frame::KindCount& k : c.kinds()) {
            if (std::ranges::find(p.own, k.kind) != p.own.end()) {
                w.own += k.count.draws + k.count.dispatches;
                if (std::ranges::find(made_anew, k.kind) != made_anew.end())
                    w.anew += k.count.draws + k.count.dispatches;
            }
            if (std::ranges::find(p.shared, k.kind) != p.shared.end() &&
                std::ranges::find(made_anew, k.kind) == made_anew.end())
                w.shared += k.count.triangles + k.count.dispatches;
        }
    }
    const shaders::FrameBlock& block = b.state().block;
    if (p.step != 0U) w.step = (block.layers.steps.x & p.step) != 0U;
    if (p.mode_bit != 0U) w.step = (block.info.x & p.mode_bit) == 0U;
    return w;
}

/// The parts the map's switches leave out, as the frame's counters name their work.
const std::vector<Part>& every_part() {
    static const std::vector<Part> parts{
        {.name = "land and roads",
         .bit = part::ground,
         .own = {"ground above", "ground land", "ground plate", "ground streets", "ground bridges",
                 "ground big roads"}},
        {.name = "water", .bit = part::water, .own = {"ground water"}},
        {.name = "canopy", .bit = part::canopy, .own = {"ground canopy"}},
        // (a big road's lines go with its asphalt)
        {.name = "ground lines",
         .bit = part::ground_lines,
         .own = {"ground over lines"},
         .shared = {"ground marks"},
         .needs = part::ground},
        {.name = "cobblestones", .bit = part::setts, .shared = {"ground marks"}, .needs = part::ground},
        {.name = "canal names", .bit = part::ground_text, .own = {"canal names", "runway designators"}},
        // (a quay wall's faces in one draw: told apart by its triangles)
        {.name = "quay walls", .bit = part::quays, .shared = {"ground quays"}},
        {.name = "quay waterlines", .bit = part::quay_waterlines, .shared = {"ground quays"}},
        {.name = "quay tops", .bit = part::quay_tops, .shared = {"ground quays"}},
        {.name = "sky",
         .bit = part::sky,
         .own = {"ground sky", "ground sun glow", "ground sun disc", "ground city glow"}},
        // (drawn sharp without their blur: a draw a tile)
        {.name = "building shadows",
         .bit = part::building_shadows,
         .own = {"shadow mask", "shadow grid", "shadow box", "shadow blur", "ground soft shadows", "ground shadows"},
         .changes = part::shadow_blur},
        // (drawn sharp without it: the stencil's union; its mask kept at rest, drawn back every frame)
        {.name = "soft shadows",
         .bit = part::shadow_blur,
         .own = {"shadow mask", "shadow grid", "shadow box", "shadow blur", "ground soft shadows"},
         .needs = part::building_shadows},
        {.name = "park shadows", .bit = part::park_shadows, .own = {"ground woods' shadows"}},
        {.name = "cloud shadows", .bit = part::cloud_shadows, .step = shaders::COMPOSITE_CLOUD_SHADOWS},
        // (drawn as they are without the ripple)
        {.name = "reflections",
         .bit = part::reflections,
         .own = {"ground reflections", "ground ripple", "ripple layer", "ripple fused"},
         .needs = part::water,
         .changes = part::ripple},
        {.name = "ripple",
         .bit = part::ripple,
         .own = {"ground ripple", "ripple layer", "ripple fused"},
         .needs = part::water | part::reflections | part::water_streaks},
        {.name = "sun glitter", .bit = part::glitter, .own = {"ground glitter"}, .needs = part::water},
        {.name = "drizzle rings", .bit = part::rings, .own = {"ground rings"}, .needs = part::water},
        {.name = "wind glints", .bit = part::glints, .own = {"ground glints"}, .needs = part::water},
        // (drawn in the reflections' draws: told apart where the reflections are left out)
        {.name = "water streaks",
         .bit = part::water_streaks,
         .shared = {"ground reflections", "ground ripple", "ripple layer", "ripple fused"},
         .needs = part::water},
        {.name = "glowing streets",
         .bit = part::lit_streets,
         .own = {"lit glow layer", "lit glow box", "ground lit glow"}},
        {.name = "wet street shine", .bit = part::wet_cores, .own = {"lit cores layer", "ground lit cores"}},
        {.name = "lamp pools", .bit = part::lamp_pools, .own = {"ground lamp pools"}},
        {.name = "lamp halos", .bit = part::lamp_halos, .shared = {"thing glints"}, .needs = part::furniture},
        {.name = "lamp streaks", .bit = part::lamp_streaks, .shared = {"thing glints"}, .needs = part::furniture},
        {.name = "rain", .bit = part::rain, .step = shaders::COMPOSITE_RAIN},
        {.name = "golden wash", .bit = part::golden_wash, .step = shaders::COMPOSITE_WASH},
        // (drawn as their runs without the GPU's cull)
        {.name = "walls",
         .bit = part::walls,
         .own = {"walls", "near cells"},
         .changes = part::near_cells | part::kept_cull},
        {.name = "close-up walls",
         .bit = part::near_cells,
         .own = {"near cells"},
         .needs = part::walls,
         .changes = part::kept_cull},
        {.name = "roofs", .bit = part::roofs, .own = {"roofs"}, .changes = part::kept_cull},
        {.name = "GPU cull", .bit = part::kept_cull, .own = {"kept cull", "kept scan", "kept scatter"}},
        {.name = "roof edges", .bit = part::roof_edges, .own = {"roof strokes"}},
        {.name = "windows", .bit = part::windows, .own = {"windows"}, .shared = {"window frames", "window glass"}},
        {.name = "window depth", .bit = part::window_depth, .own = {"window parts"}, .needs = part::windows},
        // (the flat detail's stage and draws run while any of its parts is drawn: each told by its mode bit)
        {.name = "shop windows",
         .bit = part::shop_glazing,
         .shared = {"window facades", "window frames", "window glass"},
         .mode_bit = shaders::FRAME_NO_GLAZING},
        {.name = "plinths",
         .bit = part::plinths,
         .shared = {"window facades", "facades"},
         .mode_bit = shaders::FRAME_NO_PLINTHS},
        {.name = "cornices",
         .bit = part::cornices,
         .shared = {"window facades", "facades"},
         .mode_bit = shaders::FRAME_NO_CORNICES},
        {.name = "church windows", .bit = part::church_windows, .own = {"window churches", "church windows"}},
        {.name = "wall materials",
         .bit = part::material_faces,
         .own = {"window materials", "material fills", "material lines"}},
        {.name = "hoist beams", .bit = part::hoist_beams, .own = {"hoist beams"}},
        {.name = "tradition details", .bit = part::kit_details, .own = {"kit lines", "kit shadows", "roof lines"}},
        {.name = "doors",
         .bit = part::doors,
         .own = {"door faces", "door fills", "door outlines", "door numbers"},
         .changes = part::house_numbers},
        {.name = "house numbers", .bit = part::house_numbers, .own = {"door numbers"}, .needs = part::doors},
        {.name = "shopfronts",
         .bit = part::shopfronts,
         .own = {"shop fills", "shop lines", "shop texts", "shop tints"}},
        {.name = "terraces", .bit = part::terraces, .own = {"terrace fills", "terrace lines"}},
        {.name = "open places' glow", .bit = part::open_glows, .own = {"open glows"}},
        {.name = "trees", .bit = part::trees, .own = {"trees", "tree fills", "tree sides"}},
        {.name = "leaf filters", .bit = part::leaf_filters, .mode_bit = shaders::FRAME_NO_CROWNS, .needs = part::trees},
        // (its translucent records the lamps' halos and wet streaks at night)
        {.name = "street furniture",
         .bit = part::furniture,
         .own = {"things", "thing fills", "thing glints"},
         .changes = part::lamp_halos | part::lamp_streaks},
        {.name = "towers and cranes",
         .bit = part::region_items,
         .own = {"towers", "turbines", "cranes", "masts", "gantries", "conveyors", "power lines", "coasters", "woods",
                 "roof masts", "item faces", "item fills", "item parts", "item sides"}},
        {.name = "labels", .bit = part::labels, .own = {"label sprites"}},
        {.name = "routes", .bit = part::routes, .own = {"routes"}},
        {.name = "markers", .bit = part::markers, .own = {"markers"}},
        {.name = "location", .bit = part::location, .own = {"location"}},
        {.name = "frosted glass", .bit = part::frosted, .own = {"boxes", "glass"}},
    };
    return parts;
}

/// A label sprite of `width` x `height` px at one point (markers_vk_test.cpp's).
[[nodiscard]] labels::LabelSprite label_at(std::uint32_t width, std::uint32_t height, double lat, double lon) {
    labels::LabelSprite s;
    s.id = 1;
    s.priority = 1;
    s.measures = {.half = (static_cast<float>(width) / 2.0F) + 8.0F,
                  .pad = 8.0F,
                  .text_height = static_cast<float>(height),
                  .baseline = -4.0F};
    s.points = {{lat, lon}};
    s.own = {.width = width,
             .height = height,
             .pixels = std::vector<std::uint32_t>(std::size_t{width} * height, 0xFF00'00FFU),
             .anchor_x = static_cast<std::int32_t>(width / 2),
             .anchor_y = static_cast<std::int32_t>(height / 2)};
    return s;
}

} // namespace

TEST_CASE("a label's fade keeps the map's frames due at the same camera until it ends, from its first frame on, and a "
          "frame that leaves the labels out ends it: none stops part-faded when a gesture ends on its first frame") {
    const std::string tiles_dir = environment("ATLAS_TILES_DIR");
    if (tiles_dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the map is not drawn over the bundled packs here");
        return;
    }
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("label-fade");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    CHECK(map.set_packs(bundled(tiles_dir)) == "amsterdam listed\ngrachten listed\n");
    CHECK(session.map(&map).empty());
    std::string why;
    ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
    map.set_theme(sunny());
    const style::CameraState at_home = home(1);
    const auto labelled =
        labels::LabelSet::make({label_at(31, 13, at_home.latitude, at_home.longitude)}, 1, 0.0F, 0.0F);
    ATLAS_REQUIRE(labelled.has_value(), labels::describe(labelled.error()));
    map.set_labels(*labelled);
    // the labels' pass of the frames (the canal names may fade beside it: its own fade is what is held here)
    const auto labels_pass = [&]() -> const passes::Labels& {
        const auto all = map.builder()->passes();
        const auto it = std::ranges::find(all, std::string_view("labels"), [](const auto& p) { return p->name(); });
        REQUIRE(it != all.end());
        return static_cast<const passes::Labels&>(**it); // NOLINT(cppcoreguidelines-pro-type-static-cast-downcast)
    };
    const auto mid_fade = [&] {
        return std::ranges::count_if(labels_pass().drawn(),
                                     [](const labels::Drawn& d) { return d.alpha > 0.0F && d.alpha < 1.0F; });
    };

    // At rest at the home: the label placed whole, nothing due.
    ATLAS_REQUIRE(draw_until_complete(session, map, at_home) > 0, "the home never completed");
    ATLAS_REQUIRE(draw_until_still(session, map, at_home), "the home never came to rest");
    CHECK_FALSE(labels_pass().fading());
    CHECK(mid_fade() == 0);
    // Looking away (the parts case's row of doors): the label fades out over 250 ms where it stood, and from that first
    // frame on the frames stay due, whatever the tiles do; at rest it is gone whole.
    const double kx = 111320 * pymath::cos(pymath::radians(52.3746));
    const style::CameraState away = camera_at(52.3746 - (-192.11612399270084 / 110540.0),
                                              4.8840 + (82.21656426574002 / kx), 119.50786615381202, 60.0, 50.0);
    CHECK(session.draw(away, {}).drawn);
    CHECK(labels_pass().fading());
    CHECK(map.animating());
    ATLAS_REQUIRE(draw_until_still(session, map, away), "the row of doors never came to rest");
    CHECK_FALSE(labels_pass().fading());
    CHECK(mid_fade() == 0);
    // Home again: the label comes back in from none, due from its first frame on; and a frame that leaves the labels
    // out ends their fade at once (no frames are due for labels nobody sees).
    CHECK(session.draw(at_home, {}).drawn);
    CHECK(labels_pass().fading());
    CHECK(map.animating());
    style::CameraState without = at_home;
    without.parts |= part::labels;
    CHECK(session.draw(without, {}).drawn);
    CHECK_FALSE(labels_pass().fading());
}

namespace {

/// The sunny moment as the live map writes its hour (MomentName::other), its sun at `azimuth`: a live bucket (0.5°
/// steps, sun/Buckets.hpp), whose bits the sun's workers make and never read from disk. The light's vector stays
/// sunny()'s and the frame's theme holds no azimuth, so the moment's light stays as it was: only the bucket moves.
[[nodiscard]] style::ThemeBlock live(double azimuth) {
    style::ThemeBlock b = sunny();
    b.moment = style::MomentName::other;
    b.sun_azimuth = azimuth;
    return b;
}

/// What the frame loop drew at rest (draw_at_rest): the frames a wake asked for, the frames due after them
/// (MapFrame::animating: fades), and whether it came to rest.
struct AtRest {
    int woken = 0;
    int due = 0;
    bool rested = false;
};

/// The frame loop at rest as a slow phone runs it, where each wake comes between two frames and costs a frame of its
/// own (the GPU's frames starve the workers between them, as on CI's emulator: a frame of 2 s on lavapipe with the
/// water's light on): a frame for each wake as it comes and every frame due, until nothing has come for half a second
/// and the workers are idle with nothing more, at most `seconds`.
AtRest draw_at_rest(standin::Session& session, frame::MapFrame& map, std::atomic<int>& wakes,
                    const style::CameraState& camera, double seconds = 30.0) {
    using clock = std::chrono::steady_clock;
    const auto until = clock::now() + std::chrono::duration<double>(seconds);
    auto quiet_since = clock::now();
    AtRest r;
    while (clock::now() < until) {
        bool draw = false;
        if (wakes.load() > 0) {
            wakes.fetch_sub(1);
            ++r.woken;
            draw = true;
        } else if (map.animating()) {
            ++r.due;
            draw = true;
        }
        if (draw) {
            if (session.draw(camera, {}).stale) session.remake();
            quiet_since = clock::now();
            continue;
        }
        if (clock::now() - quiet_since < std::chrono::milliseconds(500)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        // Half a second with nothing: the workers finish what they were asked for (they wake the loop as they
        // publish), and if nothing more comes the map rests.
        if (map.world() != nullptr) {
            map.world()->residency().wait_idle();
            if (scene::SunGlobals* sun = map.world()->sun()) sun->wait_idle();
        }
        if (wakes.load() == 0 && !map.animating()) {
            r.rested = true;
            break;
        }
    }
    return r;
}

/// The bucket of the sun's bits each tile of the last frame drew with (0: none).
[[nodiscard]] std::vector<std::uint64_t> drawn_buckets(frame::MapFrame& map) {
    std::vector<std::uint64_t> out;
    for (const scene::CoverTile& t : map.world()->cover()->tiles()) out.push_back(t.sun ? t.sun->now->bucket : 0U);
    return out;
}

/// `c` moved `metres` ahead along its bearing.
[[nodiscard]] style::CameraState ahead(style::CameraState c, double metres) {
    const double kx = 111320 * pymath::cos(pymath::radians(c.latitude));
    c.latitude += metres * pymath::cos(pymath::radians(c.bearing)) / 110540.0;
    c.longitude += metres * pymath::sin(pymath::radians(c.bearing)) / kx;
    return c;
}

} // namespace

TEST_CASE("the map at rest draws once for each picture its workers finish, every part on: a run of the sun's bits "
          "wakes it once however many tiles it lights, and a pan ends in the rest picture and its fades") {
    const std::string tiles_dir = environment("ATLAS_TILES_DIR");
    if (tiles_dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the map is not drawn over the bundled packs here");
        return;
    }
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("rest");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    std::atomic<int> wakes{0};
    frame::MapFrame map(2, [&wakes] { wakes.fetch_add(1); }, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    CHECK(map.set_packs(bundled(tiles_dir)) == "amsterdam listed\ngrachten listed\n");
    CHECK(session.map(&map).empty());
    std::string why;
    ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
    // Every part on, as the app's defaults leave them (the camera leaves none out), in the live moment's sun.
    map.set_theme(live(213.5));
    const style::CameraState at_home = home(1);
    CHECK(at_home.parts == 0);
    ATLAS_REQUIRE(draw_until_complete(session, map, at_home) > 0, "the home never completed");
    // The first picture's late parts (the sun's bits, the noise fields) come, and the map rests. (The wakes before the
    // complete picture were its frames'.)
    wakes.store(0);
    const AtRest first = draw_at_rest(session, map, wakes, at_home);
    CHECK(first.rested);
    scene::SunGlobals* sun = map.world()->sun();
    ATLAS_REQUIRE(sun != nullptr, "the map's world has no sun");
    const std::size_t lit = sun->stats().resident;
    MESSAGE(std::format("the sun lights {} resident tiles; the first picture's late parts woke {} frames, {} due", lit,
                        first.woken, first.due));
    ATLAS_REQUIRE(lit >= 2, "the sun lights fewer than two tiles here, so a frame a tile would be one frame too");

    // The sun's azimuth 1° on, a new live bucket: every resident tile's bits made again, a run for each pack drawn (the
    // Westerkerk's and the canal ring's around it), each waking the frame loop once, and their swaps' fades drawn on
    // from there. A tile at a time, a slow phone drew a frame a tile.
    map.set_theme(live(214.5));
    const std::uint64_t bucket = sun::bucket_of(live(214.5)).key;
    CHECK(bucket != sun::bucket_of(live(213.5)).key);
    const std::uint64_t runs = sun->stats().runs;
    wakes.store(0);
    CHECK(session.draw(at_home, {}).drawn); // the frame that asks for the new bucket's bits
    const AtRest moved = draw_at_rest(session, map, wakes, at_home);
    const std::uint64_t ran = sun->stats().runs - runs;
    MESSAGE(std::format("the sun 1° on: {} runs, {} frames woken, {} due", ran, moved.woken, moved.due));
    CHECK(moved.rested);
    CHECK(ran >= 1);
    CHECK(ran < lit + 1); // fewer runs than the tiles they lit: the Westerkerk's pack alone lights `lit`
    CHECK(static_cast<std::uint64_t>(moved.woken) == ran);
    const std::vector<std::uint64_t> buckets = drawn_buckets(map);
    CHECK(std::ranges::count(buckets, bucket) > 0);
    CHECK(std::ranges::all_of(buckets, [bucket](std::uint64_t b) { return b == 0 || b == bucket; }));

    // A pan along the view, as CI's swipe on the home: moving frames, the frame at rest, then the rest picture's fades
    // (a label's) and nothing woken: nothing deferred comes after it (one picture at most, one frame).
    for (int i = 1; i <= 20; ++i) {
        style::CameraState moving = ahead(at_home, 3.0 * i);
        moving.flags = 0;
        CHECK(session.draw(moving, {}).drawn);
    }
    const style::CameraState still = ahead(at_home, 60.0);
    wakes.store(0);
    CHECK(session.draw(still, {}).drawn);
    const AtRest panned = draw_at_rest(session, map, wakes, still);
    MESSAGE(std::format("after the pan: {} frames woken, {} due", panned.woken, panned.due));
    CHECK(panned.rested);
    CHECK(panned.woken <= 1);
}

TEST_CASE("the map leaves out each part its camera's parts name, every layer and effect, and draws them again: each "
          "part's work there by default and none with its switch, the rest drawn; and a group's switch") {
    const std::string tiles_dir = environment("ATLAS_TILES_DIR");
    if (tiles_dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the map is not drawn over the bundled packs here");
        return;
    }
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("parts");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    CHECK(map.set_packs(bundled(tiles_dir)) == "amsterdam listed\ngrachten listed\n");
    CHECK(session.map(&map).empty());
    std::string why;
    ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
    // the fonts of the names on the ground and the house numbers
    ATLAS_REQUIRE(text::shared_fonts().load_folder(ATLAS_FONTS_DIR).has_value());

    // What lies over the map: a label, a marker and a route about the home's target, where the user is, and a frosted
    // pill of the chrome.
    const style::CameraState at_home = home(1);
    const double kx = 111320 * pymath::cos(pymath::radians(52.3746));
    const auto labelled =
        labels::LabelSet::make({label_at(31, 13, at_home.latitude, at_home.longitude)}, 1, 0.0F, 0.0F);
    ATLAS_REQUIRE(labelled.has_value(), labels::describe(labelled.error()));
    map.set_labels(*labelled);
    const std::uint32_t white = 0xFFFF'FFFFU;
    const std::vector<markers::Marker> pins{{.latitude = at_home.latitude,
                                             .longitude = at_home.longitude + (30.0 / kx),
                                             .priority = 5,
                                             .style = markers::Style::pin,
                                             .look = 0,
                                             .look_left = 0}};
    const markers::Image look{.width = 12,
                              .height = 12,
                              .pixels = std::vector<std::uint32_t>(144, 0xFF20'40E0U),
                              .anchor_x = 6,
                              .anchor_y = 12};
    const auto marked = markers::MarkerSet::make(pins, {look}, {}, 1.0F, 1);
    ATLAS_REQUIRE(marked.has_value(), markers::describe(marked.error()));
    map.set_markers(*marked);
    routes::Route way{.width = 6.0F, .colour = 0xFFE0'6020U, .faded = 0xFFE0'6020U, .casing = white};
    for (int k = -5; k <= 5; ++k) {
        way.points.push_back({at_home.latitude, at_home.longitude + ((10.0 * k) / kx), (10.0 * k) + 50.0});
    }
    const auto routed = routes::RouteSet::make({}, {way}, {}, 1.0F, 1);
    ATLAS_REQUIRE(routed.has_value(), routes::describe(routed.error()));
    map.set_routes(*routed);
    const auto over = [&](style::CameraState c) {
        c.flags |= style::camera_flag::location;
        c.location = {.latitude = at_home.latitude, .longitude = at_home.longitude, .accuracy = 12.0F};
        c.keep_out_count = 1;
        c.keep_out[0] = style::KeepOut{.left = 16.0F,
                                       .top = 40.0F,
                                       .right = 164.0F,
                                       .bottom = 80.0F,
                                       .radius = 20.0F,
                                       .blur16 = 24 * 16,
                                       .saturation = 180,
                                       .flags = 1};
        return c;
    };

    // The scenes: each draws its parts by default (with `base` left out throughout: the water's streaks are told from
    // the reflections they draw with at night).
    struct Scene {
        const char* name;
        style::CameraState camera;
        style::ThemeBlock theme;
        std::uint64_t base = 0;
    };
    std::vector<Scene> scenes{
        {.name = "the Westerkerk home on a sunny day", .camera = over(at_home), .theme = sunny()},
        // the Westerkerk's densest row of doors from 50 m (doors_vk_test.cpp's): doors, their numbers, deep windows
        {.name = "the row of doors",
         .camera = camera_at(52.3746 - (-192.11612399270084 / 110540.0), 4.8840 + (82.21656426574002 / kx),
                             119.50786615381202, 60.0, 50.0),
         .theme = sunny()},
        // over the Prinsengracht toward the sun (glitter_vk_test.cpp's)
        {.name = "the Prinsengracht toward the sun",
         .camera = camera_at(52.3756, 4.8846 + (40.0 / kx), 213.5, 70.0, 260.0),
         .theme = sunny()},
        {.name = "the home on a wet night", .camera = at_home, .theme = wet_night(), .base = part::reflections},
        // the street lamps near enough to be drawn (from 1.6 px of focal length over their depth): their halos and
        // their wet streaks
        {.name = "the Prinsengracht on a wet night",
         .camera = camera_at(52.3756, 4.8846 + (40.0 / kx), 213.5, 70.0, 260.0),
         .theme = wet_night(),
         .base = part::reflections},
        {.name = "the home at the golden moment", .camera = at_home, .theme = golden()},
        // the canal ring's Main board (its towers, masts and power lines)
        {.name = "the canal ring's Main board",
         .camera = camera_at(52.3746, 4.884, 52.0, 46.0, 2300.0, 2),
         .theme = sunny()},
        // a wall of shops facing east from 70 m (shopfronts_vk_test.cpp's): their fronts and a café's terrace
        {.name = "the wall of shops facing east",
         .camera =
             camera_at(52.3746 - (297.49641 / 110540.0), 4.8840 + (425.44906 / kx), 269.23868878579214, 60.0, 70.0),
         .theme = sunny()},
    };
    const std::vector<Part>& parts = every_part();
    std::vector<bool> drawn(parts.size(), false); // drawn by default in some scene
    const auto soft_part =
        static_cast<std::size_t>(std::ranges::find(parts, part::shadow_blur, &Part::bit) - parts.begin());
    const auto draw = [&](const Scene& scene, std::uint64_t off) {
        style::CameraState c = scene.camera;
        c.parts = scene.base | off;
        return session.draw(c, {}).drawn;
    };
    // toward the sun: the first bearing whose picture holds the point of the water that mirrors it (glitter_vk_test's)
    map.set_theme(sunny());
    const Part& glitter = *std::ranges::find(parts, part::glitter, &Part::bit);
    for (const double bearing : {213.5, 146.5, 33.5, 326.5}) {
        scenes[2].camera.bearing = bearing;
        ATLAS_REQUIRE(draw_until_complete(session, map, scenes[2].camera) > 0, "the Prinsengracht never completed");
        if (work_of(*map.builder(), glitter).own > 0) break;
    }
    for (const Scene& scene : scenes) {
        const std::string_view scene_name = scene.name;
        CAPTURE(scene_name);
        map.set_theme(scene.theme);
        style::CameraState c = scene.camera;
        c.parts = scene.base;
        ATLAS_REQUIRE(draw_until_complete(session, map, c) > 0, std::format("{} never completed", scene.name));
        // at rest before the reference frame: the scene before may have left a label fading out where it stood
        ATLAS_REQUIRE(draw_until_still(session, map, c), std::format("{} never came to rest", scene.name));
        // and the reference frame once two frames draw the same tiles: a pack beside the named one may let a tile go a
        // frame after rest on a loaded machine, and its work (the row of doors' far wood, its canopy) would then be
        // the reference's alone
        std::vector<std::uint64_t> settled = drawn_tiles(map);
        for (int k = 0; k < 30; ++k) {
            CHECK(draw(scene, 0));
            std::vector<std::uint64_t> now = drawn_tiles(map);
            if (now == settled) break;
            settled = std::move(now);
        }
        std::vector<Work> on;
        on.reserve(parts.size());
        for (const Part& p : parts) on.push_back(work_of(*map.builder(), p));
        // every pass counts its kinds apart: one at the bound folds the next kinds into its last (frame::max_kinds),
        // and a part's own work then reads another's
        for (const frame::PassCounters& counted : map.builder()->counters()) {
            CHECK_MESSAGE(counted.kinds().size() < frame::max_kinds, "a pass's kinds reach frame::max_kinds: raise it");
        }
        // each part left out in turn: every part's work then, and in the frame right after it, with everything drawn
        // again (a stage that keeps its result while its inputs stand makes it anew where they changed since the frame
        // before, which the two need not share: its work made anew is left out of their likeness), and the tiles each
        // of the two drew (the cover may take one in or let one go at rest, a frame's fills and lines more or fewer);
        // then its own once the picture is complete again: a part whose passes the tiles let go of (ENGINE.md's parts:
        // the buildings, trees, things, region items, doors and names on the ground) is drawn once their top-ups are
        // taken and faded in, none of it in the frame right after
        std::vector<std::vector<Work>> with_off(parts.size());
        std::vector<std::vector<Work>> again(parts.size());
        std::vector<Work> back(parts.size());
        std::vector<bool> same_tiles(parts.size(), false);
        std::vector<int> rebuilt(parts.size(), 0);     // the frames to the picture complete again (0: complete at once)
        std::vector<double> let_go(parts.size(), 0.0); // the heaps' MB the switch's frame retired (its passes')
        for (std::size_t i = 0; i < parts.size(); ++i) {
            if ((parts[i].bit & scene.base) != 0U || !on[i].any()) continue;
            const std::uint64_t retired = map.world()->heaps()->stats().retired_bytes;
            CHECK(draw(scene, parts[i].bit));
            const std::uint64_t now_retired = map.world()->heaps()->stats().retired_bytes;
            let_go[i] = now_retired > retired ? static_cast<double>(now_retired - retired) / 1.0e6 : 0.0;
            with_off[i].reserve(parts.size());
            for (const Part& q : parts) with_off[i].push_back(work_of(*map.builder(), q));
            const std::vector<std::uint64_t> tiles = drawn_tiles(map);
            CHECK(draw(scene, 0));
            again[i].reserve(parts.size());
            for (const Part& q : parts) again[i].push_back(work_of(*map.builder(), q));
            same_tiles[i] = tiles == drawn_tiles(map);
            if (!map.complete()) {
                style::CameraState drawn_again = scene.camera;
                drawn_again.parts = scene.base;
                rebuilt[i] = draw_until_complete(session, map, drawn_again);
                CHECK(rebuilt[i] > 0);
            }
            back[i] = work_of(*map.builder(), parts[i]);
        }
        // drawn here: work of its own, its step, or less of what it shares once it is left out
        const auto present = [&](std::size_t i) {
            return !with_off[i].empty() && (on[i].own > 0 || on[i].step || with_off[i][i].shared < on[i].shared);
        };
        std::string lines;
        std::size_t cover_moved = 0; // the switches whose two frames drew other tiles
        for (std::size_t i = 0; i < parts.size(); ++i) {
            if (!present(i)) continue;
            const Part& p = parts[i];
            drawn[i] = true;
            const std::string_view part_name = p.name;
            CAPTURE(part_name);
            // left out: none of its own work, none more of what it shares, its step off; and drawn again
            const Work& off = with_off[i][i];
            CHECK(off.own == 0U);
            CHECK(off.step == false);
            CHECK(off.shared <= on[i].shared);
            CHECK(back[i].any());
            // every other part drawn here drawn as with it (its own draws and dispatches, its step), but those drawn
            // with it
            for (std::size_t j = 0; j < parts.size(); ++j) {
                const Part& q = parts[j];
                if (j == i || !present(j) || (q.needs & p.bit) != 0U) continue;
                const std::string_view other = q.name;
                CAPTURE(other);
                CHECK(with_off[i][j].any());
                if (same_tiles[i] && (q.changes & p.bit) == 0U) {
                    CHECK(with_off[i][j].own - with_off[i][j].anew == again[i][j].own - again[i][j].anew);
                }
                CHECK(with_off[i][j].step == again[i][j].step);
            }
            if (!same_tiles[i]) ++cover_moved;
            lines +=
                std::format("\n  {}: {} draws and dispatches, {} shared{}; with its switch {}, {}{}", p.name, on[i].own,
                            on[i].shared, on[i].step ? ", its step" : "", off.own, off.shared,
                            rebuilt[i] > 0 ? std::format("; its passes let go of ({:.1f} MB of the heaps), back the "
                                                         "frame after with {} and complete {} frames on",
                                                         let_go[i], again[i][i].own, rebuilt[i])
                                           : std::string());
            // the soft shadows' mask in the frame right after a shadows' switch: kept where its key stands
            // (passes/Shadows.cpp's key_shadow_mask), made where something it reads moved meanwhile
            if ((p.bit == part::building_shadows || p.bit == part::shadow_blur) && on[soft_part].own > 0) {
                lines += std::format("; the frame after it {} the soft shadows' mask ({} of its steps)",
                                     again[i][soft_part].anew > 0 ? "made" : "kept", again[i][soft_part].anew);
            }
        }
        MESSAGE(std::format("{} ({} of its switches' two frames drew other tiles):{}", scene.name, cover_moved, lines));
    }
    // Every part the bundled packs show is drawn in one of the scenes; the rest are not in them (no theme park's woods
    // or tracks, no tradition's kit in the Netherlands, no glass or metal wall within reach of these views).
    std::string none;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const std::uint64_t b = parts[i].bit;
        const bool elsewhere = b == part::park_shadows || b == part::kit_details || b == part::material_faces ||
                               b == part::canopy || b == part::ground_text;
        if (!drawn[i] && !elsewhere) {
            const std::string_view part_name = parts[i].name;
            CAPTURE(part_name);
            CHECK(drawn[i]);
        }
        if (!drawn[i]) none += std::format(" {};", parts[i].name);
    }
    MESSAGE(std::format("not drawn in these scenes:{}", none));

    // A group's switch: the facades' detail and the water's light together, and all of the buildings; the trees, the
    // ground and the water the scene draws drawn throughout.
    map.set_theme(sunny());
    const Scene& doors = scenes[1];
    // what the scene draws of them with nothing left out (no tree stands in the row of doors' view: the ranks keep only
    // what the frame can see, so none behind the camera draws)
    CHECK(draw(doors, 0));
    std::vector<std::uint64_t> drawn_there;
    for (const std::uint64_t kept : {part::trees, part::ground, part::water}) {
        if (work_of(*map.builder(), *std::ranges::find(parts, kept, &Part::bit)).any()) drawn_there.push_back(kept);
    }
    CHECK(drawn_there.size() >= 2);
    // the flat detail's stage and draws, which its three parts share: none with all three left out
    const Part flat{.name = "flat detail",
                    .bit = part::shop_glazing | part::plinths | part::cornices,
                    .own = {"window facades", "facades"}};
    CHECK(work_of(*map.builder(), flat).own > 0U);
    for (const std::uint64_t group : {part::facade_detail | part::water_light, part::buildings | part::doors}) {
        CHECK(draw(doors, group));
        CHECK(work_of(*map.builder(), flat).own == 0U);
        for (const Part& p : parts) {
            if ((p.bit & group) == 0U) continue;
            const std::string_view part_name = p.name;
            CAPTURE(part_name);
            CHECK(work_of(*map.builder(), p).own == 0U);
        }
        for (const std::uint64_t kept : drawn_there) {
            const auto it = std::ranges::find(parts, kept, &Part::bit);
            const std::string_view kept_name = it->name;
            CAPTURE(kept_name);
            CHECK(work_of(*map.builder(), *it).any());
        }
    }
    // every building left out: their items take no rank (the frame's ranks hold no building), and come back
    CHECK(draw(doors, part::buildings));
    const std::size_t ranked_without = map.builder()->state().ranks->order().size();
    // (drawn again once their top-ups are taken: the buildings were let go of with their part)
    CHECK(draw(doors, 0));
    CHECK(draw_until_complete(session, map, doors.camera) > 0);
    const std::size_t ranked_with = map.builder()->state().ranks->order().size();
    CHECK(ranked_without < ranked_with);
    MESSAGE(
        std::format("the row of doors' ranks: {} items, {} with the buildings left out", ranked_with, ranked_without));
    // The frame ranks the rows of the tiles it draws alone, those kept under ones fading in among them
    // (Cover::upright), since no pass reads another tile's: they are the rows that the frame ranking every resident
    // tile's rows, as it did before (FrameBuilder::rank_undrawn), gives those tiles, in that order. Two frames at the
    // one camera with no tile taken between them.
    bool compared = false;
    for (int k = 0; k < 20 && !compared; ++k) {
        map.rank_undrawn(true);
        CHECK(draw(doors, 0));
        const frame::FrameState& first = map.builder()->state();
        REQUIRE(first.items != nullptr);
        REQUIRE(first.ranks != nullptr);
        const std::uint64_t changes = first.items->changes();
        const std::vector<std::uint32_t> every(first.ranks->order().begin(), first.ranks->order().end());
        const std::uint32_t others = first.ranks->undrawn();
        map.rank_undrawn(false);
        CHECK(draw(doors, 0));
        const frame::FrameState& state = map.builder()->state();
        REQUIRE(state.items != nullptr);
        REQUIRE(state.ranks != nullptr);
        REQUIRE(state.cover != nullptr);
        if (state.items->changes() != changes) continue;
        std::vector<std::uint32_t> handles;
        for (const scene::CoverTile& t : state.cover->upright()) {
            if (t.drawn != nullptr) handles.push_back(t.drawn->handle);
        }
        const std::span<const std::uint32_t> tile = state.items->tile();
        std::vector<std::uint32_t> want;
        for (const std::uint32_t row : every) {
            if (std::ranges::find(handles, tile[row]) != handles.end()) want.push_back(row);
        }
        CHECK_FALSE(want.empty());
        CHECK(std::ranges::equal(want, state.ranks->order()));
        CHECK(every.size() - want.size() == others);
        MESSAGE(std::format("the row of doors' ranks by tile: {} rows of {} tiles drawn, {} more of other resident "
                            "tiles in view ranked before, {} rows of theirs left out",
                            want.size(), handles.size(), others, state.ranks->undrawn()));
        compared = true;
    }
    CHECK(compared);
    session.close();
}

namespace {

/// A window whose frames the test reads back (the look tool's KeptWindow): offscreen images it keeps hold of.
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

/// The ground (y 0) under upright device point (x, y) of camera `c` at `density`, as passes::water_map's ray finds it;
/// none at the horizon or above.
[[nodiscard]] std::optional<view::Vec3> ground_under(const view::Camera& c, double density, double x, double y) {
    const double u = ((x / density) - c.cx()) / c.focal();
    const double v = ((y / density) - c.cy()) / c.focal();
    const view::Vec3& f = c.forward();
    const view::Vec3& r = c.right();
    const view::Vec3& up = c.up();
    const view::Vec3 d{f.x + (r.x * u) - (up.x * v), f.y + (r.y * u) - (up.y * v), f.z + (r.z * u) - (up.z * v)};
    if (!(d.y < 0)) return std::nullopt;
    const double t = -c.eye().y / d.y;
    return view::Vec3{c.eye().x + (t * d.x), 0.0, c.eye().z + (t * d.z)};
}

/// The upright device point where camera `c` at `density` sees `p`; none behind it.
[[nodiscard]] std::optional<std::array<double, 2>> device_point(const view::Camera& c, double density,
                                                                const view::Vec3& p) {
    const view::Vec3 w{p.x - c.eye().x, p.y - c.eye().y, p.z - c.eye().z};
    const auto dot = [&w](const view::Vec3& a) { return (w.x * a.x) + (w.y * a.y) + (w.z * a.z); };
    const double z = dot(c.forward());
    if (!(z > 0)) return std::nullopt;
    return std::array<double, 2>{(c.cx() + (c.focal() * dot(c.right()) / z)) * density,
                                 (c.cy() - (c.focal() * dot(c.up()) / z)) * density};
}

} // namespace

TEST_CASE("the clouds' shadows of the app's map keep their places on the ground while it pans: where the panned frame "
          "shows a point of the ground, the same shadow lies over it") {
    const std::string tiles_dir = environment("ATLAS_TILES_DIR");
    if (tiles_dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the map is not drawn over the bundled packs here");
        return;
    }
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("clouds");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    CHECK(map.set_packs(bundled(tiles_dir)) == "amsterdam listed\ngrachten listed\n");
    // the clouds' step alone over the scene: no haze, vignette or grain after it
    map.set_screen(false, false, false);
    CHECK(session.map(&map).empty());
    auto window = std::make_unique<KeptWindow>();
    KeptWindow* kept = window.get();
    std::string why;
    ATLAS_REQUIRE(session.attach(std::move(window), size, why), why);
    map.set_theme(sunny());

    // A camera's frame with its clouds' shadows and without them, the camera the frame was drawn with.
    struct Shot {
        gpu::Pixels with;
        gpu::Pixels without;
        std::optional<view::Camera> camera;
    };
    const auto shot = [&](const style::CameraState& c) -> Shot {
        Shot out;
        CHECK(draw_until_complete(session, map, c) >= 0);
        for (const bool clouds : {true, false}) {
            style::CameraState k = c;
            if (!clouds) k.parts |= style::camera_part::cloud_shadows;
            CHECK(session.draw(k, {}).drawn);
            // the app's map reads its clouds on the ground, where it draws them
            CHECK(((map.builder()->state().block.layers.steps.x & shaders::COMPOSITE_CLOUD_GROUND) != 0U) == clouds);
            if (kept->kept == nullptr) return out;
            auto pixels = kept->kept->read(kept->kept->latest());
            CHECK(pixels.has_value());
            if (!pixels) return out;
            (clouds ? out.with : out.without) = std::move(*pixels);
        }
        out.camera = map.builder()->state().view->camera();
        return out;
    };
    const style::CameraState a = home(1);
    style::CameraState b = a;
    // 40 m north and 25 m east of the home's target, as a pan carries the map
    b.latitude += 40.0 / 110540.0;
    b.longitude += 25.0 / (111320 * pymath::cos(pymath::radians(52.3746)));
    const Shot sa = shot(a);
    const Shot sb = shot(b);
    ATLAS_REQUIRE(sa.camera && sb.camera && !sa.without.rgba.empty() && !sb.without.rgba.empty(),
                  "a frame was not read back");
    // the shadow over a pixel: what the clouds' step left of its brightest channel
    const auto shadow = [](const Shot& s, std::uint32_t x, std::uint32_t y) -> std::optional<double> {
        const std::size_t at = ((std::size_t{y} * s.with.width) + x) * 4;
        double lit = 0;
        double shaded = 0;
        for (std::size_t k = 0; k < 3; ++k) {
            if (s.without.rgba[at + k] > lit) {
                lit = s.without.rgba[at + k];
                shaded = s.with.rgba[at + k];
            }
        }
        if (lit < 60) return std::nullopt; // too dark to tell
        return shaded / lit;
    };
    const double density = 1.0;
    std::size_t compared = 0;
    std::size_t kept_place = 0;
    std::size_t shaded = 0;
    for (std::uint32_t y = 0; y < size.height; y += 5) {
        for (std::uint32_t x = 0; x < size.width; x += 5) {
            const auto g = ground_under(*sa.camera, density, x + 0.5, y + 0.5);
            if (!g) continue;
            const auto p = device_point(*sb.camera, density, *g);
            if (!p || (*p)[0] < 0 || (*p)[1] < 0 || (*p)[0] >= size.width || (*p)[1] >= size.height) continue;
            const auto there = shadow(sb, static_cast<std::uint32_t>((*p)[0]), static_cast<std::uint32_t>((*p)[1]));
            const auto here = shadow(sa, x, y);
            if (!here || !there) continue;
            ++compared;
            if (*here < 0.9) ++shaded;
            if (std::abs(*here - *there) < 0.06) ++kept_place;
        }
    }
    MESSAGE(std::format("{} points of the ground in both frames, {} under a shadow; {} with the same shadow after the "
                        "pan",
                        compared, shaded, kept_place));
    CHECK(compared > 400);
    CHECK(shaded > compared / 20); // the clouds do shade the home
    CHECK(kept_place >= compared * 9 / 10);
    session.close();
}

TEST_CASE("the app's map draws every cell in view: at a corner where four frame cells meet, each cell's windows with "
          "their own sun") {
    // The four windows around a corner of four frame cells (tests/load/corner.hpp), listed as alpha 22's PackList lists
    // them (each a pack of its own, numbered; the core takes each into its cell's pack), and the camera 1.6 km from a
    // target a metre inside the south-east one, naming it (PackList.choose: the window whose box holds the target).
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("corner");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    const auto made = test::corner_windows(dir / "windows");
    ATLAS_REQUIRE(made.has_value(), made.error());
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    std::vector<frame::MapPack> packs;
    std::string listed;
    for (const auto& [id, file] : made->windows) {
        frame::MapPack p;
        p.number = packs.size() + 1;
        p.ref.id = id;
        p.ref.kind = tiles::PackKind::window;
        p.ref.path = file.string();
        packs.push_back(std::move(p));
        listed += id + " listed\n";
    }
    CHECK(map.set_packs(std::move(packs)) == listed);
    CHECK(session.map(&map).empty());
    std::string why;
    ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
    map.set_theme(sunny());
    style::CameraState c = home(made->windows.size()); // the south-east window, listed last
    c.latitude = made->lat0 - (1.0 / 110540.0);
    c.longitude = made->lon0 + (1.0 / made->kx);
    c.distance = 1600.0;
    ATLAS_REQUIRE(draw_until_complete(session, map, c) > 0, "the corner never completed");
    CHECK(map.drawn_pack() == made->cells.back());
    // The packs beside the one named take their tiles and their sun after it (a complete picture waits on its own):
    // drawn until every cell's tile is drawn with its bits, at most 40 frames.
    scene::World& w = *map.world();
    REQUIRE(w.sun() != nullptr);
    std::vector<std::string> drawn;
    std::size_t lit = 0;
    for (int k = 0; k < 40 && (drawn.size() < made->cells.size() || lit < w.cover()->tiles().size()); ++k) {
        w.residency().wait_idle();
        w.sun()->wait_idle();
        if (session.draw(c, {}).stale) session.remake();
        drawn.clear();
        lit = 0;
        for (const scene::CoverTile& t : w.cover()->tiles()) {
            if (std::ranges::find(drawn, t.drawn->pack) == drawn.end()) drawn.push_back(t.drawn->pack);
            if (t.sun && t.sun_base != scene::no_sun) ++lit;
        }
    }
    std::ranges::sort(drawn);
    std::vector<std::string> cells = made->cells;
    std::ranges::sort(cells);
    CHECK(drawn == cells);
    CHECK(lit == w.cover()->tiles().size());
    CHECK(map.drawn_pack() == made->cells.back());
    MESSAGE(w.cover()->tiles().size() << " tiles drawn from " << drawn.size() << " cells, " << lit
                                      << " with their sun; " << map.tiles_line());
    session.close();
}

TEST_CASE("the app's map crossing a frame cell places no item again: each frame's place moves, from the crossing's "
          "frame on, and the picture is the one of every item placed in the new frame, to the pixel") {
    // The corner's windows (tests/load/corner.hpp) listed as the case above lists them, the camera 1.6 km from a target
    // a metre inside the south-east one, then a metre inside the south-west one, each named: the frame drawn becomes
    // the south-west cell's (a frame cell crossed), where every resident tile's items were placed again, each row
    // rewritten. Their rows keep their tiles' points, none masked again (scene/World.hpp: items_masked_again, no window
    // being a coarser pack's), and the places of the frames move, each from the crossing's own frame on its frame's map
    // into the new frame drawn. Once still there, the picture is the one drawn after every item is placed in the frame
    // drawn as a crossing placed them before (World::place_items_in_frame), to the pixel: the clouds' shadows and the
    // screen's grain off, so that nothing moves with the clock (two pictures at rest are the same, and so is a third).
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("crossing");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    const auto made = test::corner_windows(dir / "windows");
    ATLAS_REQUIRE(made.has_value(), made.error());
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    std::vector<frame::MapPack> packs;
    std::string listed;
    for (const auto& [id, file] : made->windows) {
        frame::MapPack p;
        p.number = packs.size() + 1;
        p.ref.id = id;
        p.ref.kind = tiles::PackKind::window;
        p.ref.path = file.string();
        packs.push_back(std::move(p));
        listed += id + " listed\n";
    }
    CHECK(map.set_packs(std::move(packs)) == listed);
    map.set_screen(false, false, false);
    CHECK(session.map(&map).empty());
    auto output = std::make_unique<KeptWindow>();
    KeptWindow* kept = output.get();
    std::string why;
    ATLAS_REQUIRE(session.attach(std::move(output), size, why), why);
    map.set_theme(sunny());
    // a metre inside window `window` (0 north-west, 1 north-east, 2 south-west, 3 south-east), naming it
    const auto inside = [&](std::size_t window) {
        style::CameraState c = home(window + 1);
        const std::array<double, 2> p = made->at(window % 2 == 1 ? 1.0 : -1.0, window >= 2 ? -1.0 : 1.0);
        c.latitude = p[0];
        c.longitude = p[1];
        c.distance = 1600.0;
        c.parts |= style::camera_part::cloud_shadows;
        return c;
    };
    const style::CameraState east = inside(3);
    ATLAS_REQUIRE(draw_until_complete(session, map, east) > 0, "the south-east window never completed");
    ATLAS_REQUIRE(draw_until_still(session, map, east), "the south-east window never came to rest");
    CHECK(map.drawn_pack() == made->cells[3]);
    scene::World& w = *map.world();
    const scene::ItemTable& items = *w.items();
    const std::optional<view::GroundFrame> before = w.frames().current();
    const std::uint64_t masked = w.items_masked_again();
    // Every resident tile's rows at their tile's points, carried into the frame drawn by its frame's place (as
    // view::convert carries them, to rounding); how many a place other than the frame drawn's carries.
    const auto carried = [&]() -> std::size_t {
        const std::optional<view::GroundFrame>& drawn = w.frames().current();
        if (!drawn) return 0;
        std::size_t out = 0;
        std::size_t wrong = 0;
        for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
            for (std::size_t i = 0; i < t->rows.size() && i < t->items.size(); ++i) {
                const scene::ItemSpec& spec = t->items[i];
                const std::uint32_t row = t->rows[i];
                if (!items.alive(row)) continue;
                const scene::ItemPlace& at = items.places()[items.place()[row]];
                const view::Vec3 p = view::convert(t->frame, *drawn, {spec.x, spec.y, spec.z});
                const view::Vec3 cut = view::convert(t->frame, *drawn, {spec.cut_x, 0.0, spec.cut_z});
                const bool right = items.x()[row] == spec.x && items.z()[row] == spec.z &&
                                   std::abs(at.x(spec.x) - p.x) < 1e-6 && std::abs(at.z(spec.z) - p.z) < 1e-6 &&
                                   std::abs(at.x(spec.cut_x) - cut.x) < 1e-6 &&
                                   std::abs(at.z(spec.cut_z) - cut.z) < 1e-6;
                wrong += right ? 0U : 1U;
                out += t->frame != *drawn ? 1U : 0U;
            }
        }
        CHECK(wrong == 0);
        return out;
    };
    CHECK(carried() > 0);
    // The crossing: the first frame drawn at the south-west window whose frame drawn is its cell's, its places moved.
    const style::CameraState west = inside(2);
    for (int k = 0; k < 40 && w.frames().current() == before; ++k) {
        if (session.draw(west, {}).stale) session.remake();
    }
    ATLAS_REQUIRE(w.frames().current() != before, "the frame drawn never became the south-west cell's");
    CHECK(map.drawn_pack() == made->cells[2]);
    CHECK(carried() > 0);
    ATLAS_REQUIRE(draw_until_complete(session, map, west) > 0, "the south-west window never completed");
    ATLAS_REQUIRE(draw_until_still(session, map, west), "the south-west window never came to rest");
    CHECK(map.drawn_pack() == made->cells[2]);
    CHECK(w.items_masked_again() == masked);
    const std::size_t in_other_frames = carried();
    CHECK(in_other_frames > 0);
    // The frame drawn at the south-west window now, as its image holds it.
    const auto picture = [&]() -> std::optional<gpu::Pixels> {
        if (!session.draw(west, {}).drawn || kept->kept == nullptr) return std::nullopt;
        auto pixels = kept->kept->read(kept->kept->latest());
        if (!pixels) return std::nullopt;
        return std::move(*pixels);
    };
    const std::optional<gpu::Pixels> first = picture();
    const std::optional<gpu::Pixels> second = picture();
    ATLAS_REQUIRE(first.has_value() && second.has_value(), "the south-west window's pictures were not read");
    ATLAS_REQUIRE(*first == *second, "two pictures at rest differ: something moves with the clock");
    w.place_items_in_frame();
    const std::optional<gpu::Pixels> placed_in_frame = picture();
    ATLAS_REQUIRE(placed_in_frame.has_value(), "the picture after the full placement was not read");
    std::size_t differ = 0;
    const std::size_t bytes = std::min(first->rgba.size(), placed_in_frame->rgba.size());
    for (std::size_t i = 0; i + 4 <= bytes; i += 4) {
        bool same = true;
        for (std::size_t k = 0; k < 4; ++k) same = same && first->rgba[i + k] == placed_in_frame->rgba[i + k];
        differ += same ? 0U : 1U;
    }
    CHECK(differ == 0);
    CHECK(*first == *placed_in_frame);
    MESSAGE(std::format("crossed into {}: {} rows masked again, {} of {} rows in other frames' places, {} pixels "
                        "differ after the full placement",
                        made->cells[2], w.items_masked_again() - masked, in_other_frames, items.live(), differ));
    session.close();
}

namespace {

/// The frame the window holds last, read back (none before its first, or where it cannot be read).
[[nodiscard]] std::optional<gpu::Pixels> last_picture(const KeptWindow& window) {
    if (window.kept == nullptr) return std::nullopt;
    auto pixels = window.kept->read(window.kept->latest());
    if (!pixels) return std::nullopt;
    return std::move(*pixels);
}

/// Draws `camera` until the picture is complete and nothing in it moves, then until two frames in a row are final
/// (frame/Still.hpp: complete, the sun done with them, its shadows in) and read back the same (at most 60 more
/// frames); that picture, or none where it never settled. complete() and animating() do not wait for the sun's
/// workers, and two frames drawn before a tile's bits come read back the same too: by day the picture then changes
/// once more, under a comparison (a slow build's, as TSan's). A frame that is not final is followed to its rest (the
/// bits it takes cross-fade in, which is the map's own animating).
[[nodiscard]] std::optional<gpu::Pixels> settled_picture(standin::Session& session, frame::MapFrame& map,
                                                         const KeptWindow& window, const style::CameraState& camera) {
    if (draw_until_complete(session, map, camera) <= 0 || !draw_until_still(session, map, camera)) return std::nullopt;
    std::optional<gpu::Pixels> last;
    for (int i = 0; i < 60; ++i) {
        frame::Still still(map); // the sun's work before the frame
        if (session.draw(camera, {}).stale) session.remake();
        if (!still.final_frame()) {
            last.reset();
            if (!draw_until_still(session, map, camera)) return std::nullopt;
            continue;
        }
        std::optional<gpu::Pixels> now = last_picture(window);
        if (!now) return std::nullopt;
        if (last && *last == *now) return now;
        last = std::move(now);
    }
    return std::nullopt;
}

/// How many pixels of `a` and `b` (the same size) differ in any channel.
[[nodiscard]] std::size_t pixels_apart(const gpu::Pixels& a, const gpu::Pixels& b) {
    if (a.rgba.size() != b.rgba.size()) return a.rgba.size() / 4;
    std::size_t n = 0;
    for (std::size_t i = 0; i + 4 <= a.rgba.size(); i += 4) {
        bool same = true;
        for (std::size_t k = 0; k < 4; ++k) same = same && a.rgba[i + k] == b.rgba[i + k];
        n += same ? 0U : 1U;
    }
    return n;
}

/// The last frame's draws and dispatches of the layers a frame at rest keeps (made_anew): those it made anew.
[[nodiscard]] std::uint64_t layers_made(const frame::FrameBuilder& b) {
    std::uint64_t n = 0;
    for (const frame::PassCounters& c : b.counters()) {
        for (const frame::KindCount& k : c.kinds()) {
            if (std::ranges::find(made_anew, k.kind) != made_anew.end()) n += k.count.draws + k.count.dispatches;
        }
    }
    return n;
}

/// The wet night's hour dry (palette_vk_test.cpp's night): its lit streets and their glow, the ripple under the wind,
/// and no rain, whose rings move from one frame to the next.
[[nodiscard]] style::ThemeBlock dry_night() {
    style::ThemeBlock b = wet_night();
    b.flags &= ~flag::wet;
    b.weather_code = 0;
    b.rain = 0.0;
    return b;
}

/// The last frame's draws and dispatches, every pass's.
[[nodiscard]] std::uint64_t all_work(const frame::FrameBuilder& b) {
    std::uint64_t n = 0;
    for (const frame::PassCounters& c : b.counters()) n += c.total().draws + c.total().dispatches;
    return n;
}

} // namespace

TEST_CASE("a frame that never ran: the frame of a camera's step fails to begin (the clear alone), or is recorded and "
          "not submitted (made again as after a device's loss), by day and at night; after either the picture at rest "
          "is the one drawn without the failure, to the pixel, and validation stays clean") {
    const std::string tiles_dir = environment("ATLAS_TILES_DIR");
    if (tiles_dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the map is not drawn over the bundled packs here");
        return;
    }
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("unsent");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    CHECK(map.set_packs(bundled(tiles_dir)) == "amsterdam listed\ngrachten listed\n");
    CHECK(session.map(&map).empty());
    auto window = std::make_unique<KeptWindow>();
    const KeptWindow& kept = *window;
    std::string why;
    ATLAS_REQUIRE(session.attach(std::move(window), size, why), why);
    // the step: the home turned by 4 degrees in one frame, at rest before and after (its reflections, its lit streets
    // and its labels move on the screen, so the layers a frame at rest keeps are made anew in it)
    const style::CameraState from = home(1);
    style::CameraState to = from;
    to.bearing += 4.0;
    const std::array<std::pair<const char*, style::ThemeBlock>, 2> moments{std::pair{"by day", sunny()},
                                                                           std::pair{"at night", dry_night()}};
    int lost = 0;
    for (const auto& [moment, theme] : moments) {
        const std::string_view moment_name = moment;
        CAPTURE(moment_name);
        map.set_theme(theme);

        // Without a failure: the step's frame makes the kept layers anew, and the picture at rest after it.
        ATLAS_REQUIRE(settled_picture(session, map, kept, from).has_value(), "the home never settled");
        CHECK(session.draw(to, {}).drawn);
        const std::uint64_t step_made = layers_made(*map.builder());
        CHECK(step_made > 0);
        const std::optional<gpu::Pixels> drawn = settled_picture(session, map, kept, to);
        ATLAS_REQUIRE(drawn.has_value(), "the step's picture never settled");

        // The step's frame fails to begin: the clear alone, no pass recorded (frame/FrameBuilder.cpp's begin_frame).
        // The next frame makes the kept layers anew, as the step's did (their keys count once their frame recorded).
        ATLAS_REQUIRE(settled_picture(session, map, kept, from).has_value(), "the home never settled again");
        map.builder()->layout().fail_next_begin();
        CHECK(session.draw(to, {}).drawn);
        CHECK(all_work(*map.builder()) == 0);
        CHECK(session.draw(to, {}).drawn);
        const std::uint64_t begun_made = layers_made(*map.builder());
        CHECK(begun_made > 0);
        const std::optional<gpu::Pixels> begun = settled_picture(session, map, kept, to);
        ATLAS_REQUIRE(begun.has_value(), "the step's picture never settled after a frame that did not begin");
        const std::size_t begun_apart = pixels_apart(*begun, *drawn);
        CHECK(begun_apart == 0);

        // The step's frame is recorded and its submit fails: what its recording moved on (the kept layers' keys and
        // results, the layouts and uploads it let go of) is not what the GPU holds, and the session makes it all
        // again as after a device's loss (standin/Session.cpp's draw), the map complete again.
        ATLAS_REQUIRE(settled_picture(session, map, kept, from).has_value(), "the home never settled a third time");
        session.fail_next_submit();
        const standin::Drawn unsent = session.draw(to, {});
        CHECK_FALSE(unsent.drawn);
        CHECK(unsent.rebuilt);
        ++lost;
        CHECK(map.made());
        CHECK(session.drawing());
        const std::string health = session.health();
        CHECK_MESSAGE(health.find(std::format("lost {}", lost)) != std::string::npos, health);
        const std::optional<gpu::Pixels> resent = settled_picture(session, map, kept, to);
        ATLAS_REQUIRE(resent.has_value(), "the step's picture never settled after a frame that was not submitted");
        const std::size_t resent_apart = pixels_apart(*resent, *drawn);
        CHECK(resent_apart == 0);
        MESSAGE(
            std::format("{}: the step's frame made {} of the kept layers' draws and dispatches, the frame after the "
                        "one that did not begin {}; {} and {} pixels apart from the picture without a failure",
                        moment, step_made, begun_made, begun_apart, resent_apart));
    }
    const std::vector<std::string> messages = started->instance->messages().take();
    CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
    session.close();
}

TEST_CASE("three losses of the device in a row, each within five minutes of the one before, turn the map off for the "
          "session, its world's heaps and its device let go of; a loss after a longer rest is the first again, and the "
          "health tells a frame recorded and not submitted from a lost device") {
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("losses");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    CHECK(session.map(&map).empty());
    std::string why;
    ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
    map.set_theme(sunny());
    const style::CameraState camera = home(0); // no pack: the frame alone
    // A frame drawn, then one recorded whose submit fails: made again as after a lost device (Session's draw_frame).
    const auto unsent = [&] {
        CHECK(session.draw(camera, {}).drawn);
        session.fail_next_submit();
        const standin::Drawn d = session.draw(camera, {});
        CHECK_FALSE(d.drawn);
        CHECK(d.rebuilt);
    };
    const auto health_has = [&](std::string_view part) {
        const std::string health = session.health();
        CHECK_MESSAGE(health.find(part) != std::string::npos, health);
    };

    // A lost device, then a frame not submitted: two in a row, the map made again after each, the second told apart.
    CHECK(session.draw(camera, {}).drawn);
    session.lose_device();
    CHECK(map.made());
    health_has(" lost 1 undrawn ");
    unsent();
    CHECK(session.drawing());
    CHECK(map.made());
    health_has(" lost 2 (1 unsubmitted) undrawn ");

    // The span passed before the third (a test's span of 0, which any rest passes): it is the first again, and the map
    // stays on.
    session.set_loss_span(0);
    unsent();
    session.set_loss_span(standin::Session::loss_span_ns);
    CHECK(session.drawing());
    CHECK(session.off_reason().empty());
    health_has(" lost 3 (2 unsubmitted) undrawn ");

    // Two more within the span: the third in a row turns the map off, after the same teardown as the first two (the
    // world's heaps, the cache and the device let go of), and nothing is made again.
    unsent();
    CHECK(session.drawing());
    CHECK(map.made());
    unsent();
    CHECK(session.off_reason() ==
          "device lost 3 times, each within 5 minutes of the one before: the map is off for this session");
    CHECK_FALSE(session.drawing());
    CHECK_FALSE(map.made());
    CHECK(started->device == nullptr);
    health_has(" lost 5 (4 unsubmitted) undrawn ");
    CHECK_FALSE(session.draw(camera, {}).drawn);
    health_has("(the map is off: device lost 3 times");
    const std::string facts = session.facts();
    CHECK_MESSAGE(facts.find("vulkan: off for this session (device lost 3 times") != std::string::npos, facts);
    const std::vector<std::string> messages = started->instance->messages().take();
    CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
    session.close();
}

TEST_CASE("a loss of the device found while the one before is torn down or made again is that loss, and counts once") {
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("loss-in-loss");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    CHECK(session.map(&map).empty());
    std::string why;
    ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
    map.set_theme(sunny());
    const style::CameraState camera = home(0); // no pack: the frame alone
    CHECK(session.draw(camera, {}).drawn);
    std::uint32_t lost = 0;
    for (const std::string_view step : {"teardown", "rebuild"}) {
        CAPTURE(step);
        // Another loss arrives at `step` of this one, once.
        bool arrived = false;
        session.during_loss([&](std::string_view at) {
            if (at != step || arrived) return;
            arrived = true;
            session.lose_device();
        });
        session.lose_device();
        session.during_loss({});
        ++lost;
        CHECK(arrived);
        const std::string health = session.health();
        CHECK_MESSAGE(health.find(std::format(" lost {} undrawn ", lost)) != std::string::npos, health);
        CHECK(session.drawing());
        CHECK(map.made());
        CHECK(session.draw(camera, {}).drawn);
    }
    const std::vector<std::string> messages = started->instance->messages().take();
    CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
    session.close();
}

TEST_CASE("the map or its frame not made again on the device made after a loss is a loss of its own, at once: the "
          "third in a row turns the map off, of losses alone, saying what was not made") {
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("not-made");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    CHECK(session.map(&map).empty());
    std::string why;
    ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
    map.set_theme(sunny());
    const style::CameraState camera = home(0); // no pack: the frame alone
    const auto health_has = [&](std::string_view part) {
        const std::string health = session.health();
        CHECK_MESSAGE(health.find(part) != std::string::npos, health);
    };
    CHECK(session.draw(camera, {}).drawn);

    // The frame not made again once after a loss (as a renderer that refused): a second loss, made again at once, and
    // the map draws.
    session.fail_remakes(standin::Session::Remake::frame, 1);
    session.lose_device();
    CHECK(session.off_reason().empty());
    CHECK(session.drawing());
    CHECK(map.made());
    CHECK(session.draw(camera, {}).drawn);
    health_has(" lost 2 (1 not made again) undrawn ");

    // A loss after a longer rest (a test's span of 0, which any rest passes) is the first again; the map not made again
    // after it, twice, is two losses more, in a row whatever the span (they come at once): the third turns the map off,
    // of losses alone, its words saying what was not made, the world's heaps and the device let go of. The frame loop
    // tells the app the off it reads here (FrameSource.off).
    session.set_loss_span(0);
    session.fail_remakes(standin::Session::Remake::map, 2);
    session.lose_device();
    session.set_loss_span(standin::Session::loss_span_ns);
    CHECK(session.off_reason() == "device lost 3 times, each within 5 minutes of the one before (the last: the map not "
                                  "made again: planted): the map is off for this session");
    CHECK(session.off_by_losses());
    CHECK_FALSE(session.drawing());
    CHECK_FALSE(map.made());
    CHECK(started->device == nullptr);
    health_has(" lost 5 (3 not made again) undrawn ");
    CHECK_FALSE(session.draw(camera, {}).drawn);
    health_has("(the map is off: device lost 3 times");
    const std::vector<std::string> messages = started->instance->messages().take();
    CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
    session.close();
}

TEST_CASE("an off of losses alone tries once more at the next attach: the device, the map and its frame made again, "
          "the count one short of the off, so one loss more within five minutes turns it off again; each showing after "
          "has its own try, and a try whose map is not made again is the off at once") {
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("try-again");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    CHECK(session.map(&map).empty());
    std::string why;
    ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
    map.set_theme(sunny());
    const style::CameraState camera = home(0); // no pack: the frame alone
    const std::string off =
        "device lost 3 times, each within 5 minutes of the one before: the map is off for this session";
    CHECK(session.draw(camera, {}).drawn);
    for (int i = 0; i < standin::Session::losses_off; ++i) session.lose_device();
    CHECK(session.off_reason() == off);
    CHECK(session.off_by_losses());
    CHECK_FALSE(map.made());

    // The window goes (the app stopped) and one comes back: the new try, and the map draws again.
    session.detach();
    ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
    CHECK(session.off_reason().empty());
    CHECK_FALSE(session.off_by_losses());
    CHECK(started->device != nullptr);
    CHECK(map.made());
    CHECK(session.draw(camera, {}).drawn);
    const std::string facts = session.facts();
    CHECK_MESSAGE(facts.find("vulkan: off for this session") == std::string::npos, facts);

    // One loss more within five minutes of the try: off again at once, of losses alone.
    session.lose_device();
    CHECK(session.off_reason() == off);
    CHECK(session.off_by_losses());
    CHECK_FALSE(session.drawing());
    CHECK_FALSE(map.made());

    // The next showing tries again; its map not made again is a loss of its own, the third: refused, off again.
    session.detach();
    session.fail_remakes(standin::Session::Remake::map, 1);
    CHECK_FALSE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why));
    CHECK(why == "device lost 3 times, each within 5 minutes of the one before (the last: the map not made again: "
                 "planted): the map is off for this session");
    CHECK(session.off_by_losses());
    CHECK(started->device == nullptr);

    // And the showing after that tries again, and draws.
    ATLAS_REQUIRE(session.attach(std::make_unique<test::OffscreenWindow>(), size, why), why);
    CHECK(session.draw(camera, {}).drawn);
    const std::string health = session.health();
    CHECK_MESSAGE(health.find(" lost 5 (1 not made again) undrawn ") != std::string::npos, health);
    const std::vector<std::string> messages = started->instance->messages().take();
    CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
    session.close();
}

namespace {

/// The other size of the windows below: wider than it is tall (a phone turned).
constexpr vk::Extent2D wider{.width = 300, .height = 240};

/// `c` on a window of `e` pixels, the home's two frosted pills over it (VK bench's chrome: the frosted backdrops' copy
/// is of the output's size too).
[[nodiscard]] style::CameraState on_window(style::CameraState c, vk::Extent2D e) {
    c.width_px = e.width;
    c.height_px = e.height;
    c.width_dp = e.width;
    c.height_dp = e.height;
    c.principal_x = e.width / 2.0;
    c.principal_y = 0.48 * e.height;
    const auto w = static_cast<float>(e.width);
    const auto h = static_cast<float>(e.height);
    c.keep_out_count = 2;
    c.keep_out[0] = style::KeepOut{.left = 16.0F,
                                   .top = 40.0F,
                                   .right = w - 16.0F,
                                   .bottom = 92.0F,
                                   .radius = 26.0F,
                                   .blur16 = 20 * 16,
                                   .saturation = 180,
                                   .flags = 1};
    c.keep_out[1] = style::KeepOut{.left = 16.0F,
                                   .top = h - 100.0F,
                                   .right = w - 16.0F,
                                   .bottom = h - 48.0F,
                                   .radius = 26.0F,
                                   .blur16 = 20 * 16,
                                   .saturation = 180,
                                   .flags = 1};
    return c;
}

/// The moments the frame's targets are made again at: by day (`sunny`: the soft shadows) and at night (`dry_night`:
/// the lit streets' glow and the ripple).
[[nodiscard]] std::array<std::pair<const char*, style::ThemeBlock>, 2> target_moments() {
    return {std::pair{"by day", sunny()}, std::pair{"at night", dry_night()}};
}

/// The settled pictures of a session made in `dir` at `extent`, at `camera`: a moment's each.
[[nodiscard]] std::vector<gpu::Pixels> pictures_made_at(const fs::path& dir, const std::string& tiles_dir,
                                                        vk::Extent2D extent, const style::CameraState& camera) {
    std::vector<gpu::Pixels> pictures;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE_OR_RETURN(pictures, started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    CHECK(map.set_packs(bundled(tiles_dir)) == "amsterdam listed\ngrachten listed\n");
    CHECK(session.map(&map).empty());
    auto window = std::make_unique<KeptWindow>();
    const KeptWindow& kept = *window;
    std::string why;
    ATLAS_REQUIRE_OR_RETURN(pictures, session.attach(std::move(window), extent, why), why);
    for (const auto& [moment, theme] : target_moments()) {
        map.set_theme(theme);
        std::optional<gpu::Pixels> picture = settled_picture(session, map, kept, camera);
        ATLAS_REQUIRE_OR_RETURN(pictures, picture.has_value(),
                                moment << ": the picture of the session made at that size never settled");
        pictures.push_back(std::move(*picture));
    }
    session.close();
    return pictures;
}

/// What the guard watched so far: the shader modules and pipelines made (in a stage or not), those the marker named,
/// and the frame's targets and the frames it let go of.
struct Counts {
    std::size_t modules = 0;
    std::size_t pipelines = 0;
    std::size_t named_modules = 0;
    std::size_t named_pipelines = 0;
    std::size_t targets = 0;
    std::size_t frames = 0;
};

[[nodiscard]] Counts counts_of(const gpu::Guard& guard) {
    const gpu::Guard::Made made = guard.made();
    return Counts{.modules = made.modules,
                  .pipelines = made.pipelines,
                  .named_modules = guard.noted("module "),
                  .named_pipelines = guard.noted("pipeline "),
                  .targets = guard.noted("release targets "),
                  .frames = guard.noted("release frame ")};
}

/// None made and none named by `then` since `before`, the frame kept and its targets let go of `targets` times.
void none_made(const Counts& before, const Counts& then, std::size_t targets) {
    CHECK(then.modules == before.modules);
    CHECK(then.pipelines == before.pipelines);
    CHECK(then.named_modules == before.named_modules);
    CHECK(then.named_pipelines == before.named_pipelines);
    CHECK(then.targets == before.targets + targets);
    CHECK(then.frames == before.frames);
}

/// The graphics memory the session's stats line gives (its `graphics <MB> MB`: the allocator's books), -1 for none.
[[nodiscard]] double graphics_mb(const std::string& stats) {
    const std::size_t at = stats.rfind("graphics ");
    if (at == std::string::npos) return -1;
    return std::stod(stats.substr(at + 9));
}

} // namespace

TEST_CASE("a resize to another size with the same formats lets go of the frame's targets alone and makes them again: "
          "no shader module and no pipeline made, none named in the marker; by day and at night its pictures are "
          "those of a session made at that size, to the pixel") {
    const std::string tiles_dir = environment("ATLAS_TILES_DIR");
    if (tiles_dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the map is not drawn over the bundled packs here");
        return;
    }
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("resized");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    const style::CameraState here = on_window(home(1), size);
    const style::CameraState there = on_window(home(1), wider);
    const auto moments = target_moments();
    // A session made at the second size: its pictures, a moment's each.
    const std::vector<gpu::Pixels> made_there = pictures_made_at(dir, tiles_dir, wider, there);

    // A session made at the first size, resized to the second at each moment, and back.
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    const gpu::Guard& guard = *started->guard;
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    CHECK(map.set_packs(bundled(tiles_dir)) == "amsterdam listed\ngrachten listed\n");
    CHECK(session.map(&map).empty());
    auto window = std::make_unique<KeptWindow>();
    const KeptWindow& kept = *window;
    std::string why;
    ATLAS_REQUIRE(session.attach(std::move(window), size, why), why);
    for (std::size_t m = 0; m < moments.size(); ++m) {
        const std::string_view moment = moments[m].first;
        CAPTURE(moment);
        map.set_theme(moments[m].second);
        ATLAS_REQUIRE(settled_picture(session, map, kept, here).has_value(), "the home never settled");
        const Counts before = counts_of(guard);
        CHECK(before.named_modules > 0); // the frame's own, made at the first size in the pipelines stage
        CHECK(before.named_pipelines > 0);
        session.resize(wider);
        CHECK(session.drawing());
        none_made(before, counts_of(guard), 1);
        const std::optional<gpu::Pixels> drawn = settled_picture(session, map, kept, there);
        ATLAS_REQUIRE(drawn.has_value(), "the picture after the resize never settled");
        const std::size_t apart = pixels_apart(*drawn, made_there[m]);
        CHECK(apart == 0);
        none_made(before, counts_of(guard), 1); // and none in the frames drawn at the new size
        session.resize(size);                   // back, for the next moment
        none_made(before, counts_of(guard), 2);
        MESSAGE(std::format("{}: resized from {}x{} to {}x{} and back: {} modules and {} pipelines made before it, "
                            "none by it; {} pixels apart from the session made at that size",
                            moment, size.width, size.height, wider.width, wider.height, before.modules,
                            before.pipelines, apart));
    }
    const std::vector<std::string> messages = started->instance->messages().take();
    CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
    session.close();
}

TEST_CASE("a window gone and given again with the same formats takes a resize's path: the frame's targets go with the "
          "window and no marker stays; the next window's first draw makes them again, no shader module and no "
          "pipeline made or named; by day and at night its pictures are those of a session made at that size, to "
          "the pixel") {
    const std::string tiles_dir = environment("ATLAS_TILES_DIR");
    if (tiles_dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the map is not drawn over the bundled packs here");
        return;
    }
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("given-again");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    const style::CameraState here = on_window(home(1), size);
    const style::CameraState there = on_window(home(1), wider);
    const auto moments = target_moments();
    // A session made at the second size: its pictures, a moment's each.
    const std::vector<gpu::Pixels> made_there = pictures_made_at(dir, tiles_dir, wider, there);

    // A session drawing at the first size, its window gone at each moment and another given at the second size (a
    // phone's surface gone at a stop, and the phone turned meanwhile), then gone and given again at the first.
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    const gpu::Guard& guard = *started->guard;
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    CHECK(map.set_packs(bundled(tiles_dir)) == "amsterdam listed\ngrachten listed\n");
    CHECK(session.map(&map).empty());
    std::string why;
    // A window of `extent` given to the session (its images read back), or none where the attach was refused.
    const auto give = [&session, &why](vk::Extent2D extent) -> const KeptWindow* {
        auto window = std::make_unique<KeptWindow>();
        const KeptWindow* shown = window.get();
        if (!session.attach(std::move(window), extent, why)) return nullptr;
        return shown;
    };
    const KeptWindow* shown = give(size);
    ATLAS_REQUIRE(shown != nullptr, why);
    for (std::size_t m = 0; m < moments.size(); ++m) {
        const std::string_view moment = moments[m].first;
        CAPTURE(moment);
        map.set_theme(moments[m].second);
        ATLAS_REQUIRE(settled_picture(session, map, *shown, here).has_value(), "the home never settled");
        const Counts before = counts_of(guard);
        CHECK(before.named_modules > 0); // the frame's own, made at the first size in the pipelines stage
        CHECK(before.named_pipelines > 0);
        const double drawing_mb = graphics_mb(session.stats());
        session.detach();
        CHECK_FALSE(session.drawing());
        none_made(before, counts_of(guard), 1); // the frame's targets gone with the window, the rest kept
        CHECK_FALSE(fs::exists(dir / "guard")); // nothing drawn: no marker on disk
        const double gone_mb = graphics_mb(session.stats());
        CHECK(gone_mb < drawing_mb); // the window's images and the frame's targets
        shown = give(wider);
        ATLAS_REQUIRE(shown != nullptr, why);
        CHECK(session.drawing());
        none_made(before, counts_of(guard), 1); // its targets are made at its first draw
        const std::optional<gpu::Pixels> drawn = settled_picture(session, map, *shown, there);
        ATLAS_REQUIRE(drawn.has_value(), "the picture in the window given again never settled");
        const std::size_t apart = pixels_apart(*drawn, made_there[m]);
        CHECK(apart == 0);
        none_made(before, counts_of(guard), 1); // none in the frames drawn into it either
        // Gone, and given again at the first size for the next moment.
        session.detach();
        shown = give(size);
        ATLAS_REQUIRE(shown != nullptr, why);
        none_made(before, counts_of(guard), 2);
        MESSAGE(std::format("{}: the window gone at {}x{} and another given at {}x{}: {} modules and {} pipelines "
                            "made before, none since; {} pixels apart from the session made at that size; graphics "
                            "{:.1f} MB drawing, {:.1f} MB with the window gone",
                            moment, size.width, size.height, wider.width, wider.height, before.modules,
                            before.pipelines, apart, drawing_mb, gone_mb));
    }
    // What the kept frame holds: the graphics memory with the window gone, the frame kept and without it (let go of as
    // the map is drawn for another host, Session::map, its data staying).
    const Counts last = counts_of(guard);
    session.detach();
    const double with_mb = graphics_mb(session.stats());
    CHECK(session.map(&map, true).empty());
    CHECK(counts_of(guard).frames == last.frames + 1);
    const double without_mb = graphics_mb(session.stats());
    CHECK(without_mb <= with_mb);
    MESSAGE(std::format("the window gone: graphics {:.1f} MB with the frame kept, {:.1f} MB without it", with_mb,
                        without_mb));
    const std::vector<std::string> messages = started->instance->messages().take();
    CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
    session.close();
}

#endif
