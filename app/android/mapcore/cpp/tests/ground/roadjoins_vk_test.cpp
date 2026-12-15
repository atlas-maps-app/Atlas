// The app's map's streets where two ways meet (roadjoins; the user, 2 Dec 2026: "streets the roads and paths have gaps
// and are not bounded together like smooth or more (real) roads and train tracks"), on the host's Vulkan: a window
// with two streets 6 m wide that leave one node 60° apart, and a street mapped as two ways that turns 60° where they
// meet, drawn straight down in the app's map. Each way ends square across its last segment, so where two meet the
// outside of the corner lies open (geometry/Ribbons.cpp's ribbon). No sample inside the outer corner within the
// streets' half width of where they meet is the ground's colour; one a metre past that half width, along the corner's
// outer bisector, is, and so is one a metre past each way's free end (nothing reaches past a dead end). And where a
// street turns by so little that the open notch is a few pixels wide, the ground does not show along the notch's sides.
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
#include "scene/Cover.hpp"
#include "scene/World.hpp"
#include "style/CameraState.hpp"
#include "style/Theme.hpp"
#include "tests/base/require.hpp"
#include "tests/gpu/gpu_fixture.hpp"
#include "tests/ground/ground_draw.hpp"
#include "tests/ground/ground_support.hpp"
#include "tests/tiles/support.hpp"
#include "tiles/Grid.hpp"
#include "tiles/Store.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace atlas;

namespace {

namespace geo = atlas::geometry;

/// The window's tile: the Westerkerk's.
const tiles::TileKey window_tile = tiles::tile_of(14, 523'746'000, 48'840'000);

/// The camera's target, between the two meetings: the first 13 m north of it, the second 13 m south.
constexpr double target_lat = 52.3700;
constexpr double target_lon = 4.8850;

/// The point `north` and `east` metres from the target, as Overpass JSON's {"lat", "lon"}.
std::string at(double east, double north) {
    const double lat = target_lat + (north / 110540.0);
    const double lon = target_lon + (east / (111320.0 * pymath::cos(pymath::radians(target_lat))));
    // in degrees to seven places, the frame's grid (load/Cut.cpp's lat and lon): more places leave the window uncut
    return std::format(R"({{"lat": {:.7f}, "lon": {:.7f}}})", lat, lon);
}

/// `metres` along the bearing `degrees` (clockwise from north): east, north.
std::array<double, 2> along(double degrees, double metres) {
    const double r = degrees * std::numbers::pi / 180.0;
    return {metres * pymath::sin(r), metres * pymath::cos(r)};
}

/// The streets' half width, metres.
constexpr double half_width = 3.0;

/// A residential street 6 m wide from `a` to `b` (Overpass JSON).
std::string street(int id, const std::string& a, const std::string& b) {
    return std::format(R"({{"type": "way", "id": {}, "tags": {{"highway": "residential", "width": "6"}}, )"
                       R"("geometry": [{}, {}]}})",
                       id, a, b);
}

/// The window of `ways` (Overpass JSON elements), its pack written to the tests' scratch folder `name`.
[[nodiscard]] std::string window_of(std::string_view name, const std::string& ways) {
    const std::string data =
        R"({"version": 0.6, "osm3s": {"timestamp_osm_base": "2026-12-07T22:00:00Z"}, "elements": [)" + ways + "]}";
    const load::WindowPlace place = load::place_of(window_tile);
    const auto built = load::build_window(std::as_bytes(std::span(data.data(), data.size())), window_tile, place);
    ATLAS_REQUIRE_OR_RETURN(std::string(), built.has_value(), built.error().what);
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / name;
    std::filesystem::create_directories(folder);
    const std::filesystem::path file = folder / "window.atlas";
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(built->pack.data()), // NOLINT: the pack's bytes as chars
              static_cast<std::streamsize>(built->pack.size()));
    return file.string();
}

/// The corners' window: at (0, 13) two streets leave one node 12 m north and 12 m at a bearing of 60°; at (0, -13) one
/// street mapped as two ways comes 12 m from the south and turns 60° there, on 12 m at a bearing of 60°.
[[nodiscard]] std::string corners_window() {
    const std::array<double, 2> v = along(60.0, 12.0);
    return window_of("roadjoins-vk",
                     street(101, at(0, 13), at(0, 25)) + ", " + street(102, at(0, 13), at(v[0], 13 + v[1])) + ", " +
                         street(103, at(0, -25), at(0, -13)) + ", " + street(104, at(0, -13), at(v[0], -13 + v[1])));
}

