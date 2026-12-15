// A frame of more lines than an instance word holds runs of (passes/Lines.cpp's write_lines: a segment's word is
// (run << 14) | segment, 18 bits of its run) draws the first 2^18 runs and leaves the rest out, never wrapping one onto
// another run's words: ten windows side by side, two across and five deep, each of some 30,000 railways 10 m long (each
// railway's two rails a run, drawn at any distance in the app's map), in one pitched view of the app's map. No tile
// passes a bound of its own (the rails take none: most_tile_dashes and the rest stay apart), and the frame's runs pass
// 2^18 before the cap.
#if !defined(__ANDROID__)

#include "base/arena.hpp"
#include "frame/FrameBuilder.hpp"
#include "frame/PassRegistry.hpp"
#include "geometry/Ground.hpp"
#include "gpu/Frames.hpp"
#include "gpu/Offscreen.hpp"
#include "gpu/PipelineCache.hpp"
#include "load/Window.hpp"
#include "passes/Ground.hpp"
#include "scene/Governor.hpp"
#include "scene/Heaps.hpp"
#include "scene/World.hpp"
#include "tests/base/require.hpp"
#include "tests/gpu/gpu_fixture.hpp"
#include "tests/ground/ground_draw.hpp"
#include "tests/ground/ground_support.hpp"
#include "tests/tiles/support.hpp"
#include "tiles/Container.hpp"
#include "tiles/Grid.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace atlas;

namespace {

/// The first window, Amsterdam's 14/8414/5384, and the ten: two across (east), five deep (south).
const tiles::TileKey first_window = tiles::tile_of(14, 523'746'000, 48'840'000);
constexpr int across = 2;
constexpr int deep = 5;
/// Each window's railways: rows `row_step` apart north to south, each a run of railways `rail_length` long with
/// `rail_gap` between them west to east, `inset` in from the window's sides (degrees).
constexpr double row_step = 0.000045;    // 5 m
constexpr double rail_length = 0.000147; // 10 m
constexpr double rail_gap = 0.000059;    // 4 m
constexpr double inset = 0.0001;

/// The window `i` of the ten (row-major from the north-west).
[[nodiscard]] tiles::TileKey window_of(int i) {
    return {first_window.z, first_window.x + static_cast<std::uint32_t>(i % across),
            first_window.y + static_cast<std::uint32_t>(i / across)};
}

/// Window `w`'s pack, written to the tests' scratch folder, and how many railways it holds.
[[nodiscard]] std::string rails_window(const tiles::TileKey& w, std::size_t& railways) {
    const std::array<std::int32_t, 4> box = tiles::tile_box(w); // south, west, north, east, 1e-7 degrees
    const double south = box[0] / 1e7;
    const double west = box[1] / 1e7;
    const double north = box[2] / 1e7;
    const double east = box[3] / 1e7;
    std::string data = R"({"version": 0.6, "osm3s": {"timestamp_osm_base": "2026-10-22T18:00:00Z"}, "elements": [)";
    railways = 0;
    const auto lat_of = [&](int r) { return north - inset - (static_cast<double>(r) * row_step); };
    const auto lon_of = [&](int c) { return west + inset + (static_cast<double>(c) * (rail_length + rail_gap)); };
    for (int r = 0; lat_of(r) > south + inset; ++r) {
        const double lat = lat_of(r);
        for (int c = 0; lon_of(c) + rail_length < east - inset; ++c) {
            const double lon = lon_of(c);
            data += std::format(R"({}{{"type": "way", "id": {}, "tags": {{"railway": "rail"}}, )"
                                R"("geometry": [{{"lat": {:.7f}, "lon": {:.7f}}}, {{"lat": {:.7f}, "lon": {:.7f}}}]}})",
                                railways == 0 ? "" : ",", 100 + railways, lat, lon, lat, lon + rail_length);
            ++railways;
        }
    }
    data += "]}";
    const auto built = load::build_window(std::as_bytes(std::span(data.data(), data.size())), w, load::place_of(w));
    ATLAS_REQUIRE_OR_RETURN(std::string(), built.has_value(), built.error().what);
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "line-runs-vk";
    std::filesystem::create_directories(folder);
    const std::filesystem::path file = folder / std::format("window-{}-{}.atlas", w.x, w.y);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(built->pack.data()), // NOLINT: the pack's bytes as chars
              static_cast<std::streamsize>(built->pack.size()));
    return file.string();
}

