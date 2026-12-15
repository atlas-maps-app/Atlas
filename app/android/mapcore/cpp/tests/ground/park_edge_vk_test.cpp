// A national park's edge longer than an instance word's 16,384 segments on the host's Vulkan (passes/Lines.cpp's
// write_lines, passes/LinePieces.hpp): stage P files the edge whole in the window of its middle point, and the ground
// draws it in pieces, a run each, where it left it out before (the twin drew it whole). A park whose edge is a circle
// of 20,001 points (300 m about the window's middle, a point every 9.4 cm) draws close up on both sides of the cut at
// its 16,384th segment in the app's map, the validation layer silent; there and drawn for the renders its dashes lie on
// the ground (G2: passes::ground_dash's, no longer the twin's px), their period and dash the ground's at the zoom's
// step on both sides of the cut, and the frame draws nothing beyond the twin's stroke. A park of 1,001 points keeps its
// dashes' places on the ground as the camera comes nearer within a step and as the pitched map pans, and drawn in runs
// of 97 segments (Ground::cut_lines_at) gives the same bytes as drawn whole. So do, in the app's map, a park of four
// points drawn close up in runs of 2, the near plane cutting the start of a piece's one segment (its start's place read
// from its piece's slice of the line's one table, table + 3 + seg: the same bytes show the slice holds the whole
// table's place, not that the place is the ground's), and a big road's edge lines and a taxiway's line, a line px wide
// in their metres there (LINE_METRES), drawn in runs of 2 from near, the near plane cutting a piece's segment, and
// from far. Seen pitched along that park's segment, 283 m long and cut by the near plane, each of its dashes begins
// and ends on the frame where the host projects its ground point. A park in a neighbouring frame cell's window, drawn
// at the frame drawn's scale along x and through a blend of frames, keeps its dashes where the ground has them; one
// running to the horizon is drawn at its dashes' mean where a period spans under 2 px; and at a step's threshold both
// patterns are drawn, each at its share.
#if !defined(__ANDROID__)

#include "base/arena.hpp"
#include "base/pymath/PyMath.hpp"
#include "frame/FrameBuilder.hpp"
#include "frame/PassRegistry.hpp"
#include "geometry/Ground.hpp"
#include "gpu/Frames.hpp"
#include "gpu/Offscreen.hpp"
#include "gpu/PipelineCache.hpp"
#include "load/Window.hpp"
#include "passes/Ground.hpp"
#include "passes/LinePieces.hpp"
#include "scene/Cover.hpp"
#include "scene/World.hpp"
#include "style/CameraState.hpp"
#include "style/Theme.hpp"
#include "tests/base/require.hpp"
#include "tests/gpu/gpu_fixture.hpp"
#include "tests/ground/ground_draw.hpp"
#include "tests/ground/ground_support.hpp"
#include "tests/load/corner.hpp"
#include "tests/tiles/support.hpp"
#include "tiles/Container.hpp"
#include "tiles/Grid.hpp"
#include "twin/Twin.hpp"
#include "view/Camera.hpp"
#include "view/Frames.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace atlas;
namespace pm = atlas::pymath;

namespace {

const tiles::TileKey window_tile = tiles::tile_of(14, 523'746'000, 48'840'000);
constexpr double kz = 110540.0; // the frame's metres a degree of latitude, as the tests' cameras take them

/// The window's tile's middle (lat, lon).
[[nodiscard]] std::array<double, 2> middle() {
    const std::array<std::int32_t, 4> b = tiles::tile_box(window_tile);
    return {(b[0] + b[2]) / 2e7, (b[1] + b[3]) / 2e7};
}

[[nodiscard]] double kx() { return 111320.0 * pm::cos(pm::radians(middle()[0])); }

/// A park's edge: a circle of `points` points `radius` m about the tile's middle, point i at i / points of a turn
/// counterclockwise from the east, on the data's grid (seven decimals); the way closes on its first point.
struct Ring {
    std::uint32_t points = 0;
    double radius = 0;

    [[nodiscard]] std::array<double, 2> at(std::uint32_t i) const {
        const double a = 2.0 * pm::pi * static_cast<double>(i) / static_cast<double>(points);
        const std::array<double, 2> m = middle();
        return {m[0] + (radius * pm::sin(a) / kz), m[1] + (radius * pm::cos(a) / kx())};
    }
};

/// The window of the tile's data `data` (Overpass's JSON), its pack written to the tests' scratch folder (`name`'s
/// folder); empty where it does not build.
[[nodiscard]] std::string write_window(const std::string& data, const std::string& name) {
    const auto built = load::build_window(std::as_bytes(std::span(data.data(), data.size())), window_tile,
                                          load::place_of(window_tile));
    ATLAS_REQUIRE_OR_RETURN(std::string(), built.has_value(), built.error().what);
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / name;
    std::filesystem::create_directories(folder);
    const std::filesystem::path file = folder / "window.atlas";
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(built->pack.data()), // NOLINT: the pack's bytes as chars
              static_cast<std::streamsize>(built->pack.size()));
    return file.string();
}

/// The window of a park with edge `ring`, its pack written to the tests' scratch folder (`name`'s folder).
[[nodiscard]] std::string park_window(const Ring& ring, const std::string& name) {
    std::string data =
        R"({"version": 0.6, "osm3s": {"timestamp_osm_base": "2026-10-22T18:00:00Z"}, "elements": [)"
        R"({"type": "way", "id": 70, "tags": {"boundary": "national_park", "name": "Ring"}, "geometry": [)";
    for (std::uint32_t i = 0; i <= ring.points; ++i) {
        const std::array<double, 2> p = ring.at(i % ring.points);
        data += std::format(R"({}{{"lat": {:.7f}, "lon": {:.7f}}})", i == 0 ? "" : ", ", p[0], p[1]);
    }
    data += "]}]}";
    return write_window(data, name);
}

/// The latitudes of the road's and the taxiway's five points, 332 m apart (markings_vk_test's), and their longitudes,
/// 20 m apart: a camera looking north between them shows both.
constexpr std::array<double, 5> line_lats{52.3630, 52.3660, 52.3690, 52.3720, 52.3750};
constexpr double road_lon = 4.8830;
constexpr double taxiway_lon = 4.8832942;

/// The window of a primary road of two lanes (8 m) and a taxiway (23 m) along the latitudes, its pack written to the
/// tests' scratch folder (`name`'s folder): the road's edge lines and the taxiway's line are a line px wide, in their
/// metres in the app's map (LINE_METRES; the road's to their cut), four segments each; its lane lines are dashes, a
/// segment each.
[[nodiscard]] std::string lines_window(const std::string& name) {
    std::string road;
    std::string taxiway;
    for (const double lat : line_lats) {
        road += std::format(R"({}{{"lat": {:.7f}, "lon": {:.7f}}})", road.empty() ? "" : ", ", lat, road_lon);
        taxiway += std::format(R"({}{{"lat": {:.7f}, "lon": {:.7f}}})", taxiway.empty() ? "" : ", ", lat, taxiway_lon);
    }
    const std::string data =
        R"({"version": 0.6, "osm3s": {"timestamp_osm_base": "2026-11-02T08:00:00Z"}, "elements": [)"
        R"({"type": "way", "id": 40, "tags": {"highway": "primary", "lanes": "2"}, "geometry": [)" +
        road + R"(]}, {"type": "way", "id": 31, "tags": {"aeroway": "taxiway"}, "geometry": [)" + taxiway + "]}]}";
    return write_window(data, name);
}

/// The points of the window's park's edge, on the CPU as stage T builds it: its one polyline's (0 where there is
/// none, or more than one).
[[nodiscard]] std::uint32_t edge_points(const std::string& path) {
    auto pack = test::open_pack(path);
    ATLAS_REQUIRE_OR_RETURN(0, pack.has_value(), tiles::describe(pack.error()));
    const tiles::RenderHead& head = *pack->head();
    tiles::Zstd zstd;
    tiles::TileDecoder decoder;
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    Arena arena(8U << 20U, Growth::grows, "park edge test");
    const auto chunks = pack->chunks().level(head.levels.front());
    ATLAS_REQUIRE_OR_RETURN(0, chunks.size() == 1);
    auto tile = pack->decode(chunks.front(), zstd, decoder, arena, raw, scratch);
    ATLAS_REQUIRE_OR_RETURN(0, tile.has_value(), tiles::describe(tile.error()));
    const geometry::P2 origin{.x = head.frame.x(tile->header.west), .z = head.frame.z(tile->header.south)};
    const geometry::GroundTile g = geometry::build_ground(*tile, head, *pack->style(), 0, origin);
    const geometry::Stroke* edge = nullptr;
    for (const geometry::Stroke& s : g.strokes) {
        if (s.kind != geometry::StrokeKind::park) continue;
        if (edge != nullptr || s.count != 1) return 0;
        edge = &s;
    }
    return edge != nullptr ? g.polylines[edge->first].count : 0;
}

/// A polyline the frame's lines drew, by its decisions: its stroke's kind, its segments, and those with one end behind
/// the near plane, which the app's map draws from the near plane on (stroke_vs: that end free) and the renders leave
/// out.
struct DrawnLine {
    geometry::StrokeKind kind{};
    std::uint32_t segments = 0;
    std::vector<std::uint32_t> free_starts; ///< its segments whose start lies behind the near plane, their end ahead
    std::vector<std::uint32_t> free_ends;   ///< its segments whose end lies behind the near plane, their start ahead
};

/// The park's edge as a frame placed it: its polyline's points in its tile's metres (from its south-west corner) at its
/// height, its tile's place relative to the eye (TilePlace, whose scale along x is the frame drawn's metres a tile
/// metre) and the frame's view, so a point along it lies on the frame where stroke_vs puts it (unsnapped); each point's
/// metres from the first along them (the tile's, as dash_table counts them) and, where every one lies ahead of the near
/// plane (`whole`), its device px; the dash and the period (metres: passes::ground_dash's at the metres a CSS px takes
/// at the target).
struct PlacedEdge {
    std::vector<geometry::P2> points;
    double y = 0;
    shaders::TilePlace place{};
    std::optional<view::View> view;
    bool whole = true;
    std::vector<std::array<double, 2>> path;
    std::vector<double> metres;
    std::array<double, 2> dash{};

    /// The device px of the tile's point (x, z) at the edge's height; nothing nearer than the near plane.
    [[nodiscard]] std::optional<std::array<double, 2>> at(double x, double z) const {
        if (!view) return std::nullopt;
        const view::Vec3& eye = view->camera().eye();
        const view::Vec3 p{eye.x + static_cast<double>(place.offset.x) + (x * static_cast<double>(place.scale.x)),
                           eye.y + static_cast<double>(place.offset.y) + y,
                           eye.z + static_cast<double>(place.offset.z) + z};
        const std::optional<view::Vec2> px = view->device_proj(p);
        if (!px) return std::nullopt;
        return std::array<double, 2>{px->x, px->y};
    }
};