/// The notches' window: two streets mapped as two ways each, which come 11 m from the south and go on 11 m, the one
/// turning 3.2° at (0, 13), as Weesperstraat does where two of its ways meet, the other 10° at (0, -13). Their square
/// ends leave notches 17 cm and 52 cm wide at the rim.
[[nodiscard]] std::string notches_window() {
    const std::array<double, 2> a = along(3.2, 11.0);
    const std::array<double, 2> b = along(10.0, 11.0);
    return window_of("roadjoins-vk-notches",
                     street(111, at(0, 2), at(0, 13)) + ", " + street(112, at(0, 13), at(a[0], 13 + a[1])) + ", " +
                         street(113, at(0, -24), at(0, -13)) + ", " + street(114, at(0, -13), at(b[0], -13 + b[1])));
}

/// A street's centreline (a street keeps no line): the middles of its ribbon's points and their mirrors.
std::vector<geo::P2> centre_of(const geo::GroundTile& g, const geo::Fill& f) {
    std::vector<geo::P2> out;
    for (std::uint32_t k = 0; k < f.count / 2; ++k) {
        const geo::P2& p = g.points[f.first + k];
        const geo::P2& m = g.points[f.first + f.count - 1 - k];
        out.push_back({.x = (p.x + m.x) / 2, .z = (p.z + m.z) / 2});
    }
    return out;
}

/// What a sample is for.
enum class Want : std::uint8_t {
    corner,   ///< inside a meeting's outer corner, within the half width: the street's
    side,     ///< along a corner's side (a way's square end), to 2 px short of the half width: the street's
    past,     ///< a metre past the half width along the outer bisector: the ground's
    free_end, ///< a metre past a way's free end: the ground's
    street,   ///< a meeting's reference: on a way's centreline 6 m from where they meet
    ground,   ///< its other: 12 m out along the outer bisector
};

struct Sample {
    std::size_t meeting = 0;
    Want want = Want::corner;
    std::array<double, 2> px{}; ///< device px
};

