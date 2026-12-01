// The relief's light on the app's map (ENGINE.md part 6, terrain, step 2; passes/Relief.hpp, scene/Relief.hpp), drawn
// on the host's Vulkan through the session, as the phone draws: a terrain pack listed with the map's packs lights the
// ground where its rasters are, each pixel the frame without it times the twin's light at its ground point (the
// shader's own text on the CPU, fx/Relief.hpp, over the baked texels between the samples); a tile of a finer raster
// and its neighbours of a coarser one's parts; with the terrain switched off the frame is byte for byte the frame
// before the pack was listed; the sky-view's switch; what the relief says of itself (its blocks, its sources, nothing
// wanted of the app for a pack on the phone).
//
// With ATLAS_RELIEF_PACKS (a folder of terrain packs, *.atlas) and ATLAS_RELIEF_OUT (a folder), a last case draws the
// boards' views of the dunes and San Gimignano over them, with the terrain off, on, and on without the sky-view, and
// writes each frame as a PPM: the pictures the look is judged by.
#include "base/pymath/PyMath.hpp"
#include "frame/FrameBuilder.hpp"
#include "frame/MapFrame.hpp"
#include "fx/Relief.hpp"
#include "gpu/Guard.hpp"
#include "gpu/Offscreen.hpp"
#include "passes/Relief.hpp"
#include "scene/Relief.hpp"
#include "scene/World.hpp"
#include "standin/Session.hpp"
#include "tests/base/require.hpp"
#include "tests/gpu/gpu_fixture.hpp"
#include "tests/gpu/session_fixture.hpp"
#include "tests/tiles/terrain_support.hpp"
#include "view/Camera.hpp"
#include "view/Ladder.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <numbers>
#include <optional>
#include <set>
#include <string>
#include <string_view>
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

/// A fresh folder, removed when the test case ends.
class Folder {
public:
    explicit Folder(std::string_view name)
        : path_(fs::temp_directory_path() / std::format("atlas-relief-{}-{}", name, ::getpid())) {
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
            .build = "relief-test",
            .validation = true,
            .require_validation = test::vulkan_required(),
            .present = true,
            .spirv = 42};
}

[[nodiscard]] bool can_start(const fs::path& dir) {
    const auto probe = gpu::start_guarded(start_in(dir));
    if (probe) return true;
    if (auto instance = test::open_instance({}); instance) test::cannot_present(*instance, probe.error().reason);
    return false;
}

/// A clear day's moment (the Dunes board's: 1 October 2026, 16:00) or an overcast one, without the screen's weather.
[[nodiscard]] style::ThemeBlock moment(bool overcast) {
    style::ThemeBlock b{};
    b.version = style::theme_block_version;
    b.flags = flag::water_gradient | (overcast ? flag::overcast : 0U);
    b.year = 2026;
    b.month = 10;
    b.day = 1;
    b.hour = 16;
    b.minute = 0;
    b.moment = overcast ? style::MomentName::grey : style::MomentName::sunny;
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
    b.sun_k = overcast ? 0.14 : 1.0;
    b.amb_k = overcast ? 0.84 : 0.6;
    b.sky_k = overcast ? 1.7 : 1.0;
    b.shadow_opacity = 0.32;
    // the board's sun: 26 degrees up from azimuth 222
    const double az = pymath::radians(222.0);
    const double el = pymath::radians(26.0);
    b.sun_vector = {pymath::sin(az) * pymath::cos(el), pymath::sin(el), -pymath::cos(az) * pymath::cos(el)};
    b.sun_azimuth = 222.0;
    b.sun_elevation = 26.0;
    b.visibility = 24000.0;
    return b;
}

constexpr vk::Extent2D size{.width = 240, .height = 320};

/// A camera looking at (`lat`, `lon`) from `distance` metres, `bearing` degrees from north and `pitch` degrees from
/// straight down, on a window of `extent` px at density 1, naming no pack.
[[nodiscard]] style::CameraState camera_at(double lat, double lon, double bearing, double pitch, double distance,
                                           vk::Extent2D extent = size) {
    style::CameraState c{};
    c.version = style::camera_state_version;
    c.latitude = lat;
    c.longitude = lon;
    c.bearing = bearing;
    c.pitch = pitch;
    c.distance = distance;
    c.principal_x = extent.width / 2.0;
    c.principal_y = extent.height / 2.0;
    c.density = 1.0;
    c.width_px = extent.width;
    c.height_px = extent.height;
    c.width_dp = extent.width;
    c.height_dp = extent.height;
    c.flags = style::camera_flag::rest;
    // the clouds' shadows are the screen's own: the frames compared differ by the relief alone
    c.parts = style::camera_part::cloud_shadows;
    return c;
}

/// A window whose frames the test reads back: offscreen images it keeps hold of.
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

/// The map's relief pass.
[[nodiscard]] passes::Relief* relief_pass(frame::MapFrame& map) {
    frame::FrameBuilder* b = map.builder();
    if (b == nullptr) return nullptr;
    for (const std::unique_ptr<frame::Pass>& p : b->passes()) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): "relief" is passes::Relief
        if (p->name() == "relief") return static_cast<passes::Relief*>(p.get());
    }
    return nullptr;
}

/// Draws `camera` until the relief wants nothing more and nothing fades (every raster in view baked, sent up and
/// faded in), at most `seconds`; the frame then drawn, read back, or nothing.
[[nodiscard]] std::optional<gpu::Pixels> draw_lit(standin::Session& session, frame::MapFrame& map, KeptWindow& window,
                                                  const style::CameraState& camera, double seconds = 240.0) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    int still = 0;
    while (std::chrono::steady_clock::now() < until) {
        const standin::Drawn d = session.draw(camera, {});
        if (d.stale) session.remake();
        scene::ReliefTiles* tiles = map.world() != nullptr ? map.world()->relief_tiles() : nullptr;
        if (tiles != nullptr) tiles->wait_idle();
        const bool wanting = tiles != nullptr && tiles->frame().wanted != 0;
        still = d.drawn && !wanting && !map.animating() ? still + 1 : 0;
        if (still < 2 || window.kept == nullptr) continue;
        auto pixels = window.kept->read(window.kept->latest());
        if (!pixels) return std::nullopt;
        return std::move(*pixels);
    }
    return std::nullopt;
}