/// The park's edge as the frame `decided` in `view` placed it: its one polyline, drawn once; nothing where there is
/// none, or more.
[[nodiscard]] std::optional<PlacedEdge> placed_park(const passes::GroundFrame& decided, const view::View& view) {
    std::optional<PlacedEdge> out;
    for (const passes::DrawnTile& t : decided.tiles) {
        const geometry::GroundTile& tile = *t.ground;
        for (std::uint32_t i = 0; i < tile.strokes.size(); ++i) {
            const geometry::Stroke& s = tile.strokes[i];
            if (s.kind != geometry::StrokeKind::park || decided.stroke_drawn[t.strokes + i] == 0) continue;
            if (out || s.count != 1) return std::nullopt;
            const geometry::Polyline& pl = tile.polylines[s.first];
            PlacedEdge e;
            e.y = pl.y;
            e.place = t.place;
            e.view = view;
            e.dash = passes::ground_dash(view.camera().spec().dist / view.camera().focal(), s.dash);
            double along = 0;
            for (std::uint32_t k = 0; k < pl.count; ++k) {
                // stage T's points are the frame's metres; the tile's place takes them from its corner (ground.slang)
                const geometry::P2& at = tile.points[pl.first + k];
                const geometry::P2 q{.x = at.x - tile.origin.x, .z = at.z - tile.origin.z};
                if (k > 0) along += pm::hypot(q.x - e.points.back().x, q.z - e.points.back().z);
                const std::optional<std::array<double, 2>> px = e.at(q.x, q.z);
                e.whole = e.whole && px.has_value();
                e.points.push_back(q);
                e.metres.push_back(along);
                if (px) e.path.push_back(*px);
            }
            if (!e.whole) e.path.clear();
            out = std::move(e);
        }
    }
    return out;
}

/// A frame of a window drawn by the ground alone: its pixels as the image holds them and in RGBA8, the runs of its
/// lines, the pair polylines left out, the twin's park edge (its subpaths in device px, the stroke's width there, the
/// device px a CSS px), the polylines its lines drew, the park's edge's dashes on the ground (passes::ground_dash's
/// dash and period, metres, at the metres a CSS px takes at the camera's target), and the park's edge as the frame
/// placed it.
struct EdgeDraw {
    gpu::Packed packed;
    gpu::Pixels pixels;
    std::uint32_t runs = 0;
    std::uint32_t left_out = 0;
    std::vector<std::vector<std::array<double, 2>>> twin;
    double width = 0;
    double density = 0;
    std::vector<std::string> messages;
    std::vector<DrawnLine> lines;
    double metres_per_px = 0;
    std::array<double, 2> dash{};
    std::optional<PlacedEdge> park;
};

/// The window at `path` drawn at `camera` (in the app's map where `grounded`), its lines in runs of at most `most`
/// segments, until its tile is built and faded in, then once more.
std::optional<EdgeDraw> draw_edge(const test::Session& session, const std::string& path,
                                  const style::CameraState& camera, bool grounded, std::uint32_t most) {
    const gpu::Device& device = *session.device;
    auto cache = gpu::PipelineCache::open(device.handle(), device.facts(), {}, 0, false);
    if (!cache) return std::nullopt;
    constexpr std::array<std::string_view, 3> ground_only{"composite", "frosted", "ground"};
    std::vector<std::unique_ptr<frame::Pass>> passes = frame::make_passes(ground_only);
    passes::Ground* g = test::ground_of(passes);
    if (g == nullptr) return std::nullopt;
    g->cut_lines_at(most);
    auto builder = frame::FrameBuilder::create(device, *cache, std::move(passes),
                                               {.steps = 0, .grain = false, .grounded = grounded});
    if (!builder) return std::nullopt;
    double now = 0;
    auto world = scene::World::create(device, (*builder)->passes(),
                                      {.workers = 3, .sun = {.enabled = false}, .clock = [&now] { return now; }});
    if (!world) return std::nullopt;
    const std::string id = "window/" + load::place_of(window_tile).name;
    if (!(*world)->store().add({.id = id, .kind = tiles::PackKind::window, .path = path})) return std::nullopt;
    auto output = gpu::Offscreen::create(device, {.width = camera.width_px, .height = camera.height_px}, 2);
    if (!output) return std::nullopt;
    const gpu::Configuration config{.config = gpu::FrameConfig::c,
                                    .route = gpu::Route::renderpass,
                                    .form = gpu::FrameForm::composite,
                                    .target = gpu::CompositeTarget::resolve};
    auto renderer = gpu::Renderer::create(device, **output, **builder, config);
    if (!renderer) return std::nullopt;
    // sunny without the clouds' shadows, which move with the clock, or the haze, which tints the frame's far rows
    style::ThemeBlock theme = test::sunny();
    theme.flags &= ~style::theme_flag::cloud_shadows;
    theme.cloud_shadows = 0;
    theme.haze_max = 0;
    bool settled = false;
    for (int f = 0; f < 61 && !settled; ++f) {
        now = static_cast<double>(f) * 0.25;
        (*builder)->set_inputs(
            {.camera = camera, .theme = theme, .seconds = now, .mode = frame::Mode::structural, .scene = world->get()});
        if (!(*renderer)->draw(0)) return std::nullopt;
        (*renderer)->drain();
        (*world)->residency().wait_idle();
        const scene::Cover& cover = *(*world)->cover();
        settled = f > 4 && cover.missing() == 0 && !cover.tiles().empty() &&
                  std::ranges::all_of(cover.tiles(), [](const scene::CoverTile& t) { return t.fade >= 1.0F; });
    }
    if (!settled) return std::nullopt;
    // the last frame at one moment, whichever frame the tile settled by, so two draws differ by their lines alone
    now = 16.0;
    (*builder)->set_inputs(
        {.camera = camera, .theme = theme, .seconds = now, .mode = frame::Mode::structural, .scene = world->get()});
    if (!(*renderer)->draw(0)) return std::nullopt;
    (*renderer)->drain();
    auto packed = (*output)->read_packed((*output)->latest());
    if (!packed) return std::nullopt;
    EdgeDraw d;
    d.pixels = gpu::to_rgba8(*packed);
    d.packed = std::move(*packed);
    d.runs = g->line_runs();
    d.left_out = g->lines_left_out();
    // the polylines drawn, each tile's points by its own camera; the park's edge's dashes (CSS px)
    std::array<double, 2> park_dash{};
    const passes::GroundFrame& decided = g->decided();
    for (const passes::DrawnTile& t : decided.tiles) {
        const geometry::GroundTile& tile = *t.ground;
        for (std::uint32_t i = 0; i < tile.strokes.size(); ++i) {
            if (decided.stroke_drawn[t.strokes + i] == 0) continue;
            const geometry::Stroke& s = tile.strokes[i];
            if (s.kind == geometry::StrokeKind::park) park_dash = s.dash;
            for (std::uint32_t p = s.first; p < s.first + s.count; ++p) {
                const geometry::Polyline& pl = tile.polylines[p];
                if (pl.pairs || pl.count < 2) continue;
                DrawnLine line{.kind = s.kind, .segments = pl.count - 1};
                const auto behind = [&](std::uint32_t k) {
                    const geometry::P2 q = tile.points[pl.first + k];
                    return t.cam->depth({q.x, pl.y, q.z}) < t.cam->near();
                };
                for (std::uint32_t k = 0; k < line.segments; ++k) {
                    if (behind(k) && !behind(k + 1)) line.free_starts.push_back(k);
                    if (!behind(k) && behind(k + 1)) line.free_ends.push_back(k);
                }
                d.lines.push_back(std::move(line));
            }
        }
    }
    const frame::FrameState& state = (*builder)->state();
    if (state.view) {
        // as write_lines takes them
        d.metres_per_px = state.view->camera().spec().dist / state.view->camera().focal();
        d.dash = passes::ground_dash(d.metres_per_px, park_dash);
        d.park = placed_park(decided, *state.view);
    }
    twin::Stream s;
    g->emit(state, s, passes::Ground::phase_opaque);
    const twin::Decoded decoded = twin::decode(s.bytes());
    REQUIRE(decoded.error.empty());
    const auto density = static_cast<double>(state.block.camera.frame.z);
    d.density = density;
    for (const twin::Element& e : decoded.document.elements) {
        if (e.layer != twin::Layer::ground || e.kind != twin::Op::path || e.dashes.empty()) continue;
        std::size_t start = 0;
        for (const std::uint32_t end : e.subpath_ends) {
            std::vector<std::array<double, 2>> p;
            for (std::size_t k = start; k < end; ++k) {
                p.push_back(
                    {static_cast<double>(e.points[k].x) * density, static_cast<double>(e.points[k].y) * density});
            }
            d.twin.push_back(std::move(p));
            start = end;
        }
        d.width = static_cast<double>(e.style.stroke_width) * density;
    }
    d.messages = session.take_messages();
    renderer->reset();
    return d;
}

/// Whether pixel (x, y) of `a` differs from `b`'s by more than `by` levels in a channel.
[[nodiscard]] bool differs(const gpu::Pixels& a, const gpu::Pixels& b, std::uint32_t x, std::uint32_t y, int by) {
    const std::size_t i = 4 * ((static_cast<std::size_t>(y) * a.width) + x);
    for (std::size_t c = 0; c < 4; ++c) {
        if (std::abs(static_cast<int>(a.rgba[i + c]) - static_cast<int>(b.rgba[i + c])) > by) return true;
    }
    return false;
}

/// The frame's mark at device px `p`: 1 where it drew over the ground (by more than 8 levels in a channel), 0 where it
/// left the ground as it is (by at most 2), -1 for neither (a dash's end, partly covered) or within 4 px of its edges.
[[nodiscard]] int mark_at(const gpu::Pixels& drawn, const gpu::Pixels& ground, const std::array<double, 2>& p) {
    if (p[0] < 4 || p[1] < 4 || p[0] > drawn.width - 4.0 || p[1] > drawn.height - 4.0) return -1;
    const auto x = static_cast<std::uint32_t>(p[0]);
    const auto y = static_cast<std::uint32_t>(p[1]);
    if (differs(drawn, ground, x, y, 8)) return 1;
    return differs(drawn, ground, x, y, 2) ? -1 : 0;
}

/// A place along the twin's park edge on the frame: its device px, where it lies along the polyline (its segment's
/// index plus its share of it) and along the path (CSS px from the subpath's start), and the frame's mark there.
struct Mark {
    std::array<double, 2> at{};
    double place = 0;
    double along = 0;
    int drawn = -1;
};