/// The window drawn by the ground alone, straight down from `distance` over the target in the app's map, by day
/// without weather, the streets' pavements alone; the samples of its meetings laid out from the ground's own streets.
std::optional<gpu::Pixels> draw(const test::Session& session, const std::string& path, double distance,
                                std::vector<Sample>& samples, std::size_t& meetings) {
    const gpu::Device& device = *session.device;
    auto cache = gpu::PipelineCache::open(device.handle(), device.facts(), {}, 0, false);
    if (!cache) return std::nullopt;
    constexpr std::array<std::string_view, 3> ground_only{"composite", "frosted", "ground"};
    std::vector<std::unique_ptr<frame::Pass>> passes = frame::make_passes(ground_only);
    passes::Ground* g = test::ground_of(passes);
    if (g == nullptr) return std::nullopt;
    auto builder =
        frame::FrameBuilder::create(device, *cache, std::move(passes), {.steps = 0, .grain = false, .grounded = true});
    if (!builder) return std::nullopt;
    double now = 0;
    auto world = scene::World::create(device, (*builder)->passes(),
                                      {.workers = 3, .sun = {.enabled = false}, .clock = [&now] { return now; }});
    if (!world) return std::nullopt;
    const std::string id = "window/" + load::place_of(window_tile).name;
    if (!(*world)->store().add({.id = id, .kind = tiles::PackKind::window, .path = path})) return std::nullopt;
    style::CameraState camera = test::s1_camera(target_lat, target_lon, 0.0, 0.0, distance);
    camera.flags &= ~style::camera_flag::engine_mode;
    camera.parts = style::camera_part::ground_lines | style::camera_part::setts | style::camera_part::ground_text;
    style::ThemeBlock theme = test::sunny();
    theme.flags &= ~(style::theme_flag::weather | style::theme_flag::water_gradient);
    auto output = gpu::Offscreen::create(device, {.width = camera.width_px, .height = camera.height_px}, 2);
    if (!output) return std::nullopt;
    const gpu::Configuration config{.config = gpu::FrameConfig::c,
                                    .route = gpu::Route::renderpass,
                                    .form = gpu::FrameForm::composite,
                                    .target = gpu::CompositeTarget::resolve};
    (*builder)->set_inputs(
        {.camera = camera, .theme = theme, .seconds = 0, .mode = frame::Mode::structural, .scene = world->get()});
    auto renderer = gpu::Renderer::create(device, **output, **builder, config);
    if (!renderer) return std::nullopt;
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
    CHECK(settled);
    if (!(*renderer)->draw(0)) return std::nullopt;
    (*renderer)->drain();
    auto packed = (*output)->read_packed((*output)->latest());
    if (!packed) return std::nullopt;
    const frame::FrameState& state = (*builder)->state();
    CHECK(state.grounded);
    const auto density = static_cast<double>(state.block.camera.frame.z);
    // the meetings: two streets' ends at one point, each street's ray from it toward its next point
    for (const passes::DrawnTile& t : g->decided().tiles) {
        const view::Camera& cam = *t.cam;
        const geo::GroundTile& tile = *t.ground;
        std::vector<std::vector<geo::P2>> lines;
        double y = 0;
        for (const geo::Fill& f : tile.fills) {
            // the ways (a cap, which the app's map draws with its way where two meet, is no way of its own)
            if (f.kind != geo::FillKind::road || f.shown != geo::Shown::both) continue;
            lines.push_back(centre_of(tile, f));
            y = f.y;
        }
        const auto project = [&](geo::P2 p) -> std::array<double, 2> {
            const view::Vec2 c = cam.pc(cam.cam({p.x, y, p.z}));
            return {c.x * density, c.y * density};
        };
        const auto unit = [](geo::P2 from, geo::P2 to) {
            const double l = pymath::hypot(to.x - from.x, to.z - from.z);
            return geo::P2{.x = (to.x - from.x) / l, .z = (to.z - from.z) / l};
        };
        const auto plus = [](geo::P2 p, geo::P2 u, double s) {
            return geo::P2{.x = p.x + (u.x * s), .z = p.z + (u.z * s)};
        };
        // each way's end and its ray inward; a free end is one no other way's end meets
        struct End {
            geo::P2 p;
            geo::P2 ray;
            std::size_t line = 0;
        };
        std::vector<End> ends;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            const std::vector<geo::P2>& l = lines[i];
            if (l.size() < 2) continue;
            ends.push_back({.p = l.front(), .ray = unit(l.front(), l[1]), .line = i});
            ends.push_back({.p = l.back(), .ray = unit(l.back(), l[l.size() - 2]), .line = i});
        }
        std::vector<bool> met(ends.size(), false);
        for (std::size_t i = 0; i < ends.size(); ++i) {
            for (std::size_t j = i + 1; j < ends.size(); ++j) {
                if (ends[i].line == ends[j].line ||
                    pymath::hypot(ends[i].p.x - ends[j].p.x, ends[i].p.z - ends[j].p.z) > 0.05) {
                    continue;
                }
                met[i] = true;
                met[j] = true;
                const geo::P2 j0 = ends[i].p;
                const geo::P2 a = ends[i].ray;
                const geo::P2 b = ends[j].ray;
                const geo::P2 o = unit({.x = 0, .z = 0}, {.x = -(a.x + b.x), .z = -(a.z + b.z)});
                // the corner's sides: across each way's end, on the outer bisector's side
                const auto side = [&](geo::P2 r) {
                    const geo::P2 s{.x = -r.z, .z = r.x};
                    return (s.x * o.x) + (s.z * o.z) > 0 ? s : geo::P2{.x = r.z, .z = -r.x};
                };
                const double fa = pymath::atan2(side(a).z, side(a).x);
                double turn = pymath::atan2(side(b).z, side(b).x) - fa;
                turn = std::remainder(turn, 2 * std::numbers::pi);
                for (const double f : {0.25, 0.5, 0.75}) {
                    const double phi = fa + (f * turn);
                    for (const double r : {1.0, 1.6, 2.2}) {
                        samples.push_back(
                            {.meeting = meetings,
                             .want = Want::corner,
                             .px = project({.x = j0.x + (r * pymath::cos(phi)), .z = j0.z + (r * pymath::sin(phi))})});
                    }
                }
                const std::array<double, 2> node = project(j0);
                const std::array<double, 2> metre = project(plus(j0, side(a), 1.0));
                const double px_per_m = pymath::hypot(metre[0] - node[0], metre[1] - node[1]);
                const int halves = static_cast<int>(2 * ((half_width * px_per_m) - 2.0));
                for (int k = 1; k <= halves; ++k) {
                    for (const geo::P2& s : {side(a), side(b)}) {
                        samples.push_back(
                            {.meeting = meetings, .want = Want::side, .px = project(plus(j0, s, 0.5 * k / px_per_m))});
                    }
                }
                samples.push_back({.meeting = meetings, .want = Want::past, .px = project(plus(j0, o, 4.0))});
                samples.push_back({.meeting = meetings, .want = Want::street, .px = project(plus(j0, a, 6.0))});
                samples.push_back({.meeting = meetings, .want = Want::ground, .px = project(plus(j0, o, 12.0))});
                ++meetings;
            }
        }
        for (std::size_t i = 0; i < ends.size(); ++i) {
            if (met[i]) continue;
            samples.push_back(
                {.meeting = meetings, .want = Want::free_end, .px = project(plus(ends[i].p, ends[i].ray, -1.0))});
        }
    }
    for (const std::string& m : session.take_messages()) CHECK_MESSAGE(false, m);
    renderer->reset();
    return gpu::to_rgba8(*packed);
}