/// Writes `pixels` as a binary PPM.
void write_ppm(const fs::path& path, const gpu::Pixels& pixels) {
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << pixels.width << ' ' << pixels.height << "\n255\n";
    for (std::size_t i = 0; i + 3 < pixels.rgba.size(); i += 4) {
        for (std::size_t k = 0; k < 3; ++k) out.put(static_cast<char>(pixels.rgba[i + k]));
    }
}

/// The pyramid's column and row (fractions) of a place at level `z`.
[[nodiscard]] std::array<double, 2> pyramid_of(double lat, double lon, std::uint8_t z) {
    const double n = std::ldexp(1.0, z);
    // Web Mercator's row: asinh(tan φ) = log(tan(π/4 + φ/2))
    const double y = pymath::log(pymath::tan((std::numbers::pi / 4.0) + (pymath::radians(lat) / 2.0)));
    return {((lon + 180.0) / 360.0) * n, ((1.0 - (y / std::numbers::pi)) / 2.0) * n};
}

/// The latitude of the pyramid's row `y` (a fraction) at level `z`, degrees.
[[nodiscard]] double latitude_of(double y, std::uint8_t z) {
    const double t = std::numbers::pi * (1.0 - ((2.0 * y) / std::ldexp(1.0, z)));
    return pymath::atan(pymath::sinh(t)) * (180.0 / std::numbers::pi);
}

/// The test's hills: a surface over the lattice of level 13's samples (256 a tile), in steps of 0.25 m; a point of
/// level 12's lattice is every second one's.
[[nodiscard]] std::int64_t hills(std::int64_t row13, std::int64_t column13) {
    const auto r = static_cast<double>(row13);
    const auto c = static_cast<double>(column13);
    const double h =
        60.0 + (40.0 * pymath::sin(r * 0.049) * pymath::cos(c * 0.061)) + (12.0 * pymath::sin((r + c) * 0.17));
    return std::llround(h / 0.25);
}

/// The ground (y 0) under device point (x, y) of camera `c` at density 1; none at the horizon or above.
[[nodiscard]] std::optional<view::Vec3> ground_under(const view::Camera& c, double x, double y) {
    const double u = (x - c.cx()) / c.focal();
    const double v = (y - c.cy()) / c.focal();
    const view::Vec3& f = c.forward();
    const view::Vec3& r = c.right();
    const view::Vec3& up = c.up();
    const view::Vec3 d{f.x + (r.x * u) - (up.x * v), f.y + (r.y * u) - (up.y * v), f.z + (r.z * u) - (up.z * v)};
    if (!(d.y < 0)) return std::nullopt;
    const double t = -c.eye().y / d.y;
    return view::Vec3{c.eye().x + (t * d.x), 0.0, c.eye().z + (t * d.z)};
}

/// The lanes of raster part `part` at the share (`u`, `v`) of its tile, between its samples as a sampler reads them.
[[nodiscard]] shaders::float3 lanes_at(const scene::ReliefPart& part, double u, double v) {
    const fx::ReliefBake& bake = part.tile->bake;
    const double span = bake.side - 1.0;
    const auto extent = static_cast<double>(part.extent);
    const double x = std::clamp((static_cast<double>(part.x) + (u * extent)) * span, 0.0, span);
    const double y = std::clamp((static_cast<double>(part.y) + (v * extent)) * span, 0.0, span);
    const double column = std::min(std::floor(x), span - 1.0);
    const double row = std::min(std::floor(y), span - 1.0);
    const auto x0 = static_cast<std::uint32_t>(column);
    const auto y0 = static_cast<std::uint32_t>(row);
    const auto tx = static_cast<float>(x - column);
    const auto ty = static_cast<float>(y - row);
    const auto texel = [&bake](std::uint32_t r, std::uint32_t c) {
        return fx::relief_lanes(bake.texels[(std::size_t{r} * bake.side) + c]);
    };
    const shaders::float3 north = (texel(y0, x0) * (1.0F - tx)) + (texel(y0, x0 + 1) * tx);
    const shaders::float3 south = (texel(y0 + 1, x0) * (1.0F - tx)) + (texel(y0 + 1, x0 + 1) * tx);
    return (north * (1.0F - ty)) + (south * ty);
}

/// The terrain pack the cases list, written in a folder: about the dunes' place, one level 12 raster (tile `x12`,
/// `y12`), and a level 13 raster of its north-west quarter alone, both of one surface (a level 12 sample is every
/// second level 13 sample).
struct DunesPack {
    fs::path path;
    std::uint32_t x12 = 0;
    std::uint32_t y12 = 0;

    /// The map's packs: this one.
    [[nodiscard]] std::vector<frame::MapPack> listed() const {
        frame::MapPack p;
        p.number = 7;
        p.ref.id = "terrain/test/9/0/0";
        p.ref.kind = tiles::PackKind::terrain_country;
        p.ref.path = path.string();
        return std::vector<frame::MapPack>{p};
    }

    /// Looking north-east over the middle of the level 12 tile, where its four quarters meet, from 2.5 km (or
    /// `distance` metres).
    [[nodiscard]] style::CameraState camera(double distance = 2'500.0) const {
        const double mid_lon = (((x12 + 0.5) / 4096.0) * 360.0) - 180.0;
        const double mid_lat = latitude_of(y12 + 0.5, 12);
        return camera_at(mid_lat, mid_lon, 40.0, 48.0, distance);
    }
};