/// The frame's marks along the twin's subpath `path` (device px, `density` a CSS px) every 0.25 CSS px of it, where it
/// lies on the frame.
[[nodiscard]] std::vector<Mark> marks_along(const std::vector<std::array<double, 2>>& path, double density,
                                            const gpu::Pixels& drawn, const gpu::Pixels& ground) {
    std::vector<Mark> out;
    double along = 0; // CSS px
    for (std::size_t k = 0; k + 1 < path.size(); ++k) {
        const std::array<double, 2>& a = path[k];
        const std::array<double, 2>& b = path[k + 1];
        const double len = pm::hypot(b[0] - a[0], b[1] - a[1]) / density;
        for (auto i = static_cast<std::int64_t>(std::ceil(along / 0.25)); (0.25 * static_cast<double>(i)) - along < len;
             ++i) {
            const double at = 0.25 * static_cast<double>(i);
            const double f = len > 0 ? (at - along) / len : 0;
            const std::array<double, 2> p{a[0] + ((b[0] - a[0]) * f), a[1] + ((b[1] - a[1]) * f)};
            if (p[0] < 4 || p[1] < 4 || p[0] > drawn.width - 4.0 || p[1] > drawn.height - 4.0) continue;
            out.push_back(
                {.at = p, .place = static_cast<double>(k) + f, .along = at, .drawn = mark_at(drawn, ground, p)});
        }
        along += len;
    }
    return out;
}

/// A whole dash the marks show: where it starts and ends along the path (CSS px), each halfway between the last mark
/// of one kind and the first of the other; its start's place along the polyline; and its stretch of the marks, a new
/// one where they are more than 0.5 CSS px apart (off the frame between) or where the marks drawn or left are more than
/// 1.5 apart (too far to place a change between).
struct Dash {
    double start = 0;
    double end = 0;
    double place = 0;
    std::uint32_t stretch = 0;
};

[[nodiscard]] std::vector<Dash> dashes_of(const std::vector<Mark>& marks) {
    std::vector<Dash> out;
    std::uint32_t stretch = 0;
    const Mark* last = nullptr; // the stretch's last mark drawn or left
    std::optional<Dash> open;
    for (std::size_t i = 0; i < marks.size(); ++i) {
        const Mark& m = marks[i];
        if (i > 0 && m.along - marks[i - 1].along > 0.5) {
            ++stretch;
            last = nullptr;
            open.reset();
        }
        if (m.drawn < 0) continue;
        if (last != nullptr && m.along - last->along > 1.5) {
            ++stretch;
            last = nullptr;
            open.reset();
        }
        if (last != nullptr && last->drawn != m.drawn) {
            const double at = (last->along + m.along) / 2;
            if (m.drawn == 1) {
                open = Dash{.start = at, .end = at, .place = m.place, .stretch = stretch};
            } else if (open) {
                open->end = at;
                out.push_back(*open);
                open.reset();
            }
        }
        last = &m;
    }
    return out;
}

/// The middle value of `v`.
[[nodiscard]] double median(std::vector<double> v) {
    ATLAS_REQUIRE_OR_RETURN(0.0, !v.empty());
    const auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
    std::ranges::nth_element(v, mid);
    return *mid;
}

/// The frame's dashes along the twin's one subpath of `ring`'s points, on both sides of the cut at a run's segments
/// (ten periods or more each, one across it): their period and dash the ground's (EdgeDraw::dash, metres) in the CSS
/// px a metre the path shows, the medians within 0.5 and 1 CSS px of them, every period within 3 (the vertex stage
/// snaps the points at rest). Along the screen (before G2) they were 7 and 12 CSS px.
void check_dashes(const EdgeDraw& drawn, const EdgeDraw& ground, const Ring& ring) {
    ATLAS_REQUIRE(drawn.dash[0] > 0, "the frame dashes the park's edge");
    const std::vector<Mark> marks = marks_along(drawn.twin.front(), drawn.density, drawn.pixels, ground.pixels);
    ATLAS_REQUIRE(marks.size() > 100);
    const double chord = 2.0 * ring.radius * pm::sin(pm::pi / static_cast<double>(ring.points));
    const double per_metre =
        (marks.back().along - marks.front().along) / ((marks.back().place - marks.front().place) * chord);
    const double period = drawn.dash[1] * per_metre;
    const double dash = drawn.dash[0] * per_metre;
    const std::vector<Dash> dashes = dashes_of(marks);
    const auto cut = static_cast<double>(passes::run_segments_most);
    std::vector<double> periods;
    std::vector<double> lengths;
    std::array<std::size_t, 2> sides{};
    std::size_t across = 0;
    std::size_t wrong = 0;
    for (std::size_t i = 0; i < dashes.size(); ++i) {
        lengths.push_back(dashes[i].end - dashes[i].start);
        if (i == 0 || dashes[i].stretch != dashes[i - 1].stretch) continue;
        const double p = dashes[i].start - dashes[i - 1].start;
        periods.push_back(p);
        ++sides.at(dashes[i].place < cut ? 0 : 1);
        if (dashes[i - 1].place < cut && dashes[i].place >= cut) ++across;
        if (std::abs(p - period) > 3.0 && ++wrong <= 10) {
            MESSAGE(std::format("a period of {:.2f} CSS px at place {:.2f}", p, dashes[i].place));
        }
    }
    MESSAGE(std::format("{} dashes, {} periods ({} before the cut, {} after); the ground's period {:.2f} CSS px, its "
                        "dash {:.2f} ({:.4f} m a CSS px at the target)",
                        dashes.size(), periods.size(), sides[0], sides[1], period, dash, drawn.metres_per_px));
    CHECK(sides[0] >= 10);
    CHECK(sides[1] >= 10);
    CHECK(across == 1);
    ATLAS_REQUIRE(!periods.empty());
    CHECK(std::abs(median(periods) - period) < 0.5);
    CHECK(std::abs(median(lengths) - dash) < 1.0);
    CHECK(wrong == 0);
}

/// The frame's firm marks at `places` along the twin's one subpath (a segment's index plus its share of it): drawn or
/// left where every place within 3 device px of it along the path is so too, else -1.
[[nodiscard]] std::vector<int> firm_marks(const EdgeDraw& drawn, const EdgeDraw& ground,
                                          const std::vector<double>& places) {
    const std::vector<std::array<double, 2>>& path = drawn.twin.front();
    std::vector<std::array<double, 2>> at;
    std::vector<int> marks;
    at.reserve(places.size());
    marks.reserve(places.size());
    for (const double u : places) {
        const auto k = std::min(static_cast<std::size_t>(u), path.size() - 2);
        const double f = u - static_cast<double>(k);
        const std::array<double, 2>& a = path[k];
        const std::array<double, 2>& b = path[k + 1];
        at.push_back({a[0] + ((b[0] - a[0]) * f), a[1] + ((b[1] - a[1]) * f)});
        marks.push_back(mark_at(drawn.pixels, ground.pixels, at.back()));
    }
    const auto near = [&](std::size_t i, std::size_t j) {
        return pm::hypot(at[i][0] - at[j][0], at[i][1] - at[j][1]) <= 3.0;
    };
    std::vector<int> firm(marks.size(), -1);
    for (std::size_t i = 0; i < marks.size(); ++i) {
        if (marks[i] < 0) continue;
        bool same = true;
        for (std::size_t j = i; same && j > 0 && near(i, j - 1); --j) same = marks[j - 1] == marks[i];
        for (std::size_t j = i + 1; same && j < marks.size() && near(i, j); ++j) same = marks[j] == marks[i];
        if (same) firm[i] = marks[i];
    }
    return firm;
}

/// How two frames of `ring`'s edge mark its places, every twelfth of a segment: how many both mark firmly, and how many
/// of those they mark otherwise. A place firm in both lies 3 device px or more from either frame's change there, so
/// two frames whose dashes lie alike on the ground mark it alike though the vertex stage snaps each at rest (a CSS px's
/// half a side, under 1.9 device px).
struct Alike {
    std::size_t compared = 0;
    std::size_t differ = 0;
};

[[nodiscard]] Alike alike(const EdgeDraw& a, const EdgeDraw& a_ground, const EdgeDraw& b, const EdgeDraw& b_ground,
                          const Ring& ring) {
    std::vector<double> places;
    places.reserve(static_cast<std::size_t>(ring.points) * 12);
    for (std::uint32_t i = 0; i < ring.points * 12; ++i) places.push_back(static_cast<double>(i) / 12.0);
    const std::vector<int> fa = firm_marks(a, a_ground, places);
    const std::vector<int> fb = firm_marks(b, b_ground, places);
    Alike out;
    for (std::size_t i = 0; i < places.size(); ++i) {
        if (fa[i] < 0 || fb[i] < 0) continue;
        ++out.compared;
        if (fa[i] != fb[i] && ++out.differ <= 10) {
            MESSAGE(std::format("at place {:.3f}: the first frame {}, the second {}", places[i],
                                fa[i] == 1 ? "draws" : "leaves it", fb[i] == 1 ? "draws" : "leaves it"));
        }
    }
    return out;
}

/// The distance from (x, y) to the twin's subpaths, at most `reach` (beyond it: `reach`).
[[nodiscard]] double distance_to(const std::vector<std::vector<std::array<double, 2>>>& paths, double x, double y,
                                 double reach) {
    double least = reach;
    for (const auto& p : paths) {
        for (std::size_t k = 0; k + 1 < p.size(); ++k) {
            const std::array<double, 2>& a = p[k];
            const std::array<double, 2>& b = p[k + 1];
            if (std::max(a[0], b[0]) < x - least || std::min(a[0], b[0]) > x + least ||
                std::max(a[1], b[1]) < y - least || std::min(a[1], b[1]) > y + least) {
                continue;
            }
            const double dx = b[0] - a[0];
            const double dy = b[1] - a[1];
            const double l2 = (dx * dx) + (dy * dy);
            const double t = l2 == 0 ? 0 : std::clamp((((x - a[0]) * dx) + ((y - a[1]) * dy)) / l2, 0.0, 1.0);
            least = std::min(least, pm::hypot(a[0] + (t * dx) - x, a[1] + (t * dy) - y));
        }
    }
    return least;
}

/// The camera straight down from `distance` m over point `i` of `ring`, at rest; in engine mode where `engine`.
[[nodiscard]] style::CameraState over(const Ring& ring, std::uint32_t i, double distance, bool engine) {
    const std::array<double, 2> p = ring.at(i);
    style::CameraState c = test::s1_camera(p[0], p[1], 0.0, 0.0, distance);
    if (!engine) c.flags &= static_cast<std::uint32_t>(~style::camera_flag::engine_mode);
    return c;
}