/// What a drawn window's samples show.
struct Seen {
    std::size_t corner = 0;        ///< the samples inside the corners
    std::size_t corner_ground = 0; ///< of them, those nearer the ground's colour than the street's
    std::size_t past_street = 0;   ///< of the samples past the corners, those nearer the street's
    std::size_t free_ends = 0;     ///< the samples past the free ends
    std::size_t free_street = 0;   ///< of them, those nearer the street's
    std::size_t sides = 0;         ///< the samples along the notches' sides
    std::size_t sides_ground = 0;  ///< of them, those whose pixel is over a tenth the ground's colour
    double most = 0;               ///< the greatest share of the ground's colour among them
};

/// The samples of a window of `meetings` meetings against its picture: each by its meeting's two references (a free
/// end by the first's: one window, one street colour, one ground), the sides by how far their pixel's colour lies from
/// the street's toward the ground's. Nothing where a reference lies outside the frame.
std::optional<Seen> seen_in(const gpu::Pixels& px, const std::vector<Sample>& samples, std::size_t meetings) {
    const auto colour = [&](const std::array<double, 2>& p) -> std::optional<std::array<int, 3>> {
        if (p[0] < 0.0 || p[1] < 0.0 || p[0] >= static_cast<double>(px.width) ||
            p[1] >= static_cast<double>(px.height)) {
            return std::nullopt;
        }
        const std::size_t i = (static_cast<std::size_t>(p[1]) * px.width) + static_cast<std::size_t>(p[0]);
        return std::array<int, 3>{px.rgba[i * 4], px.rgba[(i * 4) + 1], px.rgba[(i * 4) + 2]};
    };
    const auto apart = [](const std::array<int, 3>& p, const std::array<int, 3>& q) {
        return ((p[0] - q[0]) * (p[0] - q[0])) + ((p[1] - q[1]) * (p[1] - q[1])) + ((p[2] - q[2]) * (p[2] - q[2]));
    };
    std::vector<std::optional<std::array<int, 3>>> streets(meetings);
    std::vector<std::optional<std::array<int, 3>>> grounds(meetings);
    for (const Sample& s : samples) {
        if (s.want == Want::street) streets.at(s.meeting) = colour(s.px);
        if (s.want == Want::ground) grounds.at(s.meeting) = colour(s.px);
    }
    std::vector<std::array<int, 3>> street_of;
    std::vector<std::array<int, 3>> ground_of;
    for (std::size_t m = 0; m < meetings; ++m) {
        const std::optional<std::array<int, 3>>& st = streets[m];
        const std::optional<std::array<int, 3>>& gr = grounds[m];
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, st.has_value() && gr.has_value(),
                                "a meeting's references lie outside the frame");
        CHECK(apart(*st, *gr) >= 400);
        street_of.push_back(*st);
        ground_of.push_back(*gr);
    }
    Seen out;
    for (const Sample& s : samples) {
        if (s.want == Want::street || s.want == Want::ground) continue;
        const std::optional<std::array<int, 3>> c = colour(s.px);
        CHECK(c.has_value());
        if (!c) continue;
        const std::size_t m = s.want == Want::free_end ? 0 : s.meeting;
        const std::array<int, 3>& st = street_of.at(m);
        const std::array<int, 3>& gr = ground_of.at(m);
        const bool on_street = apart(*c, st) < apart(*c, gr);
        switch (s.want) {
        case Want::corner:
            ++out.corner;
            out.corner_ground += on_street ? 0U : 1U;
            break;
        case Want::side: {
            int toward = 0;
            for (std::size_t k = 0; k < 3; ++k) toward += ((*c)[k] - st[k]) * (gr[k] - st[k]);
            const double share = static_cast<double>(toward) / apart(st, gr);
            ++out.sides;
            out.sides_ground += share > 0.1 ? 1U : 0U;
            out.most = std::max(out.most, share);
            break;
        }
        case Want::past: out.past_street += on_street ? 1U : 0U; break;
        default:
            ++out.free_ends;
            out.free_street += on_street ? 1U : 0U;
            break;
        }
    }
    return out;
}