[[nodiscard]] DunesPack dunes_pack(const fs::path& dir) {
    const std::array<double, 2> at12 = pyramid_of(52.40, 4.58, 12);
    DunesPack dunes{.path = dir / "dunes-terrain.atlas",
                    .x12 = static_cast<std::uint32_t>(at12[0]),
                    .y12 = static_cast<std::uint32_t>(at12[1])};
    namespace terrain = test::terrain;
    terrain::Raster coarse =
        terrain::raster_of(257, 8, [](std::int64_t r, std::int64_t c) { return hills(2 * r, 2 * c); });
    terrain::Raster fine = terrain::raster_of(257, 8, [](std::int64_t r, std::int64_t c) { return hills(r, c); });
    coarse.step = 0.25;
    fine.step = 0.25;
    std::vector<test::TileBytes> tiles;
    tiles.push_back(terrain::terrain_tile(12, dunes.x12, dunes.y12, coarse));
    tiles.push_back(terrain::terrain_tile(13, dunes.x12 * 2, dunes.y12 * 2, fine));
    constexpr std::array<std::uint8_t, 2> levels{13, 12};
    const std::vector<std::byte> pack = terrain::terrain_pack(std::move(tiles), levels);
    std::ofstream out(dunes.path, std::ios::binary);
    for (const std::byte b : pack) out.put(static_cast<char>(b));
    return dunes;
}

/// The dunes' level 12 tile with a level 13 raster for each of its four quarters, of the same surface: a view over the
/// tile's middle draws four rasters, and none of a coarser level under them (the level 12 raster is not baked).
[[nodiscard]] DunesPack quarters_pack(const fs::path& dir) {
    const std::array<double, 2> at12 = pyramid_of(52.40, 4.58, 12);
    DunesPack dunes{.path = dir / "quarters-terrain.atlas",
                    .x12 = static_cast<std::uint32_t>(at12[0]),
                    .y12 = static_cast<std::uint32_t>(at12[1])};
    namespace terrain = test::terrain;
    terrain::Raster coarse =
        terrain::raster_of(257, 8, [](std::int64_t r, std::int64_t c) { return hills(2 * r, 2 * c); });
    coarse.step = 0.25;
    std::vector<test::TileBytes> tiles;
    tiles.push_back(terrain::terrain_tile(12, dunes.x12, dunes.y12, coarse));
    for (std::uint32_t q = 0; q < 4; ++q) {
        const std::int64_t east = (q & 1U) != 0 ? 256 : 0;
        const std::int64_t south = (q >> 1U) != 0 ? 256 : 0;
        terrain::Raster fine = terrain::raster_of(
            257, 8, [east, south](std::int64_t r, std::int64_t c) { return hills(r + south, c + east); });
        fine.step = 0.25;
        tiles.push_back(terrain::terrain_tile(13, (dunes.x12 * 2) + (q & 1U), (dunes.y12 * 2) + (q >> 1U), fine));
    }
    constexpr std::array<std::uint8_t, 2> levels{13, 12};
    const std::vector<std::byte> pack = terrain::terrain_pack(std::move(tiles), levels);
    std::ofstream out(dunes.path, std::ios::binary);
    for (const std::byte b : pack) out.put(static_cast<char>(b));
    return dunes;
}

} // namespace

