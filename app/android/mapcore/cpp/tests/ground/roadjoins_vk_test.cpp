// The app's map's streets where two ways meet (roadjoins; the user, 2 Dec 2026: "streets the roads and paths have gaps
// and are not bounded together like smooth or more (real) roads and train tracks"), on the host's Vulkan: a window
// with two streets 6 m wide that leave one node 60° apart, and a street mapped as two ways that turns 60° where they
// meet, drawn straight down in the app's map. Each way ends square across its last segment, so where two meet the
// outside of the corner lies open (geometry/Ribbons.cpp's ribbon). No sample inside the outer corner within the
// streets' half width of where they meet is the ground's colour; one a metre past that half width, along the corner's
// outer bisector, is, and so is one a metre past each way's free end (nothing reaches past a dead end).
#if !defined(__ANDROID__)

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
#include "tiles/Grid.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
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
    return std::format(R"({{"lat": {:.8f}, "lon": {:.8f}}})", lat, lon);
}

/// `metres` along the bearing `degrees` (clockwise from north): east, north.
std::array<double, 2> along(double degrees, double metres) {
    const double r = degrees * std::numbers::pi / 180.0;
    return {metres * std::sin(r), metres * std::cos(r)};
}

/// The window: at (0, 13) two residential streets 6 m wide leave one node 12 m north and 12 m at a bearing of 60°;
/// at (0, -13) one street mapped as two ways comes 12 m from the south and turns 60° there, on 12 m at a bearing of
/// 60°. Its pack written to the tests' scratch folder.
[[nodiscard]] std::string roadjoins_window() {
    const auto way = [](int id, const std::string& a, const std::string& b) {
        return std::format(R"({{"type": "way", "id": {}, "tags": {{"highway": "residential", "width": "6"}}, )"
                           R"("geometry": [{}, {}]}})",
                           id, a, b);
    };
    const std::array<double, 2> v = along(60.0, 12.0);
    const std::string data =
        std::string(R"({"version": 0.6, "osm3s": {"timestamp_osm_base": "2026-12-07T22:00:00Z"}, "elements": [)") +
        way(101, at(0, 13), at(0, 25)) + ", " + way(102, at(0, 13), at(v[0], 13 + v[1])) + ", " +
        way(103, at(0, -25), at(0, -13)) + ", " + way(104, at(0, -13), at(v[0], -13 + v[1])) + "]}";
    const load::WindowPlace place = load::place_of(window_tile);
    const auto built = load::build_window(std::as_bytes(std::span(data.data(), data.size())), window_tile, place);
    ATLAS_REQUIRE_OR_RETURN(std::string(), built.has_value(), built.error().what);
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "roadjoins-vk";
    std::filesystem::create_directories(folder);
    const std::filesystem::path file = folder / "window.atlas";
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(built->pack.data()), // NOLINT: the pack's bytes as chars
              static_cast<std::streamsize>(built->pack.size()));
    return file.string();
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
    const double density = static_cast<double>(state.block.camera.frame.z);
    // the meetings: two streets' ends at one point, each street's ray from it toward its next point
    for (const passes::DrawnTile& t : g->decided().tiles) {
        const view::Camera& cam = *t.cam;
        const geo::GroundTile& tile = *t.ground;
        std::vector<std::vector<geo::P2>> lines;
        double y = 0;
        for (const geo::Fill& f : tile.fills) {
            if (f.kind != geo::FillKind::road) continue;
            lines.push_back(centre_of(tile, f));
            y = f.y;
        }
        const auto project = [&](geo::P2 p) -> std::array<double, 2> {
            const view::Vec2 c = cam.pc(cam.cam({p.x, y, p.z}));
            return {c.x * density, c.y * density};
        };
        const auto unit = [](geo::P2 from, geo::P2 to) {
            const double l = std::hypot(to.x - from.x, to.z - from.z);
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
                    std::hypot(ends[i].p.x - ends[j].p.x, ends[i].p.z - ends[j].p.z) > 0.05) {
                    continue;
                }
                met[i] = true;
                met[j] = true;
                const geo::P2 j0 = ends[i].p;
                const geo::P2 a = ends[i].ray;
                const geo::P2 b = ends[j].ray;
                const geo::P2 o = unit({0, 0}, {.x = -(a.x + b.x), .z = -(a.z + b.z)});
                // the corner's sides: across each way's end, on the outer bisector's side
                const auto side = [&](geo::P2 r) {
                    const geo::P2 s{.x = -r.z, .z = r.x};
                    return (s.x * o.x) + (s.z * o.z) > 0 ? s : geo::P2{.x = r.z, .z = -r.x};
                };
                const double fa = std::atan2(side(a).z, side(a).x);
                double turn = std::atan2(side(b).z, side(b).x) - fa;
                turn = std::remainder(turn, 2 * std::numbers::pi);
                for (const double f : {0.25, 0.5, 0.75}) {
                    const double phi = fa + (f * turn);
                    for (const double r : {1.0, 1.6, 2.2}) {
                        samples.push_back(
                            {.meeting = meetings,
                             .want = Want::corner,
                             .px = project({.x = j0.x + (r * std::cos(phi)), .z = j0.z + (r * std::sin(phi))})});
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

} // namespace

TEST_CASE("roadjoins: where two streets meet, the outside of their corner is the streets', in the app's map") {
    auto session = test::open_session();
    if (!session) return;
    const std::string path = roadjoins_window();
    ATLAS_REQUIRE(!path.empty(), "the window was not built");
    std::vector<Sample> samples;
    std::size_t meetings = 0;
    // straight down from 120 m: 31 device px a metre, the corners' samples 31 to 68 px from where the ways meet
    const auto px = draw(*session, path, 120.0, samples, meetings);
    ATLAS_REQUIRE(px.has_value(), "the window was not drawn");
    CHECK(meetings == 2);
    const auto colour = [&](const std::array<double, 2>& p) -> std::optional<std::array<int, 3>> {
        if (p[0] < 0.0 || p[1] < 0.0 || p[0] >= static_cast<double>(px->width) ||
            p[1] >= static_cast<double>(px->height)) {
            return std::nullopt;
        }
        const std::size_t i = (static_cast<std::size_t>(p[1]) * px->width) + static_cast<std::size_t>(p[0]);
        return std::array<int, 3>{px->rgba[i * 4], px->rgba[(i * 4) + 1], px->rgba[(i * 4) + 2]};
    };
    const auto apart = [](const std::array<int, 3>& p, const std::array<int, 3>& q) {
        return ((p[0] - q[0]) * (p[0] - q[0])) + ((p[1] - q[1]) * (p[1] - q[1])) + ((p[2] - q[2]) * (p[2] - q[2]));
    };
    // each meeting's two references, then each sample by the colour it is nearer
    std::vector<std::optional<std::array<int, 3>>> street(meetings);
    std::vector<std::optional<std::array<int, 3>>> ground(meetings);
    for (const Sample& s : samples) {
        if (s.want == Want::street) street.at(s.meeting) = colour(s.px);
        if (s.want == Want::ground) ground.at(s.meeting) = colour(s.px);
    }
    std::size_t corner = 0;
    std::size_t corner_ground = 0;
    std::size_t past_street = 0;
    std::size_t free_ends = 0;
    std::size_t free_street = 0;
    for (std::size_t m = 0; m < meetings; ++m) {
        ATLAS_REQUIRE(street[m].has_value() && ground[m].has_value(), "a meeting's references lie outside the frame");
        CHECK(apart(*street[m], *ground[m]) >= 400);
    }
    for (const Sample& s : samples) {
        if (s.want == Want::street || s.want == Want::ground) continue;
        const std::optional<std::array<int, 3>> c = colour(s.px);
        CHECK(c.has_value());
        if (!c) continue;
        // a free end is told by the first meeting's references (one window, one street colour, one ground)
        const std::size_t m = s.want == Want::free_end ? 0 : s.meeting;
        const bool on_street = apart(*c, *street.at(m)) < apart(*c, *ground.at(m));
        if (s.want == Want::corner) {
            ++corner;
            corner_ground += on_street ? 0U : 1U;
        } else if (s.want == Want::past) {
            past_street += on_street ? 1U : 0U;
        } else {
            ++free_ends;
            free_street += on_street ? 1U : 0U;
        }
    }
    MESSAGE(std::format("of {} samples inside the {} corners within the half width, {} the ground's; {} of {} a metre "
                        "past the half width the street's; {} of {} a metre past a free end the street's",
                        corner, meetings, corner_ground, past_street, meetings, free_street, free_ends));
    CHECK(corner == 9 * meetings);
    CHECK(corner_ground == 0);
    CHECK(past_street == 0);
    CHECK(free_ends == 4);
    CHECK(free_street == 0);
}

#endif // !defined(__ANDROID__)