/// The Westerkerk home (first_picture_vk_test's, amsterdam.py's main camera): 10 m west and 30 m north of the
/// Westerkerk, yaw 52°, 38° down, 430 m, on S1 (1080 × 2400 px, 412 × 916 dp).
[[nodiscard]] style::CameraState home() {
    style::CameraState c{};
    c.version = style::camera_state_version;
    const double kx = 111320 * pymath::cos(pymath::radians(52.3746));
    c.latitude = 52.3746 - (-30.0) / 110540.0;
    c.longitude = 4.8840 + (-10.0) / kx;
    c.bearing = 52.0;
    c.pitch = 52.0;
    c.distance = 430.0;
    c.principal_x = 206.0;
    c.principal_y = 440.0;
    c.density = 1080.0 / 412.0;
    c.width_px = 1080;
    c.height_px = 2400;
    c.width_dp = 412;
    c.height_dp = 916;
    c.flags = style::camera_flag::rest;
    return c;
}

/// A tile's runs the app's map draws as wide as their ways (passes/Ground.cpp's record_streets): the streets' and the
/// big roads' asphalt's triangles, and of them their caps' (geometry/Ground.cpp's Builder::caps); and their triangles'
/// corners whose vertex stage T marks for the shader's mitre (geo::vertex_mitre), each a vertex the stage runs.
struct WideRuns {
    std::uint64_t streets = 0;
    std::uint64_t bigs = 0;
    std::uint64_t street_caps = 0;
    std::uint64_t big_caps = 0;
    std::uint64_t street_marked = 0;
    std::uint64_t big_marked = 0;
};

[[nodiscard]] WideRuns wide_runs(const geo::GroundTile& g, const geo::GroundGpu& gpu) {
    WideRuns r{.streets = gpu.streets.count / 3, .bigs = gpu.bigs.count / 3};
    const auto marked = [&](geo::Words run) {
        std::uint64_t n = 0;
        for (std::uint32_t t = 0; t < run.count; ++t) {
            const std::uint32_t a = gpu.ground[run.first + t];
            if ((gpu.ground[gpu.vertices.first + (3 * a) + 2] & geo::vertex_mitre) != 0) ++n;
        }
        return n;
    };
    r.street_marked = marked(gpu.streets);
    r.big_marked = marked(gpu.bigs);
    for (std::uint32_t t = 0; t < gpu.above.count; t += 3) {
        const std::uint32_t a = gpu.ground[gpu.above.first + t];
        const geo::Fill& f = g.fills[gpu.ground[gpu.vertices.first + (3 * a) + 2] & geo::vertex_fill];
        if (!f.with) continue;
        if (f.kind == geo::FillKind::road) ++r.street_caps;
        if (f.kind == geo::FillKind::big) ++r.big_caps;
    }
    return r;
}

} // namespace