/// `c` with the ground's lines left out (camera_part::ground_lines): the frame the edge is drawn over.
[[nodiscard]] style::CameraState without_lines(style::CameraState c) {
    c.parts |= style::camera_part::ground_lines;
    return c;
}

/// The camera looking north between the road and the taxiway from `eye` (the latitude of the ground under it) at
/// `pitch` from `distance` m, at rest, in the app's map.
[[nodiscard]] style::CameraState along_lines(double eye, double pitch, double distance) {
    const double back = distance * pm::sin(pm::radians(pitch));
    style::CameraState c = test::s1_camera(eye + (back / kz), (road_lon + taxiway_lon) / 2, 0.0, pitch, distance);
    c.flags &= static_cast<std::uint32_t>(~style::camera_flag::engine_mode);
    return c;
}

const Ring long_ring{.points = 20'000, .radius = 300.0};

} // namespace

TEST_CASE("ground: a park's edge of 20,001 points is filed whole in one window, more segments than a run holds") {
    const std::string path = park_window(long_ring, "park-edge-long");
    ATLAS_REQUIRE(!path.empty());
    const std::uint32_t points = edge_points(path);
    // every point of the way, its first again at its end: 20,000 segments, two runs' pieces
    CHECK(points == long_ring.points + 1);
    CHECK(points - 1 > passes::run_segments_most);
    CHECK(passes::line_pieces(points - 1).size() == 2);
}

TEST_CASE("ground: in the app's map a park's edge past a run's segments draws close up on both sides of its cut") {
    const std::string path = park_window(long_ring, "park-edge-app");
    ATLAS_REQUIRE(!path.empty());
    ATLAS_REQUIRE(edge_points(path) == long_ring.points + 1);
    auto session = test::open_session();
    if (!session) return;
    // 56 m straight down over the cut, the edge's 16,384th point: some 390 of its segments on the frame. A CSS px is
    // 0.040 m at the target there, a step's pattern alone (at 60 m, 0.043 m, the doubled pattern dissolves in at
    // 17.5 %: passes::dash_twice; check_dashes reads one pattern)
    const style::CameraState camera = over(long_ring, passes::run_segments_most, 56.0, false);
    const auto drawn = draw_edge(*session, path, camera, true, passes::run_segments_most);
    ATLAS_REQUIRE(drawn.has_value(), "the frame draws");
    const auto ground = draw_edge(*session, path, without_lines(camera), true, passes::run_segments_most);
    ATLAS_REQUIRE(ground.has_value(), "the frame without the lines draws");
    for (const std::string& m : drawn->messages) CHECK_MESSAGE(false, m);
    for (const std::string& m : ground->messages) CHECK_MESSAGE(false, m);
    // the edge in two pieces (before: none, left out whole), no pair polyline left out
    CHECK(drawn->runs == 2);
    CHECK(ground->runs == 0);
    CHECK(drawn->left_out == 0);
    // the twin's edge: one subpath of all its points, all of them ahead of the near plane
    ATLAS_REQUIRE(drawn->twin.size() == 1);
    ATLAS_REQUIRE(drawn->twin.front().size() == long_ring.points + 1);
    // its dashes on the ground on either side of the cut, on across it
    check_dashes(*drawn, *ground, long_ring);
}

TEST_CASE("ground: a park's edge past a run's segments, drawn for the renders, keeps its dashes on across its cut") {
    const std::string path = park_window(long_ring, "park-edge-twin");
    ATLAS_REQUIRE(!path.empty());
    ATLAS_REQUIRE(edge_points(path) == long_ring.points + 1);
    auto session = test::open_session();
    if (!session) return;
    // as close as the app's map's case, a step's pattern alone
    const style::CameraState camera = over(long_ring, passes::run_segments_most, 56.0, true);
    const auto drawn = draw_edge(*session, path, camera, false, passes::run_segments_most);
    ATLAS_REQUIRE(drawn.has_value(), "the frame draws");
    const auto ground = draw_edge(*session, path, without_lines(camera), false, passes::run_segments_most);
    ATLAS_REQUIRE(ground.has_value(), "the frame without the lines draws");
    for (const std::string& m : drawn->messages) CHECK_MESSAGE(false, m);
    CHECK(drawn->runs == 2);
    ATLAS_REQUIRE(drawn->twin.size() == 1);
    ATLAS_REQUIRE(drawn->twin.front().size() == long_ring.points + 1);
    const gpu::Pixels& px = drawn->pixels;
    // its dashes on the ground on both sides of the cut, on across it (the twin's stay the renders' px along the
    // screen: G2 leaves them for this line)
    check_dashes(*drawn, *ground, long_ring);
    // and nothing beyond the twin's stroke: every pixel drawn within its half width and a pixel's reach of the path
    const double reach = (drawn->width / 2) + 1.5;
    std::size_t beyond = 0;
    std::size_t changed = 0;
    for (std::uint32_t y = 0; y < px.height; ++y) {
        for (std::uint32_t x = 0; x < px.width; ++x) {
            if (!differs(px, ground->pixels, x, y, 0)) continue;
            ++changed;
            if (distance_to(drawn->twin, x + 0.5, y + 0.5, reach + 1) > reach) ++beyond;
        }
    }
    MESSAGE(std::format("{} pixels drawn, {} beyond the twin's stroke", changed, beyond));
    CHECK(changed > 0);
    CHECK(beyond == 0);
}

TEST_CASE("ground: a park's edge of 1,001 points drawn in runs of 97 segments gives the same bytes as drawn whole") {
    const Ring ring{.points = 1'000, .radius = 40.0};
    const std::string path = park_window(ring, "park-edge-cut");
    ATLAS_REQUIRE(!path.empty());
    ATLAS_REQUIRE(edge_points(path) == ring.points + 1);
    auto session = test::open_session();
    if (!session) return;
    // the app's map, 350 m straight down over the middle: the whole ring on the frame (a CSS px a segment), its ten
    // cuts with it
    style::CameraState camera = test::s1_camera(middle()[0], middle()[1], 0.0, 0.0, 350.0);
    camera.flags &= static_cast<std::uint32_t>(~style::camera_flag::engine_mode);
    const auto whole = draw_edge(*session, path, camera, true, passes::run_segments_most);
    ATLAS_REQUIRE(whole.has_value(), "the frame draws");
    const auto cut = draw_edge(*session, path, camera, true, 97);
    ATLAS_REQUIRE(cut.has_value(), "the frame in pieces draws");
    for (const std::string& m : cut->messages) CHECK_MESSAGE(false, m);
    CHECK(whole->runs == 1);
    CHECK(cut->runs == passes::line_pieces(ring.points, 97).size());
    CHECK(cut->runs == 11);
    CHECK(whole->packed.format == cut->packed.format);
    CHECK(whole->packed.words == cut->packed.words);
    // the edge is on the frame
    const auto ground = draw_edge(*session, path, without_lines(camera), true, passes::run_segments_most);
    ATLAS_REQUIRE(ground.has_value(), "the frame without the lines draws");
    CHECK(whole->pixels != ground->pixels);
}

namespace {

/// Two frames of the window of a park with edge `ring` (`name`'s folder) in the app's map, at `cameras` (engine mode
/// off), each with its frame without the lines: both the twin's one subpath of all the ring's points, the validation
/// layer silent, the ring in one run; empty where they do not draw.
struct TwoFrames {
    std::array<EdgeDraw, 2> drawn;
    std::array<EdgeDraw, 2> ground;
};

[[nodiscard]] std::optional<TwoFrames> two_frames(const test::Session& session, const Ring& ring,
                                                  const std::string& name,
                                                  const std::array<style::CameraState, 2>& cameras) {
    const std::string path = park_window(ring, name);
    ATLAS_REQUIRE_OR_RETURN(std::nullopt, !path.empty());
    ATLAS_REQUIRE_OR_RETURN(std::nullopt, edge_points(path) == ring.points + 1);
    TwoFrames out;
    for (std::size_t i = 0; i < 2; ++i) {
        style::CameraState camera = cameras.at(i);
        camera.flags &= static_cast<std::uint32_t>(~style::camera_flag::engine_mode);
        auto drawn = draw_edge(session, path, camera, true, passes::run_segments_most);
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, drawn.has_value(), "the frame draws");
        auto ground = draw_edge(session, path, without_lines(camera), true, passes::run_segments_most);
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, ground.has_value(), "the frame without the lines draws");
        for (const std::string& m : drawn->messages) CHECK_MESSAGE(false, m);
        CHECK(drawn->runs == 1);
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, drawn->twin.size() == 1);
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, drawn->twin.front().size() == ring.points + 1);
        out.drawn.at(i) = std::move(*drawn);
        out.ground.at(i) = std::move(*ground);
    }
    return out;
}

const Ring small_ring{.points = 1'000, .radius = 40.0};

} // namespace

TEST_CASE("ground: in the app's map a park's edge's dashes keep their places on the ground as the camera nears") {
    auto session = test::open_session();
    if (!session) return;
    // straight down over the middle from 420 m and from 300 m: the whole ring on the frame, a CSS px some 0.30 m and
    // 0.21 m at the target, one step's (0.25 m: dashes of 1.75 m, a period of 3 m). Along the screen (before G2) the
    // dashes counted 7 CSS px on and 5 off from the ring's first point, and moved along it as the camera came nearer
    const auto frames = two_frames(*session, small_ring, "park-edge-nearer",
                                   {test::s1_camera(middle()[0], middle()[1], 0.0, 0.0, 420.0),
                                    test::s1_camera(middle()[0], middle()[1], 0.0, 0.0, 300.0)});
    ATLAS_REQUIRE(frames.has_value());
    const std::array<EdgeDraw, 2>& d = frames->drawn;
    INFO(std::format("a CSS px {:.4f} m and {:.4f} m at the target", d[0].metres_per_px, d[1].metres_per_px));
    ATLAS_REQUIRE(d[0].dash == d[1].dash, "one step");
    CHECK(d[0].dash == std::array<double, 2>{1.75, 3.0});
    const Alike a = alike(d[0], frames->ground[0], d[1], frames->ground[1], small_ring);
    MESSAGE(std::format("{} places firm in both frames, {} marked otherwise", a.compared, a.differ));
    CHECK(a.compared > 1000);
    CHECK(a.differ * 100 <= a.compared);
}