/// A window's tile as stage T builds it on the CPU: its strokes' polylines, its dashes, and what it left out.
struct Built {
    std::size_t polylines = 0;
    std::size_t dashes = 0;
    geometry::GroundCut cut;
};

/// Window `path`'s tile built on the CPU, as stage T builds it.
[[nodiscard]] Built built_tile(const std::string& path) {
    auto pack = test::open_pack(path);
    ATLAS_REQUIRE_OR_RETURN(Built{}, pack.has_value(), tiles::describe(pack.error()));
    const tiles::RenderHead& head = *pack->head();
    tiles::Zstd zstd;
    tiles::TileDecoder decoder;
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    Arena arena(4U << 20U, Growth::grows, "line runs test");
    const auto chunks = pack->chunks().level(head.levels.front());
    ATLAS_REQUIRE_OR_RETURN(Built{}, !chunks.empty());
    auto tile = pack->decode(chunks.front(), zstd, decoder, arena, raw, scratch);
    ATLAS_REQUIRE_OR_RETURN(Built{}, tile.has_value(), tiles::describe(tile.error()));
    const geometry::P2 origin{.x = head.frame.x(tile->header.west), .z = head.frame.z(tile->header.south)};
    const geometry::GroundTile g = geometry::build_ground(*tile, head, *pack->style(), 0, origin);
    Built b{.cut = g.cut};
    for (const geometry::Stroke& s : g.strokes) {
        b.polylines += s.count;
        if (s.kind == geometry::StrokeKind::lanes || s.kind == geometry::StrokeKind::centre) b.dashes += s.count;
    }
    return b;
}

/// The runs the ground's last frame drew lines of, as write_lines would take them with no bound: a polyline of 1 to
/// 16,384 segments of a drawn stroke each.
[[nodiscard]] std::size_t drawn_runs(const passes::GroundFrame& f) {
    std::size_t n = 0;
    for (const passes::DrawnTile& t : f.tiles) {
        const geometry::GroundTile& g = *t.ground;
        for (std::uint32_t i = 0; i < g.strokes.size(); ++i) {
            if (f.stroke_drawn[t.strokes + i] == 0) continue;
            const geometry::Stroke& s = g.strokes[i];
            for (std::uint32_t p = s.first; p < s.first + s.count; ++p) {
                const geometry::Polyline& pl = g.polylines[p];
                const std::uint32_t segments = pl.pairs ? pl.count / 2 : (pl.count < 2 ? 0 : pl.count - 1);
                if (segments > 0 && segments <= 0x4000) ++n;
            }
        }
    }
    return n;
}

} // namespace