TEST_CASE("roadjoins: where two streets meet, the outside of their corner is the streets', in the app's map") {
    auto session = test::open_session();
    if (!session) return;
    const std::string path = corners_window();
    ATLAS_REQUIRE(!path.empty(), "the window was not built");
    std::vector<Sample> samples;
    std::size_t meetings = 0;
    // straight down from 120 m: 31 device px a metre, the corners' samples 31 to 68 px from where the ways meet
    const auto px = draw(*session, path, 120.0, samples, meetings);
    ATLAS_REQUIRE(px.has_value(), "the window was not drawn");
    CHECK(meetings == 2);
    const std::optional<Seen> seen = seen_in(*px, samples, meetings);
    ATLAS_REQUIRE(seen.has_value());
    MESSAGE(std::format("of {} samples inside the {} corners within the half width, {} the ground's; {} of {} a metre "
                        "past the half width the street's; {} of {} a metre past a free end the street's; of {} along "
                        "the corners' sides {} over a tenth the ground's, the most {:.0f} %",
                        seen->corner, meetings, seen->corner_ground, seen->past_street, meetings, seen->free_street,
                        seen->free_ends, seen->sides, seen->sides_ground, 100 * seen->most));
    CHECK(seen->corner == 9 * meetings);
    CHECK(seen->corner_ground == 0);
    CHECK(seen->past_street == 0);
    CHECK(seen->free_ends == 4);
    CHECK(seen->free_street == 0);
    CHECK(seen->sides > 0);
    CHECK(seen->sides_ground == 0);
}

TEST_CASE("roadjoins: where a street turns a little, the ground does not show along the sides of its notch") {
    // a street 6 m wide that turns 3.2° and one that turns 10° (their notches 17 and 52 cm wide at the rim), straight
    // down from 120 m and 400 m: 5 and 16 px wide, then 1.6 and 4.8. A street narrower than 8 px has its sides drawn by
    // their coverage, half a pixel of it either side of the edge, and one under 2 px is drawn 2 px wide at its share
    // (ground.slang's soft_point): a cap measured across its notch has the notch's two sides drawn so, where they lie
    // on the ways' square ends, and the ground shows between them, up to half of a pixel, a dotted line across the
    // street (the look's crossing scene of 14 Dec 2026: Weesperstraat where ways 38322390 and 7370553 meet)
    auto session = test::open_session();
    if (!session) return;
    const std::string path = notches_window();
    ATLAS_REQUIRE(!path.empty(), "the window was not built");
    for (const double distance : {120.0, 400.0}) {
        CAPTURE(distance);
        std::vector<Sample> samples;
        std::size_t meetings = 0;
        const auto px = draw(*session, path, distance, samples, meetings);
        ATLAS_REQUIRE(px.has_value(), "the window was not drawn");
        CHECK(meetings == 2);
        const std::optional<Seen> seen = seen_in(*px, samples, meetings);
        ATLAS_REQUIRE(seen.has_value());
        MESSAGE(std::format("from {:.0f} m: of {} samples along the notches' sides {} over a tenth the ground's, the "
                            "most {:.0f} %; of {} between them {} the ground's",
                            distance, seen->sides, seen->sides_ground, 100 * seen->most, seen->corner,
                            seen->corner_ground));
        CHECK(seen->sides > 0);
        CHECK(seen->sides_ground == 0);
        CHECK(seen->corner_ground == 0);
        CHECK(seen->past_street == 0);
    }
}