TEST_CASE("the app's map lights the ground by its terrain pack's heights: each pixel the flat frame's times the twin's "
          "light; the terrain off, the frame before the pack byte for byte") {
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("light");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;

    // A terrain pack about the dunes' place: one level 12 raster, and a level 13 raster of its north-west quarter
    // alone, both of one surface (a level 12 sample is every second level 13 sample).
    const DunesPack dunes = dunes_pack(dir);
    const std::uint32_t x12 = dunes.x12;
    const std::uint32_t y12 = dunes.y12;
    const auto listed = [&dunes] { return dunes.listed(); };

    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    // the relief alone over the scene: no haze, vignette or grain after it
    map.set_screen(false, false, false);
    CHECK(session.map(&map).empty());
    auto window = std::make_unique<KeptWindow>();
    KeptWindow* kept = window.get();
    std::string why;
    ATLAS_REQUIRE(session.attach(std::move(window), size, why), why);
    map.set_theme(moment(false));

    // looking north-east over the middle of the level 12 tile, where its four quarters meet, from 2.5 km
    const style::CameraState camera = dunes.camera();

    // before the pack: the flat frame
    const std::optional<gpu::Pixels> before = draw_lit(session, map, *kept, camera);
    ATLAS_REQUIRE(before.has_value(), "no frame was read back");
    if (!before) return;
    CHECK(map.terrain_sources().empty());
    CHECK(map.terrain_wants().empty());
    // the block the view lies in is asked for whether or not a pack is open for it
    const std::vector<tiles::TileKey> blocks = map.terrain_blocks();
    REQUIRE(!blocks.empty());
    CHECK(blocks.front() == tiles::TileKey(9, x12 >> 3U, y12 >> 3U));

    // the pack listed with the terrain off: the same frame, byte for byte
    map.set_terrain(false);
    CHECK(map.set_packs(listed()) == "terrain/test/9/0/0 opened\n");
    const std::optional<gpu::Pixels> off = draw_lit(session, map, *kept, camera);
    ATLAS_REQUIRE(off.has_value(), "no frame was read back");
    if (!off) return;
    CHECK(*off == *before);
    CHECK(map.terrain_blocks().empty());
    const passes::Relief* pass = relief_pass(map);
    REQUIRE(pass != nullptr);
    CHECK(pass->uploads() == 0);

    // the terrain on
    map.set_terrain(true);
    const std::optional<gpu::Pixels> lit = draw_lit(session, map, *kept, camera);
    ATLAS_REQUIRE(lit.has_value(), "no frame was read back");
    if (!lit) return;
    CHECK(*lit != *before);
    CHECK(map.terrain_sources() == "ahn4,glo30");
    CHECK(map.terrain_wants().empty()); // a pack on the phone: nothing to fetch
    CHECK(pass->uploads() == 2);
    const scene::ReliefTiles* relief = map.world()->relief_tiles();
    REQUIRE(relief != nullptr);
    // the level 13 raster over its own tile, the level 12 raster's parts over the other three quarters
    const scene::ReliefFrame& lit_frame = relief->frame();
    std::size_t own13 = 0;
    std::size_t parts12 = 0;
    for (const scene::ReliefDraw& d : lit_frame.draws) {
        REQUIRE(d.part.tile != nullptr);
        CHECK(d.own);
        if (d.key.z == 13 && d.part.tile->key.z == 13) ++own13;
        if (d.key.z == 13 && d.part.tile->key.z == 12) {
            ++parts12;
            CHECK(std::abs(d.part.extent - 0.5F) < 1e-6F);
        }
    }
    CHECK(own13 == 1);
    CHECK(parts12 == 3);
    CHECK(lit_frame.wanted == 0);

    // each pixel of the ground: the flat frame's times the twin's light there
    const frame::FrameState& state = map.builder()->state();
    REQUIRE(state.view.has_value());
    if (!state.view) return;
    const view::Camera cam = state.view->camera();
    const auto compare = [&](const gpu::Pixels& flat, const gpu::Pixels& drawn, bool sky_view) {
        shaders::ReliefLight light{};
        const auto& push = pass->push(state.slot);
        std::memcpy(&light, &push.light, sizeof(light));
        CHECK((light.range.z > 0.5F) == sky_view);
        const auto far_from = static_cast<double>(push.far[0]);
        const auto far_over = static_cast<double>(push.far[1]);
        std::size_t compared = 0;
        std::size_t close = 0;
        std::size_t shaped = 0; // where the light moves the colour by 5 % or more
        // beyond the plate (no world drawn here: the ground is the plate's square) the sky, which the light leaves be
        REQUIRE(state.ground_reach != nullptr);
        const frame::GroundReach reach = *state.ground_reach;
        CHECK(!reach.everywhere);
        CHECK(reach.half_side > 0.0);
        std::size_t beyond = 0;
        std::size_t beyond_kept = 0;
        for (std::uint32_t y = 0; y < size.height; y += 3) {
            for (std::uint32_t x = 0; x < size.width; x += 3) {
                const auto g = ground_under(cam, x + 0.5, y + 0.5);
                if (!g) continue;
                const double off = std::max(std::abs(g->x), std::abs(g->z));
                if (off > reach.half_side * 1.01) {
                    const std::size_t at = ((std::size_t{y} * drawn.width) + x) * 4;
                    ++beyond;
                    if (std::equal(flat.rgba.begin() + static_cast<std::ptrdiff_t>(at),
                                   flat.rgba.begin() + static_cast<std::ptrdiff_t>(at + 4),
                                   drawn.rgba.begin() + static_cast<std::ptrdiff_t>(at))) {
                        ++beyond_kept;
                    }
                    continue;
                }
                if (off > reach.half_side * 0.99) continue; // the plate's edge: the rasteriser's own

                // a pixel well inside a tile: at an edge the rasteriser's choice of tile is its own
                const scene::ReliefDraw* over = nullptr;
                double u = 0;
                double v = 0;
                for (const scene::ReliefDraw& d : lit_frame.draws) {
                    const double du = (g->x - d.corner.x) / d.east;
                    const double dv = (g->z - d.corner.z) / d.south;
                    if (du > 0.002 && du < 0.998 && dv > 0.002 && dv < 0.998) {
                        over = &d;
                        u = du;
                        v = dv;
                    }
                }
                if (over == nullptr) continue;
                const double near = std::clamp(1.0 - ((cam.depth(*g) - far_from) * far_over), 0.0, 1.0);
                const shaders::float3 c =
                    shaders::relief_at(light, lanes_at(over->part, u, v), static_cast<float>(near));
                const std::size_t at = ((std::size_t{y} * drawn.width) + x) * 4;
                const std::array<float, 3> factor{c.x, c.y, c.z};
                bool ok = true;
                for (std::size_t k = 0; k < 3; ++k) {
                    const double expected = std::min(255.0, flat.rgba[at + k] * static_cast<double>(factor.at(k)));
                    if (std::abs(expected - drawn.rgba[at + k]) > 3.0) ok = false;
                }
                ++compared;
                if (ok) ++close;
                if (std::abs(c.y - 1.0F) >= 0.05F) ++shaped;
            }
        }
        MESSAGE(std::format("{} ground pixels compared, {} within 3 levels of the twin, {} where the light moves the "
                            "colour by 5 % or more; {} beyond the plate, {} of them the flat frame's",
                            compared, close, shaped, beyond, beyond_kept));
        CHECK(beyond_kept == beyond);
        CHECK(compared > 3000);
        CHECK(shaped > compared / 4);
        CHECK(close >= (compared * 97) / 100);
    };
    compare(*before, *lit, true);

    // without the sky-view: another frame, the twin's without it
    map.set_sky_view(false);
    const std::optional<gpu::Pixels> plain = draw_lit(session, map, *kept, camera);
    ATLAS_REQUIRE(plain.has_value(), "no frame was read back");
    if (!plain) return;
    CHECK(*plain != *lit);
    compare(*before, *plain, false);
    map.set_sky_view(true);

    // off again: the flat frame again
    map.set_terrain(false);
    const std::optional<gpu::Pixels> again = draw_lit(session, map, *kept, camera);
    ATLAS_REQUIRE(again.has_value(), "no frame was read back");
    if (!again) return;
    CHECK(*again == *before);
    CHECK(pass->fulls() == 0);

    if (const std::string out = environment("ATLAS_RELIEF_OUT"); !out.empty()) {
        fs::create_directories(out);
        write_ppm(fs::path(out) / "hills-flat.ppm", *before);
        write_ppm(fs::path(out) / "hills-relief.ppm", *lit);
        write_ppm(fs::path(out) / "hills-relief-no-sky-view.ppm", *plain);
    }
    session.close();
}