TEST_CASE("ground: in the app's map a park's edge's dashes keep their places on the ground as the pitched map pans") {
    auto session = test::open_session();
    if (!session) return;
    // looking north at 45° from 350 m, over the middle and 10 m north of it: the whole ring ahead of the near plane
    // and on the frame, one step (the camera's distance the same). Along the screen (before G2) the dashes counted CSS
    // px from the ring's first point, more of them as the camera came nearer, and moved along it the more the farther
    const double north = middle()[0] + (10.0 / kz);
    const auto frames = two_frames(*session, small_ring, "park-edge-pan",
                                   {test::s1_camera(middle()[0], middle()[1], 0.0, 45.0, 350.0),
                                    test::s1_camera(north, middle()[1], 0.0, 45.0, 350.0)});
    ATLAS_REQUIRE(frames.has_value());
    const std::array<EdgeDraw, 2>& d = frames->drawn;
    ATLAS_REQUIRE(d[0].dash[0] > 0, "the frame dashes the park's edge");
    ATLAS_REQUIRE(d[0].dash == d[1].dash, "one step");
    const Alike a = alike(d[0], frames->ground[0], d[1], frames->ground[1], small_ring);
    MESSAGE(std::format("{} places firm in both frames, {} marked otherwise", a.compared, a.differ));
    CHECK(a.compared > 1000);
    CHECK(a.differ * 100 <= a.compared);
}

TEST_CASE("ground: in the app's map a park's edge cut by the near plane gives the same bytes in runs of 2 segments") {
    // four points 200 m about the middle, east, north, west and south, then east again: in runs of 2 segments, its
    // pieces are its segments 0 and 1, its segment 2 (from point 1) and its segment 3 (from point 2)
    const Ring diamond{.points = 4, .radius = 200.0};
    const std::string path = park_window(diamond, "park-edge-near");
    ATLAS_REQUIRE(!path.empty());
    ATLAS_REQUIRE(edge_points(path) == diamond.points + 1);
    const std::vector<passes::LinePiece> pieces = passes::line_pieces(diamond.points, 2);
    ATLAS_REQUIRE(pieces.size() == 3);
    ATLAS_REQUIRE(pieces[1].from + pieces[1].first == 2 && pieces[1].segments == 1);
    auto session = test::open_session();
    if (!session) return;
    // looking down segment 2 (west to south, a bearing of 135°) at 60° from 60 m, at the point 60 % along it: its
    // start lies behind the near plane, its end ahead (off the frame's top), and the frame shows it alone. The app's
    // map draws it from the near plane on, its place there read from its start's entry in the table: in pieces, its
    // piece's slice of the line's one table, whose bytes are the same only where the slice holds the whole table's
    // entry for that start (one cut short gives another point's). The bytes compare the code with itself: that the
    // place is the ground's is the pitched case's
    const std::array<double, 2> w = diamond.at(2);
    const std::array<double, 2> s = diamond.at(3);
    style::CameraState camera =
        test::s1_camera(w[0] + (0.6 * (s[0] - w[0])), w[1] + (0.6 * (s[1] - w[1])), 135.0, 60.0, 60.0);
    camera.flags &= static_cast<std::uint32_t>(~style::camera_flag::engine_mode);
    const auto whole = draw_edge(*session, path, camera, true, passes::run_segments_most);
    ATLAS_REQUIRE(whole.has_value(), "the frame draws");
    const auto cut = draw_edge(*session, path, camera, true, 2);
    ATLAS_REQUIRE(cut.has_value(), "the frame in pieces draws");
    for (const std::string& m : cut->messages) CHECK_MESSAGE(false, m);
    // the edge: segment 2's start behind the near plane, segment 0's end (the north point), segment 1 behind it whole
    ATLAS_REQUIRE(whole->lines.size() == 1);
    const DrawnLine& edge = whole->lines.front();
    CHECK(edge.kind == geometry::StrokeKind::park);
    CHECK(edge.segments == diamond.points);
    CHECK(edge.free_starts == std::vector<std::uint32_t>{2});
    CHECK(edge.free_ends == std::vector<std::uint32_t>{0});
    CHECK(whole->runs == 1);
    CHECK(cut->runs == pieces.size());
    CHECK(whole->packed.format == cut->packed.format);
    CHECK(whole->packed.words == cut->packed.words);
    // segment 2's dashes are on the frame
    const auto ground = draw_edge(*session, path, without_lines(camera), true, passes::run_segments_most);
    ATLAS_REQUIRE(ground.has_value(), "the frame without the lines draws");
    CHECK(whole->pixels != ground->pixels);
}

TEST_CASE("ground: in the app's map a big road's and a taxiway's lines in metres give the same bytes in runs of 2") {
    const std::string path = lines_window("metres-lines");
    ATLAS_REQUIRE(!path.empty());
    auto session = test::open_session();
    if (!session) return;
    // from near, at 60° from 150 m, the eye 100 m north of the middle point: the ground on the frame from some 66 m
    // ahead of the eye to 333 m, the next point 232 m ahead, the cut between the lines' second and third pieces; from
    // far, at 75° from 300 m, the eye 100 m south of the first point: the lines from some 8 device px wide at the
    // frame's bottom edge to under one far off, the road's to their cut (markings_vk_test's views)
    struct View {
        const char* name;
        style::CameraState camera;
        bool behind; ///< the middle point behind the eye
    };
    const std::array<View, 2> views{
        View{.name = "near", .camera = along_lines(line_lats[2] + (100.0 / kz), 60.0, 150.0), .behind = true},
        View{.name = "far", .camera = along_lines(line_lats[0] - (100.0 / kz), 75.0, 300.0), .behind = false}};
    for (const View& v : views) {
        CAPTURE(v.name);
        const auto whole = draw_edge(*session, path, v.camera, true, passes::run_segments_most);
        ATLAS_REQUIRE(whole.has_value(), "the frame draws");
        const auto cut = draw_edge(*session, path, v.camera, true, 2);
        ATLAS_REQUIRE(cut.has_value(), "the frame in pieces draws");
        for (const std::string& m : cut->messages) CHECK_MESSAGE(false, m);
        // the road's two edge lines and the taxiway's line, of four segments each, in three pieces; from near the near
        // plane cuts the start of their segment 2, their second piece's one segment, and their first piece lies behind
        // it whole
        std::size_t metres = 0;
        std::uint32_t added = 0;
        for (const DrawnLine& l : whole->lines) {
            if (l.segments > 2) added += static_cast<std::uint32_t>(passes::line_pieces(l.segments, 2).size()) - 1;
            if (l.kind != geometry::StrokeKind::edges && l.kind != geometry::StrokeKind::taxi) continue;
            ++metres;
            CHECK(l.segments == 4);
            CHECK(l.free_starts == (v.behind ? std::vector<std::uint32_t>{2} : std::vector<std::uint32_t>{}));
            CHECK(l.free_ends.empty());
        }
        CHECK(metres == 3);
        CHECK(added == 6);
        CHECK(cut->runs - whole->runs == added);
        CHECK(whole->packed.format == cut->packed.format);
        CHECK(whole->packed.words == cut->packed.words);
        // the lines are on the frame
        const auto ground = draw_edge(*session, path, without_lines(v.camera), true, passes::run_segments_most);
        ATLAS_REQUIRE(ground.has_value(), "the frame without the lines draws");
        CHECK(whole->pixels != ground->pixels);
        MESSAGE(std::format("{}: {} runs drawn whole, {} in pieces", v.name, whole->runs, cut->runs));
    }
}

namespace {

/// The park of the corner's windows (tests/load/corner.hpp), in the north-east frame cell's window: its edge's points
/// metres east and north of the cells' corner, its first point again at its end. Its long sides run east-west 20 m
/// and 80 m north of it, each bent 10 m toward the other at a vertex (760 m and 900 m east), which simplifying the
/// way keeps.
constexpr std::array<std::array<double, 2>, 7> corner_park{
    {{60.0, 20.0}, {760.0, 30.0}, {1420.0, 20.0}, {1420.0, 80.0}, {900.0, 70.0}, {60.0, 80.0}, {60.0, 20.0}}};

/// A frame of the corner's park: its pixels in RGBA8, its edge as the frame placed it (none where the lines are left
/// out), the blend of frames' weight, the validation layer's messages.
struct CornerDraw {
    gpu::Pixels pixels;
    PlacedEdge edge;
    double weight = 0;
    std::vector<std::string> messages;
};

/// The corner's windows (`made`) drawn by the ground alone at `camera` (in the app's map), the south-east one named,
/// whose frame cell's frame is then drawn (the park's tile at that frame's scale along x), until every tile is built
/// and faded in: that frame; then the north-east one named, the frame drawn its cell's, the change blended over
/// view::frame_blend_seconds, and a frame at each of `blend`'s weights of the blend. Empty where they do not draw.
[[nodiscard]] std::vector<CornerDraw> corner_frames(const test::Session& session, const test::CornerWindows& made,
                                                    const style::CameraState& camera, std::span<const double> blend) {
    const gpu::Device& device = *session.device;
    auto cache = gpu::PipelineCache::open(device.handle(), device.facts(), {}, 0, false);
    if (!cache) return {};
    constexpr std::array<std::string_view, 3> ground_only{"composite", "frosted", "ground"};
    std::vector<std::unique_ptr<frame::Pass>> passes = frame::make_passes(ground_only);
    passes::Ground* g = test::ground_of(passes);
    if (g == nullptr) return {};
    auto builder =
        frame::FrameBuilder::create(device, *cache, std::move(passes), {.steps = 0, .grain = false, .grounded = true});
    if (!builder) return {};
    double now = 0;
    auto world = scene::World::create(device, (*builder)->passes(),
                                      {.workers = 3, .sun = {.enabled = false}, .clock = [&now] { return now; }});
    if (!world) return {};
    for (const auto& [id, file] : made.windows) {
        if (!(*world)->store().add({.id = id, .kind = tiles::PackKind::window, .path = file.string()})) return {};
    }
    auto output = gpu::Offscreen::create(device, {.width = camera.width_px, .height = camera.height_px}, 2);
    if (!output) return {};
    const gpu::Configuration config{.config = gpu::FrameConfig::c,
                                    .route = gpu::Route::renderpass,
                                    .form = gpu::FrameForm::composite,
                                    .target = gpu::CompositeTarget::resolve};
    auto renderer = gpu::Renderer::create(device, **output, **builder, config);
    if (!renderer) return {};
    // sunny without the clouds' shadows, which move with the clock, or the haze
    style::ThemeBlock theme = test::sunny();
    theme.flags &= ~style::theme_flag::cloud_shadows;
    theme.cloud_shadows = 0;
    theme.haze_max = 0;
    const auto draw = [&] {
        (*builder)->set_inputs(
            {.camera = camera, .theme = theme, .seconds = now, .mode = frame::Mode::structural, .scene = world->get()});
        if (!(*renderer)->draw(0)) return false;
        (*renderer)->drain();
        (*world)->residency().wait_idle();
        return true;
    };
    const auto settled = [&] {
        const scene::Cover& cover = *(*world)->cover();
        return cover.missing() == 0 && !cover.tiles().empty() &&
               std::ranges::all_of(cover.tiles(), [](const scene::CoverTile& t) { return t.fade >= 1.0F; });
    };
    // the frame just drawn, the park's edge as it placed it
    const auto capture = [&]() -> std::optional<CornerDraw> {
        auto packed = (*output)->read_packed((*output)->latest());
        if (!packed) return std::nullopt;
        CornerDraw d;
        d.pixels = gpu::to_rgba8(*packed);
        const frame::FrameState& state = (*builder)->state();
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, state.view.has_value());
        if ((camera.parts & style::camera_part::ground_lines) == 0) {
            std::optional<PlacedEdge> edge = placed_park(g->decided(), *state.view);
            ATLAS_REQUIRE_OR_RETURN(std::nullopt, edge.has_value() && edge->whole,
                                    "the park's edge drawn once, ahead of the near plane");
            ATLAS_REQUIRE_OR_RETURN(std::nullopt, edge->points.size() == corner_park.size(), "the park's edge whole");
            d.edge = std::move(*edge);
        }
        d.weight = (*world)->frames().weight(now);
        d.messages = session.take_messages();
        return d;
    };
    std::vector<CornerDraw> out;
    (*world)->set_active(made.windows.back().first);
    bool ready = false;
    for (int f = 0; f < 61 && !ready; ++f) {
        now = static_cast<double>(f) * 0.25;
        if (!draw()) return {};
        ready = f > 4 && settled();
    }
    ATLAS_REQUIRE_OR_RETURN({}, ready, "the south-east cell's frame drawn, every tile faded in");
    now += 1.0;
    if (!draw()) return {};
    auto first = capture();
    if (!first) return {};
    out.push_back(std::move(*first));
    if (blend.empty()) return out;
    // the north-east window named: once its tiles in view are there, its cell's frame is drawn, blended from now on
    (*world)->set_active(made.windows.at(1).first);
    double changed = -1.0;
    for (int f = 0; f < 120 && changed < 0; ++f) {
        now += 0.016;
        if (!draw()) return {};
        const double w = (*world)->frames().weight(now);
        if (w < 1.0) changed = now - (w * view::frame_blend_seconds);
    }
    ATLAS_REQUIRE_OR_RETURN({}, changed >= 0, "the frame drawn changes to the north-east cell's");
    for (const double w : blend) {
        now = changed + (w * view::frame_blend_seconds);
        if (!draw()) return {};
        ATLAS_REQUIRE_OR_RETURN({}, settled(), "every tile still faded in through the blend");
        auto d = capture();
        if (!d) return {};
        out.push_back(std::move(*d));
    }
    renderer->reset();
    return out;
}