TEST_CASE("roadjoins: the street vertices a frame at the Westerkerk home draws in the app's map, and the words their "
          "vertex stage reads, before the caps and after (ATLAS_TILES_DIR)") {
    const std::string dir = test::environment("ATLAS_TILES_DIR");
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR has no bundled packs: the home's street vertices are not counted here");
        return;
    }
    auto session = test::open_session();
    if (!session) return;
    const gpu::Device& device = *session->device;
    auto cache = gpu::PipelineCache::open(device.handle(), device.facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    constexpr std::array<std::string_view, 3> ground_only{"composite", "frosted", "ground"};
    auto builder = frame::FrameBuilder::create(device, *cache, frame::make_passes(ground_only));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    auto world = scene::World::create(device, (*builder)->passes(), {.workers = 1, .sun = {.enabled = false}});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    // the bundled packs the app lists, in its order: the Westerkerk, then the canal ring around it
    for (const char* id : {"amsterdam", "grachten"}) {
        const std::filesystem::path path = std::filesystem::path(dir) / (std::string(id) + ".atlas");
        auto added = w.store().add({.id = id, .kind = tiles::PackKind::bundled, .path = path.string()});
        ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    }
    w.set_coarser_enclosing(true);
    (*builder)->set_inputs({.camera = home(), .scene = &w});
    ATLAS_REQUIRE((*builder)->derive(1, 0, nullptr));
    w.update((*builder)->state());
    // the tiles the home wants in view, each at its level, built as stage T builds them
    std::vector<scene::Request> visible;
    for (const scene::Request& r : w.cover()->requests()) {
        if (r.lane == scene::Lane::visible) visible.push_back(r);
    }
    std::vector<std::string> ids; // the requests' views of the packs' ids, kept past the residency's next wants
    ids.reserve(visible.size());
    for (const scene::Request& r : visible) ids.emplace_back(r.pack);
    w.residency().want({});
    WideRuns sum;
    tiles::Zstd zstd;
    tiles::TileDecoder decoder;
    for (std::size_t i = 0; i < visible.size(); ++i) {
        std::shared_ptr<const tiles::StorePack> pack;
        for (const std::shared_ptr<const tiles::StorePack>& p : w.store().packs()) {
            if (p->id == ids[i]) pack = p;
        }
        ATLAS_REQUIRE(pack != nullptr && pack->pack.head() != nullptr && pack->pack.style() != nullptr);
        const tiles::ChunkRef* chunk = pack->pack.chunks().find(visible[i].key);
        ATLAS_REQUIRE(chunk != nullptr);
        Arena arena(std::size_t{4} << 20U, Growth::grows, "roadjoins test, a tile of the home's");
        std::vector<std::byte> raw;
        auto tile = w.store().decode({.pack = pack, .chunk = chunk}, zstd, decoder, arena, raw);
        ATLAS_REQUIRE(tile.has_value(), tiles::describe(tile.error()));
        const tiles::RenderHead& head = *pack->pack.head();
        const geo::P2 origin{.x = head.frame.x(tile->header.west), .z = head.frame.z(tile->header.south)};
        const geo::GroundTile g = geo::build_ground(*tile, head, *pack->pack.style(), visible[i].level, origin);
        const WideRuns r = wide_runs(g, geo::pack(g));
        sum.streets += r.streets;
        sum.bigs += r.bigs;
        sum.street_caps += r.street_caps;
        sum.big_caps += r.big_caps;
        sum.street_marked += r.street_marked;
        sum.big_marked += r.big_marked;
    }
    // record_streets draws each tile's streets four times (off a bridge and on one, each its colour and its depth) and
    // its big roads' asphalt twice, every vertex through fill_of's wide branch; a wide vertex reads 13 words of the
    // ground heap (its index; its x, z and fill; its fill's height, groups, order and colour; its triangle's three, for
    // its mirror; its mirror's x and z), and a vertex stage T marks for the mitre (mitre.slangh's mitres) 9 more (its
    // place's first word, and the x and z of the two vertices and their mirrors at the places before and after it)
    const std::uint64_t after = 3 * ((4 * sum.streets) + (2 * sum.bigs));
    const std::uint64_t before = 3 * ((4 * (sum.streets - sum.street_caps)) + (2 * (sum.bigs - sum.big_caps)));
    const std::uint64_t marked = (4 * sum.street_marked) + (2 * sum.big_marked);
    MESSAGE(std::format("roadjoins at the Westerkerk home: {} tiles in view, their streets' triangles {} (caps {}) and "
                        "big roads' {} (caps {}); street vertices a frame {} before the caps, {} after (+{:.1f} %), of "
                        "them marked for the mitre {} ({:.1f} %); the vertex stage's words of the ground heap {} "
                        "before, {} after (13 a vertex, 22 a marked one)",
                        visible.size(), sum.streets, sum.street_caps, sum.bigs, sum.big_caps, before, after,
                        before == 0 ? 0.0 : 100.0 * static_cast<double>(after - before) / static_cast<double>(before),
                        marked, after == 0 ? 0.0 : 100.0 * static_cast<double>(marked) / static_cast<double>(after),
                        13 * before, (13 * after) + (9 * marked)));
    CHECK(!visible.empty());
    CHECK(sum.streets > sum.street_caps);
    // the engine maintainer's bound (14 Dec): the caps add at most 10 % to the street vertices a frame at the home
    CHECK(after * 10 <= before * 11);
}

#endif // !defined(__ANDROID__)