TEST_CASE("ground: a frame of more lines than an instance word's runs draws the first 2^18 runs, wrapping none, "
          "from ten windows none of which passes a bound of its own") {
    constexpr int windows = across * deep;
    std::vector<std::string> paths;
    std::size_t lines = 0;
    for (int i = 0; i < windows; ++i) {
        std::size_t railways = 0;
        paths.push_back(rails_window(window_of(i), railways));
        ATLAS_REQUIRE(!paths.back().empty());
        // the premise: no window's tile passes a bound of its own (its dashes, sett lines and streaks all kept)
        const Built b = built_tile(paths.back());
        INFO(std::format("window {}: {} railways, {} polylines, {} dashes", i, railways, b.polylines, b.dashes));
        REQUIRE(b.polylines >= 2 * railways);
        REQUIRE(b.dashes <= geometry::most_tile_dashes);
        REQUIRE_FALSE(b.cut.any());
        lines += b.polylines;
    }
    // the windows hold more lines than the runs together (on the host too), none of them near the cap alone
    MESSAGE(std::format("{} windows, {} polylines in all", windows, lines));
    REQUIRE(lines > (std::size_t{1} << 18U) + 100'000);
    auto session = test::open_session();
    if (!session) return;
    const gpu::Device& device = *session->device;
    auto cache = gpu::PipelineCache::open(device.handle(), device.facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    constexpr std::array<std::string_view, 3> ground_only{"composite", "frosted", "ground"};
    std::vector<std::unique_ptr<frame::Pass>> passes = frame::make_passes(ground_only);
    passes::Ground* g = test::ground_of(passes);
    ATLAS_REQUIRE(g != nullptr);
    auto builder =
        frame::FrameBuilder::create(device, *cache, std::move(passes), {.steps = 0, .grain = false, .grounded = true});
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    double now = 0;
    // the app's map's budgets (frame/MapFrame.cpp), so the ten windows' lines are held as the app holds them: the
    // device's heaps (64 to 256 MB) rather than the world's 64 MB default, the native bytes alike, the governor by them
    const scene::HeapBudget heaps = scene::heap_budget(device);
    auto world = scene::World::create(device, (*builder)->passes(),
                                      {.workers = 3,
                                       .triangle_budget = scene::triangle_budget(heaps.total),
                                       .heaps = heaps,
                                       .native_budget = static_cast<std::size_t>(heaps.total),
                                       .sun = {.enabled = false},
                                       .clock = [&now] { return now; }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    for (int i = 0; i < windows; ++i) {
        const std::string id = "window/" + load::place_of(window_of(i)).name;
        ATLAS_REQUIRE((*world)->store().add(
            {.id = id, .kind = tiles::PackKind::window, .path = paths[static_cast<std::size_t>(i)]}));
    }
    // the app's map, pitched 45 degrees, looking north over the ten from beyond their south side; its target in the
    // east column's railways, 4 insets east of the two columns' seam: the seam itself lies between the windows' data,
    // where no chunk's reach holds it, so World::choose drew no pack (CI, 8 Dec: none of the ten drawn)
    const std::array<std::int32_t, 4> nw = tiles::tile_box(window_of(0));
    const std::array<std::int32_t, 4> se = tiles::tile_box(window_of(windows - 1));
    const double mid_lat = ((nw[2] + se[0]) / 2.0) / 1e7;
    const double mid_lon = (((nw[1] + se[3]) / 2.0) / 1e7) + (4.0 * inset);
    style::CameraState camera = test::s1_camera(mid_lat, mid_lon, 0.0, 45.0, 9'000.0);
    camera.flags &= static_cast<std::uint32_t>(~style::camera_flag::engine_mode);
    auto output = gpu::Offscreen::create(device, {.width = camera.width_px, .height = camera.height_px}, 2);
    ATLAS_REQUIRE(output.has_value(), output.error().text());
    const gpu::Configuration config{.config = gpu::FrameConfig::c,
                                    .route = gpu::Route::renderpass,
                                    .form = gpu::FrameForm::composite,
                                    .target = gpu::CompositeTarget::resolve};
    auto renderer = gpu::Renderer::create(device, **output, **builder, config);
    ATLAS_REQUIRE(renderer.has_value(), renderer.error().text());
    bool settled = false;
    for (int f = 0; f < 121 && !settled; ++f) {
        now = static_cast<double>(f) * 0.25;
        (*builder)->set_inputs({.camera = camera,
                                .theme = test::sunny(),
                                .seconds = now,
                                .mode = frame::Mode::structural,
                                .scene = world->get()});
        auto drawn = (*renderer)->draw(0);
        ATLAS_REQUIRE(drawn.has_value(), drawn.error().text());
        (*renderer)->drain();
        (*world)->residency().wait_idle();
        const scene::Cover& cover = *(*world)->cover();
        settled = f > 4 && cover.missing() == 0 && !cover.tiles().empty() &&
                  std::ranges::all_of(cover.tiles(), [](const scene::CoverTile& t) { return t.fade >= 1.0F; });
    }
    const scene::Cover& cover = *(*world)->cover();
    MESSAGE(std::format("the pack drawn: {}; {} tiles in the cover, {} missing",
                        (*world)->active_pack() != nullptr ? "the cell's windows" : "none", cover.tiles().size(),
                        cover.missing()));
    REQUIRE(settled);
    auto last = (*renderer)->draw(0);
    ATLAS_REQUIRE(last.has_value(), last.error().text());
    (*renderer)->drain();
    // the premise: every window drawn in the one view, and their runs past 2^18 before the cap
    const passes::GroundFrame& f = g->decided();
    const std::size_t runs = drawn_runs(f);
    MESSAGE(std::format("{} of the {} windows drawn, {} runs before the cap", f.tiles.size(), windows, runs));
    REQUIRE(f.tiles.size() == static_cast<std::size_t>(windows));
    REQUIRE(runs > (std::size_t{1} << 18U));
    // the first 2^18 of them run (before: every one, the 2^18th on wrapping onto run 0's words)
    CHECK(g->line_runs() == (1U << 18U));
    for (const std::string& m : session->take_messages()) CHECK_MESSAGE(false, m);
    renderer->reset();
}

#endif