/// How a frame of the corner's park (`drawn`; `ground`, the same frame without the lines) agrees with the dashes the
/// ground has. Every 0.25 CSS px (`density` device px a CSS px) along its edge as the frame places it: the frame's mark
/// there (mark_at), and the ground's, its metres from the edge's first point in a dash or a gap of the period. Each
/// is taken where it is firm: the frame's where every mark within 3 device px of it along the edge is the same (the
/// vertex stage snaps the points at rest, under 1.9 device px), the ground's 3 device px or more from a dash's end.
/// How many places both mark firmly, and how many of those they mark otherwise.
[[nodiscard]] Alike against_ground(const CornerDraw& drawn, const CornerDraw& ground, double density) {
    const PlacedEdge& e = drawn.edge;
    std::vector<std::array<double, 2>> at;
    std::vector<int> frame;
    std::vector<int> wanted;
    for (std::size_t k = 0; k + 1 < e.path.size(); ++k) {
        const std::array<double, 2>& a = e.path[k];
        const std::array<double, 2>& b = e.path[k + 1];
        const double px = pm::hypot(b[0] - a[0], b[1] - a[1]);
        const double metres = e.metres[k + 1] - e.metres[k];
        if (!(px > 0) || !(metres > 0)) continue;
        const auto marks = static_cast<std::int64_t>(std::ceil(px / (0.25 * density)));
        for (std::int64_t i = 0; i < marks; ++i) {
            const double f = static_cast<double>(i) / static_cast<double>(marks);
            const std::array<double, 2> p{a[0] + ((b[0] - a[0]) * f), a[1] + ((b[1] - a[1]) * f)};
            if (p[0] < 4 || p[1] < 4 || p[0] > drawn.pixels.width - 4.0 || p[1] > drawn.pixels.height - 4.0) continue;
            const double phase = std::fmod(e.metres[k] + (f * metres), e.dash[1]);
            const double end = std::min({phase, std::abs(phase - e.dash[0]), e.dash[1] - phase});
            at.push_back(p);
            frame.push_back(mark_at(drawn.pixels, ground.pixels, p));
            wanted.push_back(end * px / metres < 3.0 ? -1 : (phase < e.dash[0] ? 1 : 0));
        }
    }
    const auto near = [&](std::size_t i, std::size_t j) {
        return pm::hypot(at[i][0] - at[j][0], at[i][1] - at[j][1]) <= 3.0;
    };
    Alike out;
    for (std::size_t i = 0; i < at.size(); ++i) {
        if (frame[i] < 0 || wanted[i] < 0) continue;
        bool firm = true;
        for (std::size_t j = i; firm && j > 0 && near(i, j - 1); --j) firm = frame[j - 1] == frame[i];
        for (std::size_t j = i + 1; firm && j < at.size() && near(i, j); ++j) firm = frame[j] == frame[i];
        if (!firm) continue;
        ++out.compared;
        if (frame[i] != wanted[i] && ++out.differ <= 10) {
            MESSAGE(std::format("at ({:.1f}, {:.1f}): the frame {}, the ground {}", at[i][0], at[i][1],
                                frame[i] == 1 ? "draws" : "leaves it", wanted[i] == 1 ? "a dash" : "a gap"));
        }
    }
    return out;
}

} // namespace

TEST_CASE("ground: a park's edge drawn at another frame's scale along x, and through a blend of frames, keeps its "
          "dashes on the ground") {
    // The park in the north-east window of four around a corner of frame cells (tests/load/corner.hpp), its long sides
    // east-west. Named, the south-east window's cell's frame is drawn, and the park's tile at its scale along x, that
    // frame's kx over its own (about 1.005: the cells' latitudes differ); then the north-east one named, the change
    // blends over 300 ms, every tile's scale easing to its own frame's (view::Frames::place). Along a segment stroke_vs
    // took the metres on from its start's place in the camera's space, where x is scaled: at each vertex the dashes
    // jumped by the scale's excess times the segment's length (some 3 m at the vertex 700 m along, half a period), and
    // during the blend they slid along the ground. Every frame's firm marks are the ground's own pattern.
    const auto made = test::corner_windows(
        std::filesystem::path(ATLAS_TEST_SCRATCH) / "park-edge-corner",
        [](std::size_t window, std::int64_t& id, const test::CornerWindows& c) -> std::string {
            if (window != 1) return {};
            return test::made_way(id, R"("boundary":"national_park","name":"Ring")", corner_park, c);
        });
    ATLAS_REQUIRE(made.has_value(), made.error());
    const test::CornerWindows& m = *made;
    const double scale = load::frame_of(m.places.back()).kx / load::frame_of(m.places.at(1)).kx;
    ATLAS_REQUIRE(std::abs(scale - 1.0) > 0.003, std::format("the frames' scale {:.5f}", scale));
    auto session = test::open_session();
    if (!session) return;
    // straight down from 700 m, the target a metre south of the corner and 760 m east of it (the south-east window's),
    // turned to the east: the edge's long sides along the frame's height from some 520 m to 980 m east, both vertices
    // on it; a CSS px some 0.5 m at the target, one step's (0.5 m: dashes of 3.5 m, a period of 6 m)
    const std::array<double, 2> target = m.at(760.0, -1.0);
    style::CameraState camera = test::s1_camera(target[0], target[1], 90.0, 0.0, 700.0);
    camera.flags &= static_cast<std::uint32_t>(~style::camera_flag::engine_mode);
    constexpr std::array<double, 2> blend{0.2, 0.6};
    const std::vector<CornerDraw> drawn = corner_frames(*session, m, camera, blend);
    ATLAS_REQUIRE(drawn.size() == 1 + blend.size(), "the frames draw");
    const std::vector<CornerDraw> ground = corner_frames(*session, m, without_lines(camera), blend);
    ATLAS_REQUIRE(ground.size() == 1 + blend.size(), "the frames without the lines draw");
    for (std::size_t i = 0; i < drawn.size(); ++i) {
        const CornerDraw& d = drawn[i];
        const double wanted = i == 0 ? scale : scale + ((1.0 - scale) * blend.at(i - 1));
        CAPTURE(i);
        for (const std::string& message : d.messages) CHECK_MESSAGE(false, message);
        CHECK(d.edge.dash == std::array<double, 2>{3.5, 6.0});
        CHECK(std::abs(d.weight - (i == 0 ? 1.0 : blend.at(i - 1))) < 1e-9);
        CHECK(std::abs(ground[i].weight - d.weight) < 1e-9);
        CHECK(std::abs(static_cast<double>(d.edge.place.scale.x) - wanted) < 1e-6);
        // both vertices on the frame
        std::size_t vertices = 0;
        for (std::size_t k = 1; k + 1 < d.edge.path.size(); ++k) {
            const std::array<double, 2>& p = d.edge.path[k];
            if (p[0] > 8 && p[1] > 8 && p[0] < d.pixels.width - 8.0 && p[1] < d.pixels.height - 8.0) ++vertices;
        }
        CHECK(vertices == 2);
        const Alike a = against_ground(d, ground[i], camera.density);
        MESSAGE(std::format("frame {} (the tile's scale along x {:.5f}, the blend's weight {:.2f}): {} places firm, {} "
                            "marked otherwise than the ground",
                            i, d.edge.place.scale.x, d.weight, a.compared, a.differ));
        CHECK(a.compared > 1000);
        CHECK(a.differ * 100 <= a.compared);
    }
}