TEST_CASE("the relief lets the map rest where a raster can have no layer whatever the frame (the array refused, a "
          "raster the array cannot take); a raster waiting its turn asks for the next frame") {
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("rest");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    const DunesPack dunes = dunes_pack(dir);

    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    map.set_screen(false, false, false);
    CHECK(session.map(&map).empty());
    auto window = std::make_unique<KeptWindow>();
    KeptWindow* kept = window.get();
    std::string why;
    ATLAS_REQUIRE(session.attach(std::move(window), size, why), why);
    map.set_theme(moment(false));
    map.set_terrain(true);
    const style::CameraState camera = dunes.camera();
    // the flat frame first: the map at rest, its relief pass made, no raster sent up
    ATLAS_REQUIRE(draw_lit(session, map, *kept, camera).has_value(), "no frame was read back");
    passes::Relief* pass = relief_pass(map);
    ATLAS_REQUIRE(pass != nullptr, "no relief pass");

    // the pack's two rasters baked and drawn: the map comes to rest (draw_lit: two frames that ask for no other) with
    // neither sent up
    const auto rests_unlit = [&] {
        CHECK(map.set_packs(dunes.listed()) == "terrain/test/9/0/0 opened\n");
        CHECK(draw_lit(session, map, *kept, camera, 30.0).has_value());
        const scene::ReliefTiles* tiles = map.world() != nullptr ? map.world()->relief_tiles() : nullptr;
        ATLAS_REQUIRE(tiles != nullptr, "no relief tiles");
        CHECK_FALSE(tiles->frame().draws.empty());
        CHECK(tiles->frame().wanted == 0);
        CHECK(pass->uploads() == 0);
        CHECK_FALSE(pass->fading());
    };
    SUBCASE("the array refused") {
        pass->refuse_array(true);
        rests_unlit();
    }
    SUBCASE("rasters the array cannot take") {
        // the pack's rasters are 257 texels a side
        pass->take_sides_to(129);
        rests_unlit();
    }
    SUBCASE("rasters waiting their turn") {
        // every raster held to its turn: each frame asks for the next while they wait
        pass->upload_at_most(0);
        CHECK(map.set_packs(dunes.listed()) == "terrain/test/9/0/0 opened\n");
        scene::ReliefTiles* tiles = map.world() != nullptr ? map.world()->relief_tiles() : nullptr;
        ATLAS_REQUIRE(tiles != nullptr, "no relief tiles");
        for (int i = 0; i < 20; ++i) {
            const standin::Drawn d = session.draw(camera, {});
            if (d.stale) session.remake();
            tiles->wait_idle();
        }
        CHECK_FALSE(tiles->frame().draws.empty());
        CHECK(tiles->frame().wanted == 0);
        CHECK(pass->uploads() == 0);
        CHECK(pass->fading());
        CHECK(map.animating());
        // their turn: both go up, and the map comes to rest
        pass->upload_at_most(passes::Relief::max_uploads);
        CHECK(draw_lit(session, map, *kept, camera, 30.0).has_value());
        CHECK(pass->uploads() == 2);
        CHECK_FALSE(pass->fading());
    }
    CHECK(pass->fulls() == 0);
    session.close();
}