namespace {

/// The window of a park whose edge's points lie `points` (metres east and north of the tile's middle; its first point
/// again at its end), its pack written to the tests' scratch folder (`name`'s folder).
[[nodiscard]] std::string park_window_of(std::span<const std::array<double, 2>> points, const std::string& name) {
    std::string data =
        R"({"version": 0.6, "osm3s": {"timestamp_osm_base": "2026-10-22T18:00:00Z"}, "elements": [)"
        R"({"type": "way", "id": 70, "tags": {"boundary": "national_park", "name": "Side"}, "geometry": [)";
    const std::array<double, 2> m = middle();
    for (std::size_t i = 0; i < points.size(); ++i) {
        data += std::format(R"({}{{"lat": {:.7f}, "lon": {:.7f}}})", i == 0 ? "" : ", ", m[0] + (points[i][1] / kz),
                            m[1] + (points[i][0] / kx()));
    }
    data += "]}]}";
    return write_window(data, name);
}

/// A row of the frame across segment `k` of the park's edge: where its ground point, every 0.25 m along it, first
/// falls on the row; the row's ink there (over the 13 device px about it, the sum of each one's greatest difference
/// in a channel from the frame without the lines); the period's span there (CSS px, between the points half a period
/// before and after it along the segment); and its share of the segment.
struct RowInk {
    std::int64_t row = 0;
    double ink = 0;
    double period = 0;
    double along = 0;
};

[[nodiscard]] std::vector<RowInk> rows_along(const EdgeDraw& drawn, const EdgeDraw& ground, std::size_t k) {
    std::vector<RowInk> out;
    ATLAS_REQUIRE_OR_RETURN(out, drawn.park.has_value() && k + 1 < drawn.park->points.size());
    const PlacedEdge& e = *drawn.park;
    const geometry::P2 a = e.points[k];
    const geometry::P2 b = e.points[k + 1];
    const double metres = pm::hypot(b.x - a.x, b.z - a.z);
    const auto point = [&](double along) {
        const double f = along / metres;
        return e.at(a.x + ((b.x - a.x) * f), a.z + ((b.z - a.z) * f));
    };
    const double half = e.dash[1] / 2;
    const gpu::Pixels& px = drawn.pixels;
    std::int64_t last = -1;
    for (int step = 0; (2.0 * half) + (0.25 * step) < metres; ++step) {
        const double m = half + (0.25 * step);
        const std::optional<std::array<double, 2>> p = point(m);
        if (!p) continue;
        const auto row = static_cast<std::int64_t>(std::floor((*p)[1]));
        if (row == last) continue;
        last = row;
        const auto x0 = static_cast<std::int64_t>(std::lround((*p)[0]));
        if (row < 4 || row + 4 >= static_cast<std::int64_t>(px.height) || x0 < 10 ||
            x0 + 10 >= static_cast<std::int64_t>(px.width)) {
            continue;
        }
        const std::optional<std::array<double, 2>> before = point(m - half);
        const std::optional<std::array<double, 2>> after = point(m + half);
        if (!before || !after) continue;
        double ink = 0;
        for (std::int64_t x = x0 - 6; x <= x0 + 6; ++x) {
            const std::size_t i = 4 * ((static_cast<std::size_t>(row) * px.width) + static_cast<std::size_t>(x));
            int most = 0;
            for (std::size_t c = 0; c < 3; ++c) {
                most = std::max(
                    most, std::abs(static_cast<int>(px.rgba[i + c]) - static_cast<int>(ground.pixels.rgba[i + c])));
            }
            ink += most;
        }
        out.push_back({.row = row,
                       .ink = ink,
                       .period = pm::hypot((*after)[0] - (*before)[0], (*after)[1] - (*before)[1]) / drawn.density,
                       .along = m / metres});
    }
    return out;
}

} // namespace

TEST_CASE("ground: in the app's map a park's edge running to the horizon is drawn at its dashes' mean where a period "
          "spans under 2 px, alike as the map pans") {
    // A park 1,300 m north-south and 300 m east-west about the window's middle, seen from 300 m at 75° looking north
    // along its east side (a segment 1,300 m long), the eye's ground 10 m inside its south end, 78 m below it: a CSS px
    // some 0.21 m at the target, one step's (0.25 m: dashes of 1.75 m, a period of 3 m). A period spans 4 CSS px some
    // 285 m deep and 2 some 405 m deep; the side runs on to 1,290 m. Sampled there the pattern aliased: rows of the
    // side drawn whole or not at all, others as the map panned a pixel (the crawl the user's note was about). Each row
    // where a period spans under 1.8 CSS px now draws the mean: the far rows' ink within 15% of the near rows' average
    // (a period of 4.5 to 9 CSS px, as far from the frame's middle as they, under the same vignette: the pattern's own
    // mean, 7/12 of a dash's ink), each within 25% of their average, and the same a device px of pan north on (0.08
    // m), within 15% of it
    const std::array<std::array<double, 2>, 5> sides{
        {{0.0, -650.0}, {0.0, 650.0}, {-300.0, 650.0}, {-300.0, -650.0}, {0.0, -650.0}}};
    const std::string path = park_window_of(sides, "park-edge-horizon");
    ATLAS_REQUIRE(!path.empty());
    auto session = test::open_session();
    if (!session) return;
    const auto looking_north = [](double north) {
        style::CameraState c = test::s1_camera(middle()[0] + (north / kz), middle()[1], 0.0, 75.0, 300.0);
        c.flags &= static_cast<std::uint32_t>(~style::camera_flag::engine_mode);
        return c;
    };
    const double target = -640.0 + (300.0 * pm::sin(pm::radians(75.0)));
    const style::CameraState first = looking_north(target);
    const auto a = draw_edge(*session, path, first, true, passes::run_segments_most);
    ATLAS_REQUIRE(a.has_value(), "the frame draws");
    const auto a_ground = draw_edge(*session, path, without_lines(first), true, passes::run_segments_most);
    ATLAS_REQUIRE(a_ground.has_value(), "the frame without the lines draws");
    for (const std::string& m : a->messages) CHECK_MESSAGE(false, m);
    CHECK(a->dash == std::array<double, 2>{1.75, 3.0});
    ATLAS_REQUIRE(a->park.has_value(), "the park's edge ahead of the near plane");
    // the east side: the edge's one segment over 1,000 m long whose ends lie farthest east
    const std::vector<geometry::P2>& p = a->park->points;
    std::size_t east = p.size();
    for (std::size_t k = 0; k + 1 < p.size(); ++k) {
        if (pm::hypot(p[k + 1].x - p[k].x, p[k + 1].z - p[k].z) < 1000.0) continue;
        if (east == p.size() || p[k].x + p[k + 1].x > p[east].x + p[east + 1].x) east = k;
    }
    ATLAS_REQUIRE(east < p.size(), "the east side");
    const auto split = [](const std::vector<RowInk>& rows) {
        std::array<std::vector<RowInk>, 2> out; // near, far
        for (const RowInk& r : rows) {
            if (r.period >= 4.5 && r.period <= 9.0) out[0].push_back(r);
            if (r.period < 1.8 && r.along < 0.9) out[1].push_back(r);
        }
        return out;
    };
    const auto mean = [](const std::vector<RowInk>& rows) {
        double sum = 0;
        for (const RowInk& r : rows) sum += r.ink;
        return rows.empty() ? 0.0 : sum / static_cast<double>(rows.size());
    };
    const std::array<std::vector<RowInk>, 2> rows = split(rows_along(*a, *a_ground, east));
    ATLAS_REQUIRE(rows[0].size() >= 100, std::format("{} near rows", rows[0].size()));
    ATLAS_REQUIRE(rows[1].size() >= 100, std::format("{} far rows", rows[1].size()));
    const double near = mean(rows[0]);
    const double far = mean(rows[1]);
    MESSAGE(std::format("{} near rows' ink {:.1f} on average, {} far rows' {:.1f}", rows[0].size(), near,
                        rows[1].size(), far));
    ATLAS_REQUIRE(near > 0, "the side drawn near");
    CHECK(std::abs((far / near) - 1.0) <= 0.15);
    std::size_t uneven = 0;
    for (const RowInk& r : rows[1]) {
        if (std::abs(r.ink - far) > 0.25 * far && ++uneven <= 10) {
            MESSAGE(std::format("row {} ({:.2f} CSS px a period): ink {:.1f}", r.row, r.period, r.ink));
        }
    }
    CHECK(uneven == 0);
    // a device px of pan north
    const style::CameraState second = looking_north(target + (a->metres_per_px / a->density));
    const auto b = draw_edge(*session, path, second, true, passes::run_segments_most);
    ATLAS_REQUIRE(b.has_value(), "the panned frame draws");
    const auto b_ground = draw_edge(*session, path, without_lines(second), true, passes::run_segments_most);
    ATLAS_REQUIRE(b_ground.has_value(), "the panned frame without the lines draws");
    ATLAS_REQUIRE(b->park.has_value() && b->park->points.size() == p.size());
    const std::array<std::vector<RowInk>, 2> panned = split(rows_along(*b, *b_ground, east));
    std::size_t compared = 0;
    std::size_t moved = 0;
    for (const RowInk& r : rows[1]) {
        const auto same = std::ranges::find_if(panned[1], [&](const RowInk& q) { return q.row == r.row; });
        if (same == panned[1].end()) continue;
        ++compared;
        if (std::abs(same->ink - r.ink) > 0.15 * far && ++moved <= 10) {
            MESSAGE(std::format("row {}: ink {:.1f}, panned {:.1f}", r.row, r.ink, same->ink));
        }
    }
    MESSAGE(std::format("{} far rows in both frames, {} of them otherwise", compared, moved));
    CHECK(compared >= 100);
    CHECK(moved == 0);
}

namespace {

/// The frame's ink (the greatest difference in a channel from the frame without the lines) every 0.25 CSS px along
/// the park's edge as the frame placed it, by the two patterns the ground has there: the finer (EdgeDraw::dash) and
/// the doubled (twice its dash in twice its period, counted from the same first point), each place 3 device px or more
/// from either one's dash's ends; [0] in neither's dash, [1] in the finer's alone, [2] in the doubled's alone, [3] in
/// both.
[[nodiscard]] std::array<std::vector<double>, 4> inks_by_pattern(const EdgeDraw& drawn, const EdgeDraw& ground) {
    std::array<std::vector<double>, 4> out;
    ATLAS_REQUIRE_OR_RETURN(out, drawn.park.has_value() && drawn.park->whole);
    const PlacedEdge& e = *drawn.park;
    const gpu::Pixels& px = drawn.pixels;
    for (std::size_t k = 0; k + 1 < e.path.size(); ++k) {
        const std::array<double, 2>& a = e.path[k];
        const std::array<double, 2>& b = e.path[k + 1];
        const double span = pm::hypot(b[0] - a[0], b[1] - a[1]);
        const double metres = e.metres[k + 1] - e.metres[k];
        if (!(span > 0) || !(metres > 0)) continue;
        const auto marks = static_cast<std::int64_t>(std::ceil(span / (0.25 * drawn.density)));
        for (std::int64_t i = 0; i < marks; ++i) {
            const double f = static_cast<double>(i) / static_cast<double>(marks);
            const std::array<double, 2> p{a[0] + ((b[0] - a[0]) * f), a[1] + ((b[1] - a[1]) * f)};
            if (p[0] < 4 || p[1] < 4 || p[0] > px.width - 4.0 || p[1] > px.height - 4.0) continue;
            const double along = e.metres[k] + (f * metres);
            const double fine = std::fmod(along, e.dash[1]);
            const double wide = std::fmod(along, 2.0 * e.dash[1]);
            const double end = std::min({fine, std::abs(fine - e.dash[0]), e.dash[1] - fine, wide,
                                         std::abs(wide - (2.0 * e.dash[0])), (2.0 * e.dash[1]) - wide});
            if (end * span / metres < 3.0) continue;
            const auto x = static_cast<std::uint32_t>(p[0]);
            const auto y = static_cast<std::uint32_t>(p[1]);
            const std::size_t at = 4 * ((static_cast<std::size_t>(y) * px.width) + x);
            int most = 0;
            for (std::size_t c = 0; c < 3; ++c) {
                most = std::max(
                    most, std::abs(static_cast<int>(px.rgba[at + c]) - static_cast<int>(ground.pixels.rgba[at + c])));
            }
            out.at((fine < e.dash[0] ? 1U : 0U) + (wide < 2.0 * e.dash[0] ? 2U : 0U)).push_back(most);
        }
    }
    return out;
}

} // namespace

TEST_CASE("ground: in the app's map a park's edge at a step's threshold draws both patterns at their shares, and "
          "nothing neither draws") {
    // straight down over the middle at a CSS px 2^-1.5 m at the target (0.354 m: the threshold between the steps 0.25
    // and 0.5), the ring of 1,001 points whole on the frame: the finer pattern (dashes of 1.75 m in 3) and the doubled
    // (3.5 m in 6) each drawn at half (passes::dash_twice). Every dash the finer has alone, and every one the doubled
    // has alone, shows at half the ink of a place in both (within 0.15 of it); where neither has a dash the ground is
    // left as it is, by 2 levels in a channel at most. Before, at the threshold one pattern alone was drawn, the other
    // flipping in at once as the zoom crossed it
    const std::string path = park_window(small_ring, "park-edge-band");
    ATLAS_REQUIRE(!path.empty());
    auto session = test::open_session();
    if (!session) return;
    const double focal = (916.0 / 2.0) / pm::tan(pm::radians(view::field_of_view) / 2.0);
    style::CameraState camera = test::s1_camera(middle()[0], middle()[1], 0.0, 0.0, pm::pow(2.0, -1.5) * focal);
    camera.flags &= static_cast<std::uint32_t>(~style::camera_flag::engine_mode);
    const auto drawn = draw_edge(*session, path, camera, true, passes::run_segments_most);
    ATLAS_REQUIRE(drawn.has_value(), "the frame draws");
    const auto ground = draw_edge(*session, path, without_lines(camera), true, passes::run_segments_most);
    ATLAS_REQUIRE(ground.has_value(), "the frame without the lines draws");
    for (const std::string& m : drawn->messages) CHECK_MESSAGE(false, m);
    CHECK(drawn->metres_per_px == doctest::Approx(pm::pow(2.0, -1.5)));
    CHECK(drawn->dash == std::array<double, 2>{1.75, 3.0});
    CHECK(passes::dash_twice(drawn->metres_per_px) == doctest::Approx(0.5).epsilon(0.01));
    const std::array<std::vector<double>, 4> inks = inks_by_pattern(*drawn, *ground);
    const auto mean = [](const std::vector<double>& v) {
        double sum = 0;
        for (const double x : v) sum += x;
        return v.empty() ? 0.0 : sum / static_cast<double>(v.size());
    };
    MESSAGE(std::format("places: {} in neither's dash, {} in the finer's alone, {} in the doubled's alone, {} in both; "
                        "their mean ink {:.1f}, {:.1f}, {:.1f}, {:.1f}",
                        inks[0].size(), inks[1].size(), inks[2].size(), inks[3].size(), mean(inks[0]), mean(inks[1]),
                        mean(inks[2]), mean(inks[3])));
    for (const std::vector<double>& v : inks) CHECK(v.size() >= 100);
    ATLAS_REQUIRE(mean(inks[3]) > 10, "a place in both patterns' dashes drawn");
    CHECK(std::ranges::count_if(inks[0], [](double x) { return x > 2; }) == 0);
    CHECK(std::abs((mean(inks[1]) / mean(inks[3])) - 0.5) <= 0.15);
    CHECK(std::abs((mean(inks[2]) / mean(inks[3])) - 0.5) <= 0.15);
}

TEST_CASE("ground: in the app's map a park's edge cut by the near plane, seen pitched along it, begins each dash where "
          "the host projects its ground point") {
    // The park of four points (200 m about the middle), looking down its segment 2 (283 m, west to south) at 60° from
    // 70 m at the point 60 % along it (at rest, its points snapped within a tenth of a CSS px): the segment's start
    // behind the near plane, its end ahead off the frame's top. A CSS px some 0.050 m at the target: the step of 0.0625
    // m, dashes of 0.4375 m in 0.75. stroke_vs takes the drawn part's ends back to the ground by their depths, on from
    // point 2's place by the near plane's share of the segment; the fragment takes a point between them to the ground
    // by their ratio. Each dash that begins or ends on the frame where a period spans 6 CSS px or more, the dash and
    // the gap beside that end 8 device px or more: the frame leaves the ground 3 device px before the host's projection
    // of its ground point and draws 3 device px after (the other way at a dash's end). A wrong depth ratio, a place
    // dropped at the near plane or a wrong share moves them along the line (the near plane's case compares the code
    // with itself)
    const Ring diamond{.points = 4, .radius = 200.0};
    const std::string path = park_window(diamond, "park-edge-pitched");
    ATLAS_REQUIRE(!path.empty());
    ATLAS_REQUIRE(edge_points(path) == diamond.points + 1);
    auto session = test::open_session();
    if (!session) return;
    const std::array<double, 2> w = diamond.at(2);
    const std::array<double, 2> s = diamond.at(3);
    style::CameraState camera =
        test::s1_camera(w[0] + (0.6 * (s[0] - w[0])), w[1] + (0.6 * (s[1] - w[1])), 135.0, 60.0, 70.0);
    camera.flags &= static_cast<std::uint32_t>(~style::camera_flag::engine_mode);
    const auto drawn = draw_edge(*session, path, camera, true, passes::run_segments_most);
    ATLAS_REQUIRE(drawn.has_value(), "the frame draws");
    const auto ground = draw_edge(*session, path, without_lines(camera), true, passes::run_segments_most);
    ATLAS_REQUIRE(ground.has_value(), "the frame without the lines draws");
    for (const std::string& m : drawn->messages) CHECK_MESSAGE(false, m);
    CHECK(drawn->dash == std::array<double, 2>{0.4375, 0.75});
    CHECK(passes::dash_twice(drawn->metres_per_px) == 0.0);
    ATLAS_REQUIRE(drawn->park.has_value(), "the park's edge drawn");
    const PlacedEdge& e = *drawn->park;
    // the segment whose start lies behind the near plane, its end ahead
    std::size_t k = e.points.size();
    for (std::size_t i = 0; i + 1 < e.points.size(); ++i) {
        if (!e.at(e.points[i].x, e.points[i].z) && e.at(e.points[i + 1].x, e.points[i + 1].z)) k = i;
    }
    ATLAS_REQUIRE(k + 1 < e.points.size(), "a segment cut by the near plane");
    const geometry::P2 a = e.points[k];
    const geometry::P2 b = e.points[k + 1];
    const double len = pm::hypot(b.x - a.x, b.z - a.z);
    const auto ground_at = [&](double m) {
        const double f = m / len;
        return e.at(a.x + ((b.x - a.x) * f), a.z + ((b.z - a.z) * f));
    };
    const auto apart = [](const std::array<double, 2>& p, const std::array<double, 2>& q) {
        return pm::hypot(q[0] - p[0], q[1] - p[1]);
    };
    const double dash = e.dash[0];
    const double period = e.dash[1];
    const gpu::Pixels& px = drawn->pixels;
    std::size_t checked = 0;
    std::size_t wrong = 0;
    // each dash's start (its place 0 in the pattern) and end (its place `dash`), metres along the segment
    const double start = std::fmod(period - std::fmod(e.metres[k], period), period);
    const auto periods = static_cast<std::int64_t>(std::ceil((len - start) / period));
    for (std::int64_t j = 0; j < periods; ++j) {
        for (const bool begins : {true, false}) {
            const double m = start + (static_cast<double>(j) * period) + (begins ? 0.0 : dash);
            const auto q = ground_at(m);
            const auto behind = ground_at(m - 0.01);
            const auto ahead = ground_at(m + 0.01);
            const auto p0 = ground_at(m - (period / 2));
            const auto p1 = ground_at(m + (period / 2));
            const auto before = ground_at(m - (begins ? period - dash : dash));
            const auto after = ground_at(m + (begins ? dash : period - dash));
            if (!q || !behind || !ahead || !p0 || !p1 || !before || !after) continue;
            if ((*q)[0] < 8 || (*q)[1] < 8 || (*q)[0] > px.width - 8.0 || (*q)[1] > px.height - 8.0) continue;
            if (apart(*p0, *p1) / drawn->density < 6.0 || apart(*before, *q) < 8.0 || apart(*q, *after) < 8.0) continue;
            const double along = apart(*behind, *ahead);
            if (!(along > 0)) continue;
            const std::array<double, 2> u{((*ahead)[0] - (*behind)[0]) / along, ((*ahead)[1] - (*behind)[1]) / along};
            const int back = mark_at(px, ground->pixels, {(*q)[0] - (3 * u[0]), (*q)[1] - (3 * u[1])});
            const int on = mark_at(px, ground->pixels, {(*q)[0] + (3 * u[0]), (*q)[1] + (3 * u[1])});
            ++checked;
            if (back == (begins ? 0 : 1) && on == (begins ? 1 : 0)) continue;
            ++wrong;
            if (wrong <= 10) {
                MESSAGE(std::format("the dash {} {:.3f} m along the segment, at ({:.1f}, {:.1f}): 3 px before it the "
                                    "frame's mark {}, 3 px after {}",
                                    begins ? "beginning" : "ending", m, (*q)[0], (*q)[1], back, on));
            }
        }
    }
    MESSAGE(std::format("{} dashes' ends checked on the frame, {} not where the host projects them", checked, wrong));
    CHECK(checked >= 20);
    CHECK(wrong == 0);
}

#endif