TEST_CASE("the relief at rest where a view draws more rasters than there are layers: it asks for no frame, sends no "
          "raster up again and draws the same picture; a camera step that changes its rasters asks for its frame and "
          "sends one up") {
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("full");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    const DunesPack quarters = quarters_pack(dir);

    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    map.set_screen(false, false, false);
    CHECK(session.map(&map).empty());
    auto window = std::make_unique<KeptWindow>();
    KeptWindow* kept = window.get();
    std::string why;
    ATLAS_REQUIRE(session.attach(std::move(window), size, why), why);
    map.set_theme(moment(false));
    map.set_terrain(true);
    const style::CameraState camera = quarters.camera();
    ATLAS_REQUIRE(draw_lit(session, map, *kept, camera).has_value(), "no frame was read back");
    passes::Relief* pass = relief_pass(map);
    ATLAS_REQUIRE(pass != nullptr, "no relief pass");

    // two layers for the view's four rasters: the two nearest go up in the first frame that draws them; the other two
    // wait their turn, then find every layer drawn, in that frame and in each after it at the same view
    pass->hold_layers_to(2);
    CHECK(map.set_packs(quarters.listed()) == "terrain/test/9/0/0 opened\n");
    const std::optional<gpu::Pixels> first = draw_lit(session, map, *kept, camera, 30.0);
    CHECK(first.has_value());
    scene::ReliefTiles* tiles = map.world() != nullptr ? map.world()->relief_tiles() : nullptr;
    ATLAS_REQUIRE(tiles != nullptr, "no relief tiles");
    std::set<std::uint64_t> rasters;
    for (const scene::ReliefDraw& d : tiles->frame().draws) {
        rasters.insert(d.part.tile->serial);
        CHECK(d.under.tile == nullptr);
    }
    CHECK(rasters.size() == 4);
    CHECK(tiles->frame().wanted == 0);
    CHECK(pass->uploads() == 2);
    CHECK_FALSE(pass->fading());
    // every layer drawn: what the scene's cap keeps the map from (the layers as many as its rasters), here the
    // switch's alone
    CHECK(pass->fulls() > 0);

    // at rest: frame after frame, no raster goes up, nothing asks for another frame, and the picture is the same
    for (int i = 0; i < 5; ++i) {
        const standin::Drawn d = session.draw(camera, {});
        if (d.stale) session.remake();
        tiles->wait_idle();
        CHECK(pass->uploads() == 2);
        CHECK_FALSE(pass->fading());
        CHECK_FALSE(map.animating());
    }
    const std::optional<gpu::Pixels> again = draw_lit(session, map, *kept, camera, 30.0);
    ATLAS_REQUIRE(first.has_value(), "the map does not rest");
    ATLAS_REQUIRE(again.has_value(), "the map does not rest");
    CHECK(again->rgba == first->rgba);
    CHECK(pass->uploads() == 2);

    // a rest, not an end: from over the north-east quarter (left unlit, the farthest from the first camera), its
    // raster takes the layer of one no longer drawn (the south-west quarter's, behind the camera), goes up and fades
    // in, and the map rests again
    const double ne_lon = ((((quarters.x12 * 2.0) + 1.5) / 8192.0) * 360.0) - 180.0;
    const double ne_lat = latitude_of((quarters.y12 * 2.0) + 0.5, 13);
    const style::CameraState over_ne = camera_at(ne_lat, ne_lon, 40.0, 48.0, 1'000.0);
    const standin::Drawn stepped = session.draw(over_ne, {});
    if (stepped.stale) session.remake();
    CHECK(pass->uploads() > 2);
    CHECK(pass->fading());
    CHECK(map.animating());
    CHECK(draw_lit(session, map, *kept, over_ne, 30.0).has_value());
    CHECK_FALSE(pass->fading());
    session.close();
}

TEST_CASE("the relief at its cap: a frame's rasters, its tiles' own and the coarser ones under them, never pass the "
          "layers; an under goes, never a tile's own raster, its tiles drawn flat until their own are up, then faded "
          "in, and nothing rests in a coarser raster's light") {
    if (!test::open_session()) return; // no Vulkan here
    const Folder folder("cap");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    const DunesPack quarters = quarters_pack(dir);

    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    map.set_screen(false, false, false);
    CHECK(session.map(&map).empty());
    auto window = std::make_unique<KeptWindow>();
    KeptWindow* kept = window.get();
    std::string why;
    ATLAS_REQUIRE(session.attach(std::move(window), size, why), why);
    map.set_theme(moment(false));
    map.set_terrain(true);
    CHECK(map.set_packs(quarters.listed()) == "terrain/test/9/0/0 opened\n");

    // from 20 km the eye is beyond the coarse reach of every point of the level 12 tile: the walk ends there, and the
    // level 12 raster is baked, sent up and drawn
    const style::CameraState far = quarters.camera(20'000.0);
    ATLAS_REQUIRE(draw_lit(session, map, *kept, far, 60.0).has_value(), "no frame was read back");
    passes::Relief* pass = relief_pass(map);
    ATLAS_REQUIRE(pass != nullptr, "no relief pass");
    scene::ReliefTiles* tiles = map.world() != nullptr ? map.world()->relief_tiles() : nullptr;
    ATLAS_REQUIRE(tiles != nullptr, "no relief tiles");
    CHECK(tiles->frame().draws.size() == 1);
    for (const scene::ReliefDraw& d : tiles->frame().draws) {
        CHECK(d.key.z == 12);
        CHECK(d.own);
    }
    CHECK(pass->uploads() == 1);

    // the scene's cap and the pass's layers four, as the view below asks: its four level 13 rasters, and the level 12
    // raster under them a fifth
    tiles->cap_to(4);
    pass->hold_layers_to(4);
    const style::CameraState near = quarters.camera();
    const auto step = [&]() -> std::optional<gpu::Pixels> {
        const standin::Drawn d = session.draw(near, {});
        if (d.stale) session.remake();
        if (!d.drawn || kept->kept == nullptr) return std::nullopt;
        auto pixels = kept->kept->read(kept->kept->latest());
        tiles->wait_idle();
        if (!pixels) return std::nullopt;
        return std::move(*pixels);
    };
    const auto count = [&tiles](const auto& pick) { return std::ranges::count_if(tiles->frame().draws, pick); };

    // the first frame: the four rasters wanted, their tiles lit by the level 12 raster's quarters (the coarse light)
    const std::optional<gpu::Pixels> coarse = step();
    ATLAS_REQUIRE(coarse.has_value(), "no frame was read back");
    CHECK(tiles->frame().wanted == 4);
    CHECK(tiles->frame().draws.size() == 4);
    CHECK(count([](const scene::ReliefDraw& d) { return !d.own && d.part.tile->key.z == 12; }) == 4);
    CHECK(pass->uploads() == 1);

    // the four baked: each tile's own raster stays and the under goes, the frame's rasters four. Two go up and begin
    // to fade in; the other two wait their turn, flat
    const std::optional<gpu::Pixels> flat = step();
    ATLAS_REQUIRE(flat.has_value(), "no frame was read back");
    CHECK(tiles->frame().wanted == 0);
    CHECK(count([](const scene::ReliefDraw& d) { return d.own && d.part.tile->key.z == 13; }) == 4);
    CHECK(count([](const scene::ReliefDraw& d) { return d.under.tile != nullptr; }) == 0);
    CHECK(tiles->frame().bare == 4);
    CHECK(pass->uploads() == 3);
    CHECK(pass->fading());

    // their turn: the other two go up
    ATLAS_REQUIRE(step().has_value(), "no frame was read back");
    CHECK(pass->uploads() == 5);
    CHECK(pass->fading());

    // at rest, every tile in its own raster's light: no under, no raster left without a layer
    const std::optional<gpu::Pixels> rest = draw_lit(session, map, *kept, near, 30.0);
    ATLAS_REQUIRE(rest.has_value(), "the map does not rest");
    CHECK(count([](const scene::ReliefDraw& d) { return d.own && d.under.tile == nullptr; }) == 4);
    CHECK(pass->uploads() == 5);
    CHECK_FALSE(pass->fading());
    CHECK(pass->fulls() == 0);

    // the step a tile takes, from the coarse light to flat, as the frames show it: how many pixels change and by how
    // much (of 255, the most a channel moves)
    if (coarse->rgba.size() == flat->rgba.size() && rest->rgba.size() == flat->rgba.size()) {
        const auto differ = [](const gpu::Pixels& a, const gpu::Pixels& b) {
            std::size_t pixels = 0;
            int most = 0;
            double sum = 0.0;
            for (std::size_t i = 0; i + 3 < a.rgba.size(); i += 4) {
                int m = 0;
                for (std::size_t k = 0; k < 3; ++k) m = std::max(m, std::abs(int{a.rgba[i + k]} - int{b.rgba[i + k]}));
                if (m == 0) continue;
                ++pixels;
                most = std::max(most, m);
                sum += m;
            }
            return std::format("{} of {} pixels, by {:.1f} on average and {} at most", pixels, a.rgba.size() / 4,
                               pixels > 0 ? sum / static_cast<double>(pixels) : 0.0, most);
        };
        MESSAGE("the coarse light to flat: " << differ(*coarse, *flat));
        MESSAGE("flat to each tile's own light, faded in: " << differ(*flat, *rest));
        MESSAGE("the coarse light to each tile's own: " << differ(*coarse, *rest));
        // PROBE (a trial's, never lands): where the frames differ, in cells of 12 x 16 pixels, each the most a channel
        // moves in the cell: '.' none, '1' to '9' up to 2, 4, 8, 12, 16, 24, 32, 48, more
        const auto grid = [](const gpu::Pixels& a, const gpu::Pixels& b) {
            std::string out = "\n";
            for (std::uint32_t cy = 0; cy < a.height; cy += 16) {
                for (std::uint32_t cx = 0; cx < a.width; cx += 12) {
                    int most = 0;
                    for (std::uint32_t y = cy; y < std::min(a.height, cy + 16); ++y) {
                        for (std::uint32_t x = cx; x < std::min(a.width, cx + 12); ++x) {
                            const std::size_t i = ((std::size_t{y} * a.width) + x) * 4;
                            for (std::size_t k = 0; k < 3; ++k) {
                                most = std::max(most, std::abs(int{a.rgba[i + k]} - int{b.rgba[i + k]}));
                            }
                        }
                    }
                    constexpr std::array<int, 9> steps{2, 4, 8, 12, 16, 24, 32, 48, 256};
                    char c = '.';
                    if (most > 0) {
                        c = '9';
                        for (std::size_t s = 0; s < steps.size(); ++s) {
                            if (most <= steps.at(s)) {
                                c = static_cast<char>('1' + s);
                                break;
                            }
                        }
                    }
                    out += c;
                }
                out += '\n';
            }
            return out;
        };
        MESSAGE("PROBE coarse -> flat:" << grid(*coarse, *flat));
        MESSAGE("PROBE flat -> own:" << grid(*flat, *rest));
        MESSAGE("PROBE coarse -> own:" << grid(*coarse, *rest));
        FAIL_CHECK("PROBE: the frame pair above (a trial's, never lands)");
    }

    // the switches lifted: the same picture (nothing was left in the coarse light)
    tiles->cap_to(scene::ReliefTiles::max_tiles);
    pass->hold_layers_to(passes::Relief::layers);
    const std::optional<gpu::Pixels> whole = draw_lit(session, map, *kept, near, 30.0);
    ATLAS_REQUIRE(whole.has_value(), "the map does not rest");
    CHECK(whole->rgba == rest->rgba);
    CHECK(pass->uploads() == 5);
    session.close();
}

namespace {

/// A board's view (data/regions/places.py): its origin, its camera's target east and south of it (metres), the
/// camera's yaw and pitch (degrees below the horizon) and its distance, and the board's moment.
struct BoardView {
    std::string_view name;
    double lat = 0;
    double lon = 0;
    double east = 0;
    double south = 0;
    double yaw = 0;
    double pitch = 0;
    double distance = 0;
    bool overcast = false;
};

} // namespace

namespace {

/// What the relief costs a frame of `camera` on this device: the frame drawn with the terrain off and on in turn, in
/// batches of eight after two frames to settle each, the medians of the frames' GPU and render thread times and the
/// last frame's draws and triangles on either side. On lavapipe a CPU rasteriser's, which speaks for no phone's GPU:
/// a ratio to flag a relief that doubles a frame, not the phone's cost (VK bench's `terrain on|off` lines are).
[[nodiscard]] std::string cost_of_relief(standin::Session& session, frame::MapFrame& map,
                                         const style::CameraState& camera) {
    struct Side {
        std::vector<double> gpu;
        std::vector<double> thread;
        std::uint32_t draws = 0;
        std::uint32_t triangles_k = 0;
        std::uint32_t fragments_k = 0;
    };
    std::array<Side, 2> sides; // off, on
    for (int round = 0; round < 4; ++round) {
        for (const bool on : {false, true}) {
            map.set_terrain(on);
            Side& side = sides.at(on ? 1 : 0);
            for (int i = 0; i < 10; ++i) {
                const standin::Drawn d = session.draw(camera, {});
                if (d.stale) session.remake();
                if (!d.drawn || i < 2) continue;
                const standin::FrameRecord& r = d.record;
                // a record's GPU times are an earlier frame's: past the two settling frames, this side's
                if ((r.flags & standin::frame_flag::gpu) != 0U) side.gpu.push_back(static_cast<double>(r.gpu_ms));
                side.thread.push_back(static_cast<double>(r.end_ns - r.start_ns - d.wait_ns) / 1e6);
                side.draws = r.draws;
                side.triangles_k = r.triangles_k;
                side.fragments_k = r.fragments_k;
            }
        }
    }
    map.set_terrain(true);
    const auto median = [](std::vector<double> v) {
        if (v.empty()) return 0.0;
        std::ranges::sort(v);
        return v[v.size() / 2];
    };
    const Side& off = sides[0];
    const Side& on = sides[1];
    const double gpu_off = median(off.gpu);
    const double gpu_on = median(on.gpu);
    const double thread_off = median(off.thread);
    const double thread_on = median(on.thread);
    return std::format(
        "the relief's cost at the dunes, sunny (lavapipe, a CPU rasteriser: no phone's GPU): terrain off "
        "gpu {:.2f} ms, render thread {:.2f} ms, {} draws, {}k triangles, {}k fragments ({} frames); "
        "on gpu {:.2f} ms, render thread {:.2f} ms, {} draws, {}k triangles, {}k fragments ({} frames); "
        "gpu on/off {:.2f}, render thread on/off {:.2f}",
        gpu_off, thread_off, off.draws, off.triangles_k, off.fragments_k, off.gpu.size(), gpu_on, thread_on, on.draws,
        on.triangles_k, on.fragments_k, on.gpu.size(), gpu_off > 0.0 ? gpu_on / gpu_off : 0.0,
        thread_off > 0.0 ? thread_on / thread_off : 0.0);
}

} // namespace

TEST_CASE("the boards' views of the dunes and San Gimignano over their terrain packs, for the look's pictures") {
    const std::string packs_dir = environment("ATLAS_RELIEF_PACKS");
    const std::string out_dir = environment("ATLAS_RELIEF_OUT");
    if (packs_dir.empty() || out_dir.empty()) {
        MESSAGE("ATLAS_RELIEF_PACKS and ATLAS_RELIEF_OUT are not set: the boards' views are not drawn here");
        return;
    }
    if (!test::open_session()) return;
    const Folder folder("views");
    const fs::path& dir = folder.path();
    if (!can_start(dir)) return;
    auto started = gpu::start_guarded(start_in(dir));
    ATLAS_REQUIRE(started.has_value(), started.error().reason);
    frame::MapFrame map(2, nullptr, {.cache_dir = dir});
    standin::Session session(*started, {.cache_file = dir / "pipelines.bin", .spirv = 42});
    CHECK(session.map(&map).empty());
    constexpr vk::Extent2D board{.width = 540, .height = 1200};
    auto window = std::make_unique<KeptWindow>();
    KeptWindow* kept = window.get();
    std::string why;
    ATLAS_REQUIRE(session.attach(std::move(window), board, why), why);
    std::vector<fs::path> files;
    for (const fs::directory_entry& e : fs::recursive_directory_iterator(packs_dir)) {
        if (e.is_regular_file() && e.path().extension() == ".atlas") files.push_back(e.path());
    }
    std::ranges::sort(files);
    std::vector<frame::MapPack> packs;
    for (const fs::path& f : files) {
        frame::MapPack p;
        p.number = packs.size() + 1;
        p.ref.id = "terrain/" + f.stem().string();
        p.ref.kind = tiles::PackKind::terrain_country;
        p.ref.path = f.string();
        packs.push_back(std::move(p));
    }
    MESSAGE(map.set_packs(std::move(packs)));
    fs::create_directories(out_dir);
    const std::array<BoardView, 3> views{BoardView{.name = "dunes",
                                                   .lat = 52.4000,
                                                   .lon = 4.5800,
                                                   .east = -1150.0,
                                                   .south = 250.0,
                                                   .yaw = 262.0,
                                                   .pitch = 30.0,
                                                   .distance = 3000.0,
                                                   .overcast = false},
                                         BoardView{.name = "sangimignano",
                                                   .lat = 43.4677,
                                                   .lon = 11.0432,
                                                   .east = -24.0,
                                                   .south = 22.0,
                                                   .yaw = 45.0,
                                                   .pitch = 34.0,
                                                   .distance = 430.0,
                                                   .overcast = true},
                                         BoardView{.name = "sangimignano-far",
                                                   .lat = 43.4677,
                                                   .lon = 11.0432,
                                                   .east = -24.0,
                                                   .south = 22.0,
                                                   .yaw = 45.0,
                                                   .pitch = 34.0,
                                                   .distance = 2400.0,
                                                   .overcast = true}};
    for (const BoardView& v : views) {
        const double kx = 111320.0 * pymath::cos(pymath::radians(v.lat));
        const style::CameraState camera = camera_at(v.lat - (v.south / 110540.0), v.lon + (v.east / kx),
                                                    view::bearing_of(v.yaw), 90.0 - v.pitch, v.distance, board);
        for (const bool overcast : {v.overcast, !v.overcast}) {
            map.set_theme(moment(overcast));
            const std::string_view sky = overcast ? "overcast" : "sunny";
            map.set_terrain(false);
            if (const auto flat = draw_lit(session, map, *kept, camera)) {
                write_ppm(fs::path(out_dir) / std::format("{}-{}-flat.ppm", v.name, sky), *flat);
            }
            map.set_terrain(true);
            map.set_sky_view(true);
            if (const auto lit = draw_lit(session, map, *kept, camera)) {
                write_ppm(fs::path(out_dir) / std::format("{}-{}-relief.ppm", v.name, sky), *lit);
            }
            map.set_sky_view(false);
            if (const auto plain = draw_lit(session, map, *kept, camera)) {
                write_ppm(fs::path(out_dir) / std::format("{}-{}-relief-no-sky-view.ppm", v.name, sky), *plain);
            }
            map.set_sky_view(true);
            if (v.name == "dunes" && !overcast) MESSAGE(cost_of_relief(session, map, camera));
        }
        if (const scene::ReliefTiles* relief = map.world()->relief_tiles(); relief != nullptr) {
            const scene::ReliefStats stats = relief->stats();
            MESSAGE(std::format("{}: {} rasters baked in {:.0f} ms all told, sources {}", v.name, stats.baked,
                                stats.bake_ms, map.terrain_sources()));
        }
    }
    session.close();
}

#endif // !__ANDROID__
