// The frame's view (plan-vector D4, K7): the engine camera's projection and its device pixels, the snap at rest as the
// SVG's `%.1f` prints (a planted set: ties on exact binary halves, values a hair either side of every print step,
// signed zeros, large and tiny values), the print precisions the composite's values are rounded to, the frame drawn and
// its blend, and ranks against the renders' stable sort. The port's own values are held to these by the JVM's parity
// tests (MT/frame/LadderParityTest.kt); here the C++ is held to its own definitions on every host.
#include "base/pymath/PyMath.hpp"
#include "frame/FrameBlock.hpp"
#include "frame/Ranks.hpp"
#include "frame/Selectors.hpp"
#include "scene/ItemTable.hpp"
#include "tests/base/death.hpp"
#include "view/Camera.hpp"
#include "view/Frames.hpp"
#include "view/Ladder.hpp"
#include "view/ScreenLayers.hpp"
#include "view/Snap.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <numeric>
#include <random>
#include <span>
#include <string>
#include <vector>

using namespace atlas;

namespace {

/// A generator of a seed given (the tests' sequences are fixed, so every run checks the same values).
[[nodiscard]] std::mt19937_64 seeded(std::uint64_t seed) { return std::mt19937_64(seed); }

/// `v` as '%.<n>f' prints it (std::format's fixed precision: the exact binary value rounded, ties to even).
[[nodiscard]] std::string printed(double v, int n) { return std::format("{:.{}f}", v, n); }

/// The planted set: every step of a tenth from -3 to 3 and around 1e5, each as the double nearest it, its neighbours
/// and its halves' neighbours; exact binary ties (k/4); signed zeros; values that print as -0.0.
[[nodiscard]] std::vector<double> planted() {
    std::vector<double> out{0.0,       -0.0,  0.25,   0.75,     1.25,      -0.25, -0.75, 2.25,  0.05,
                            -0.05,     0.04,  -0.04,  0.049999, -0.049999, 0.35,  0.45,  2.675, 1e7 + 0.05,
                            123456.75, 1e-30, -1e-30, 5e-324,   0.1,       0.2,   0.3};
    for (int k = -30; k <= 30; ++k) {
        for (const double base : {0.0, 1.0e5}) {
            const double step = base + static_cast<double>(k) / 10.0;
            const double half = base + (static_cast<double>(k) + 0.5) / 10.0;
            for (const double v : {step, half}) {
                out.push_back(v);
                out.push_back(std::nextafter(v, 1e9));
                out.push_back(std::nextafter(v, -1e9));
            }
        }
    }
    return out;
}

} // namespace

TEST_CASE("the snap at rest prints as the SVG's %.1f on a planted set, in double and as the vertex stage's float") {
    std::size_t checked = 0;
    for (const double v : planted()) {
        const double s = view::snap_tenth(v);
        CHECK_MESSAGE(printed(s, 1) == printed(v, 1), std::format("{:.17g} snaps to {:.17g}", v, s));
        // The snapped value is the double nearest its print (what the SVG's parser reads back).
        CHECK(std::bit_cast<std::uint64_t>(s) == std::bit_cast<std::uint64_t>(std::stod(printed(v, 1))));
        const auto f = static_cast<float>(v);
        const float sf = view::snap_tenth(f);
        CHECK_MESSAGE(printed(static_cast<double>(sf), 1) == printed(static_cast<double>(f), 1),
                      std::format("the float {:.9g} snaps to {:.9g}", f, sf));
        ++checked;
    }
    // Random coordinates over a frame and far beyond it.
    std::mt19937_64 rng = seeded(20261018);
    std::uniform_real_distribution<double> near(-3000.0, 3000.0);
    std::uniform_real_distribution<double> far(-2.0e6, 2.0e6);
    for (int i = 0; i < 200'000; ++i) {
        const double v = (i % 5 == 0) ? far(rng) : near(rng);
        if (printed(view::snap_tenth(v), 1) != printed(v, 1)) {
            FAIL(std::format("{:.17g}", v));
            break;
        }
        const auto f = static_cast<float>(v);
        if (printed(static_cast<double>(view::snap_tenth(f)), 1) != printed(static_cast<double>(f), 1)) {
            FAIL(std::format("the float {:.9g}", f));
            break;
        }
    }
    MESSAGE(checked << " planted values and 200,000 random ones print as '%.1f' prints them");
}

TEST_CASE("decimals rounds to the SVG's precisions as Python's '%.nf' does") {
    std::mt19937_64 rng = seeded(7);
    std::uniform_real_distribution<double> u(-1000.0, 1000.0);
    for (int n = 0; n <= 3; ++n) {
        for (const double v : planted()) CHECK(printed(view::decimals(v, n), n) == printed(v, n));
        for (int i = 0; i < 50'000; ++i) {
            const double v = u(rng) / pymath::pow(10.0, static_cast<double>(i % 4));
            if (printed(view::decimals(v, n), n) != printed(v, n)) {
                FAIL(std::format("{:.17g} at {} decimals", v, n));
                break;
            }
        }
    }
    CHECK(std::signbit(view::decimals(-0.0004, 3)));
    CHECK(view::decimals(0.0625, 3) == 0.062); // an exact tie, to the even
    CHECK(view::decimals(2.5, 0) == 2.0);
    CHECK(view::decimals(3.5, 0) == 4.0);
}

TEST_CASE("the engine camera projects as render/city.py's Camera, and its device pixels are the density's") {
    // amsterdam.py's main camera (the Westerkerk home) on 412 × 916 CSS px at S1's density.
    const view::CameraSpec spec{.target = {-10, 0, -30},
                                .yaw = 52,
                                .pitch = 38,
                                .dist = 430,
                                .fov = 36,
                                .width = 412,
                                .height = 916,
                                .cx = std::nullopt,
                                .cy = 440};
    const view::View v(spec, {.density = 1080.0 / 412.0, .width_px = 1080, .height_px = 2400, .quarter_turns = 0});
    const view::Camera& c = v.camera();
    // The target projects onto the principal point; the eye stands `dist` back along the view.
    const view::Vec2 t = c.pc(c.cam(spec.target));
    CHECK(t.x == doctest::Approx(206.0).epsilon(1e-12));
    CHECK(t.y == doctest::Approx(440.0).epsilon(1e-12));
    CHECK(c.depth(spec.target) == doctest::Approx(430.0).epsilon(1e-12));
    const view::Vec3& e = c.eye();
    CHECK(std::sqrt((e.x + 10) * (e.x + 10) + e.y * e.y + (e.z + 30) * (e.z + 30)) == doctest::Approx(430.0));
    CHECK(e.y == doctest::Approx(430.0 * pymath::sin(pymath::radians(38.0))));
    // The focal length: (H / 2) / tan(18°).
    CHECK(c.focal() == doctest::Approx(458.0 / pymath::tan(pymath::radians(18.0))).epsilon(1e-14));
    // The horizon: the ground meets the eye's height there, and the ground depth goes to nothing at it.
    const double hy = c.horizon_y();
    CHECK(hy < 0); // above the frame at this pitch
    CHECK_FALSE(c.ground_depth(hy - 1.0).has_value());
    CHECK(c.ground_depth(900.0).value_or(-1.0) > 0);
    // Device pixels: CSS times the density from the top-left corner.
    const view::Vec2 d = v.device_proj(spec.target).value_or(view::Vec2(-1, -1));
    CHECK(d.x == doctest::Approx(206.0 * 1080.0 / 412.0));
    CHECK(d.y == doctest::Approx(440.0 * 1080.0 / 412.0));
    CHECK_FALSE(c.proj(e).has_value()); // the eye itself is nearer than the near plane
    // The float block the GPU reads, through the shared camera.slang: within 1e-3 CSS px of the double's projection
    // for points across the frame (L2's allowance), relative to the eye through a tile's place.
    const shaders::FrameCamera b = v.block(false, false, 1);
    const shaders::TilePlace place = v.tile_place({-400, 0, -400}, 1.0, 1.0);
    double worst = 0;
    for (int i = 0; i < 2000; ++i) {
        const int column = i % 40;
        const int row = i / 40;
        const double x = -400 + (static_cast<double>(column) * 20.0);
        const double z = -400 + (static_cast<double>(row) * 16.0);
        const view::Vec3 w{x, static_cast<double>(i % 7) * 3.0, z};
        const auto css = c.proj(w);
        // Where a vertex can matter: on the frame or within one frame of it (far off it a float's step grows).
        if (!css.has_value()) continue;
        const view::Vec2 p = *css;
        if (p.x < -412 || p.x > 824 || p.y < -916 || p.y > 1832) continue;
        const hlsl::float3 local = {static_cast<float>(w.x + 400), static_cast<float>(w.y),
                                    static_cast<float>(w.z + 400)};
        const hlsl::float3 k = shaders::camera_of(b, shaders::placed(b, place, local));
        if (k.z < 1.0F) continue;
        const hlsl::float2 s = shaders::css_of(b, k);
        worst =
            pymath::max({worst, std::fabs(static_cast<double>(s.x) - p.x), std::fabs(static_cast<double>(s.y) - p.y)});
    }
    MESSAGE("the float path's worst error against the double camera: " << worst << " CSS px");
    CHECK(worst < 1e-3);
}

TEST_CASE("the frame drawn converts between frames and blends a change over 300 ms") {
    const view::GroundFrame a{.lat0 = 52.3746, .lon0 = 4.8840, .kx = 111320 * 0.6100, .kz = 110540};
    const view::GroundFrame b{.lat0 = 52.30, .lon0 = 4.95, .kx = 111320 * 0.6109, .kz = 110540};
    const view::Vec3 p{1234.5, 2.0, -876.25};
    const view::Vec3 back = view::convert(b, a, view::convert(a, b, p));
    CHECK(back.x == doctest::Approx(p.x).epsilon(1e-12));
    CHECK(back.z == doctest::Approx(p.z).epsilon(1e-12));
    view::Frames frames;
    frames.set(a, 10.0);
    CHECK(frames.weight(10.0) == 1.0); // the first frame is drawn at once
    frames.set(b, 20.0);
    CHECK(frames.weight(20.0) == 0.0);
    CHECK(frames.weight(20.15) == doctest::Approx(0.5));
    CHECK(frames.weight(20.3) == 1.0);
    // At the change a tile of frame a keeps its old place about the target; at the end it is in b's frame exactly.
    const view::Vec3 target = view::convert(a, b, {0, 0, 0});
    const view::Placement start = frames.place(a, p, target, 20.0);
    const view::Placement end = frames.place(a, p, target, 21.0);
    const view::Vec3 exact = view::convert(a, b, p);
    CHECK(end.origin.x == doctest::Approx(exact.x));
    CHECK(end.scale == doctest::Approx(b.kx / a.kx));
    CHECK(start.origin.x - target.x == doctest::Approx((exact.x - target.x) * a.kx / b.kx));
    CHECK(start.scale == doctest::Approx(1.0)); // the old frame's own metres
}

TEST_CASE("a pack without views frames the live camera in its own frame, with a region's settings") {
    // a frame cell's windows: their frame is the cell's, its origin the cell's centre, kilometres from the camera
    const view::GroundFrame cell{.lat0 = 52.3745, .lon0 = 4.7461, .kx = 111320 * 0.6101, .kz = 110540};
    const view::LiveView v{.latitude = 52.3749,
                           .longitude = 4.8839,
                           .distance = 1600,
                           .bearing = 52,
                           .pitch = 52,
                           .width_dp = 412,
                           .height_dp = 915,
                           .cy_dp = 440};
    const view::Ladder region = view::Ladder::bare(cell, false);
    CHECK(region.knots().empty());
    CHECK(region.snap(v) == nullptr);
    const view::Placed p = region.place(v);
    CHECK_FALSE(p.view().has_value());
    CHECK(p.dist() == 1600);
    const view::CameraSpec c = p.camera();
    CHECK(c.target.x == cell.x(v.latitude, v.longitude)); // about 9.4 km east of the cell's centre
    CHECK(c.target.x > 9000);
    CHECK(c.target.z == cell.z(v.latitude, v.longitude));
    CHECK(c.target.y == 0);
    CHECK(c.dist == 1600);
    CHECK(c.yaw == view::bearing_of(52));
    CHECK(c.pitch == view::engine_pitch(52));
    // regions.py's cfg_for for a view of nothing but its camera: no fin, the haze from the distance
    CHECK(p.truthy("no_fin"));
    CHECK(p.number("haze0") == 1600 * 0.85);
    CHECK(p.number("haze1") == 1600 * 2.2);
    const view::LayerSettings s = view::settings_of(p);
    CHECK(s.no_fin);
    CHECK(s.width == 412);
    CHECK(s.height == 915);
    // the living map's camera has no cfg_for
    const view::Placed living = view::Ladder::bare(cell, true).place(v);
    CHECK_FALSE(living.truthy("no_fin"));
    CHECK_FALSE(living.number("haze0").has_value());
    CHECK(living.camera().target.x == c.target.x);
    // and no radius: a live frame's canal names take the canal ring's (passes::canal_names_radius)
    CHECK_FALSE(p.number("radius").has_value());
}

TEST_CASE("a live frame's canal names over a pack without views: the canal ring's radius at the view's distance") {
    // places.py's grachten: 'eat' 1,400 m at 1,600, 'home' 1,500 m at 2,300, the overview 1,500 m at 2,700
    CHECK(view::live_names_radius(200) == 175);
    CHECK(view::live_names_radius(400) == 350);
    CHECK(view::live_names_radius(1600) == 1400);
    CHECK(view::live_names_radius(1950) == 1450);
    CHECK(view::live_names_radius(2300) == 1500);
    CHECK(view::live_names_radius(2500) == 1500);
    CHECK(view::live_names_radius(2700) == 1500);
    CHECK(view::live_names_radius(5400) == 3000);
}

TEST_CASE("ranks are the renders' stable sort by depth, kept by an insertion pass as the camera turns") {
    scene::ItemTable items;
    std::mt19937_64 rng = seeded(42);
    std::uniform_real_distribution<double> u(-800.0, 800.0);
    for (std::uint32_t i = 0; i < 4000; ++i) {
        const double x = std::round(u(rng)); // whole metres: equal depths happen, and the gather order breaks them
        const double z = std::round(u(rng));
        items.add({.x = x,
                   .y = 4,
                   .z = z,
                   .offset = (i % 3 == 0) ? -0.01 * (i % 11) : 0.0,
                   .cut_x = x,
                   .cut_z = z,
                   .order = scene::order_of(i % 2, i),
                   .kind = 0,
                   .flags = 0,
                   .slots = {10, 5, 2, 1},
                   .min_depth = 2.0F,
                   .radius = 20.0F,
                   .tile = 1});
    }
    frame::Selectors selectors;
    const std::uint16_t kind = selectors.kind("building");
    selectors.set(kind, 300.0, 600.0, 1200.0);
    // the detail, in its own order (not ascending)
    const std::array<double, 3> details{600.0, 300.0, 1200.0};
    selectors.set_details(kind, details);
    frame::Ranks ranks;
    std::uint64_t moves = 0;
    std::size_t full_sorts = 0;
    for (int f = 0; f < 60; ++f) {
        const view::Camera camera({.target = {0, 0, 0},
                                   .yaw = 30.0 + f * 1.5,
                                   .pitch = 40.0 + f * 0.2,
                                   .dist = 900,
                                   .fov = 36,
                                   .width = 412,
                                   .height = 916,
                                   .cx = std::nullopt,
                                   .cy = 440});
        ranks.update(items, camera, selectors, {.ground_slots = 100});
        // The renders' order: gatherItems' list (rows in order key order), then pySortBy { -d }: a stable sort.
        std::vector<std::uint32_t> want(ranks.order().begin(), ranks.order().end());
        std::ranges::sort(want, [&](std::uint32_t a, std::uint32_t b) { return items.order()[a] < items.order()[b]; });
        std::ranges::stable_sort(
            want, [&](std::uint32_t a, std::uint32_t b) { return -ranks.depth()[a] < -ranks.depth()[b]; });
        CHECK(std::ranges::equal(want, ranks.order()));
        // Slots: the ground's first, then each item's, by its band; the rank table holds them and its detail.
        std::uint32_t at = 100;
        for (const std::uint32_t row : ranks.order()) {
            const double d = ranks.depth()[row];
            const std::size_t band = selectors.band(kind, d);
            const std::uint32_t detail = (d < 600.0 ? 1U : 0U) | (d < 300.0 ? 2U : 0U) | (d < 1200.0 ? 4U : 0U);
            CHECK(ranks.first_slot()[row] == at);
            CHECK(ranks.band()[row] == band);
            CHECK(selectors.detail(kind, d) == detail);
            CHECK(ranks.table()[row] == shaders::rank_entry(at, detail));
            CHECK(shaders::rank_slot(ranks.table()[row]) == at);
            CHECK(shaders::rank_detail(ranks.table()[row]) == detail);
            at += items.slots(row, band);
        }
        CHECK(ranks.slots() == at);
        for (std::uint32_t row = 0; row < items.rows(); ++row) {
            if (ranks.first_slot()[row] == frame::Ranks::none) CHECK(ranks.table()[row] == shaders::RANK_NONE);
        }
        moves += ranks.moves();
        full_sorts += ranks.sorted_fully() ? 1 : 0;
    }
    MESSAGE("60 frames turning 1.5° each over " << ranks.order().size() << " drawn items: " << moves
                                                << " insertion moves, " << full_sorts << " full sorts");
    // A pan keeps the order: no moves.
    const view::Camera panned({.target = {50, 0, 20},
                               .yaw = 118.5,
                               .pitch = 51.8,
                               .dist = 900,
                               .fov = 36,
                               .width = 412,
                               .height = 916,
                               .cx = std::nullopt,
                               .cy = 440});
    ranks.update(items, panned, selectors, {.ground_slots = 100});
    const view::Camera panned_more({.target = {51, 0, 21},
                                    .yaw = 118.5,
                                    .pitch = 51.8,
                                    .dist = 900,
                                    .fov = 36,
                                    .width = 412,
                                    .height = 916,
                                    .cx = std::nullopt,
                                    .cy = 440});
    const std::vector<std::uint32_t> before(ranks.order().begin(), ranks.order().end());
    ranks.update(items, panned_more, selectors, {.ground_slots = 100});
    {
        std::vector<std::uint32_t> want(ranks.order().begin(), ranks.order().end());
        std::ranges::sort(want, [&](std::uint32_t a, std::uint32_t b) { return items.order()[a] < items.order()[b]; });
        std::ranges::stable_sort(
            want, [&](std::uint32_t a, std::uint32_t b) { return -ranks.depth()[a] < -ranks.depth()[b]; });
        CHECK(std::ranges::equal(want, ranks.order()));
    }
    std::size_t common = 0;
    for (const std::uint32_t r : ranks.order()) common += std::ranges::find(before, r) != before.end() ? 1U : 0U;
    MESSAGE("a 1.4 m pan: " << ranks.moves() << " moves over " << common << " items drawn in both frames");
}

// The ranks leave out an item whose cut point lies deeper than the most depth it may be drawn at
// (scene::ItemSpec::max_depth), so a frame ranks only the doors the doors pass may draw (their nodes within 75 m:
// geometry/Doors.cpp), and the rest keep their order.
TEST_CASE("ranks leave out an item whose cut point lies deeper than its most depth, and keep the others' order") {
    frame::Selectors selectors;
    const std::uint16_t kind = selectors.kind("building");
    selectors.set(kind, 300.0, 600.0, 1200.0);
    scene::ItemTable all;
    scene::ItemTable bounded;
    std::mt19937_64 rng = seeded(7);
    std::uniform_real_distribution<double> u(-800.0, 800.0);
    for (std::uint32_t i = 0; i < 2000; ++i) {
        const double x = std::round(u(rng));
        const double z = std::round(u(rng));
        scene::ItemSpec item{.x = x,
                             .y = 4,
                             .z = z,
                             .cut_x = x,
                             .cut_z = z,
                             .order = scene::order_of(0, i),
                             .kind = kind,
                             .slots = {10, 5, 2, 1},
                             .min_depth = 2.0F,
                             .radius = 20.0F,
                             .tile = 1};
        all.add(item);
        if (i % 2 == 1) item.max_depth = 700.0F;
        bounded.add(item);
    }
    const view::Camera camera({.target = {0, 0, 0},
                               .yaw = 30.0,
                               .pitch = 45.0,
                               .dist = 900,
                               .fov = 36,
                               .width = 412,
                               .height = 916,
                               .cx = std::nullopt,
                               .cy = 440});
    frame::Ranks a;
    frame::Ranks b;
    a.update(all, camera, selectors, {.ground_slots = 100});
    b.update(bounded, camera, selectors, {.ground_slots = 100});
    std::vector<std::uint32_t> kept;
    std::size_t beyond = 0;
    const view::Vec3& eye = camera.eye();
    const view::Vec3& f = camera.forward();
    for (const std::uint32_t row : a.order()) {
        // its cut point's depth on the ground
        const double cut = ((all.cut_x()[row] - eye.x) * f.x) - (eye.y * f.y) + ((all.cut_z()[row] - eye.z) * f.z);
        if (row % 2 == 1 && cut > 700.0) {
            ++beyond;
            CHECK(b.first_slot()[row] == frame::Ranks::none);
            CHECK(b.table()[row] == shaders::RANK_NONE);
            continue;
        }
        kept.push_back(row);
    }
    CHECK(beyond > 100);
    CHECK(std::ranges::equal(kept, b.order()));
    MESSAGE(a.order().size() << " items ranked without a most depth, " << b.order().size() << " with one, " << beyond
                             << " left out beyond it");
}

// What stops the ranks: a column a row short, before a row is ranked, and a row of the order that equals the table's
// length (frame/Ranks.cpp checks each column's length once, and each row its last loop takes from the order once).
TEST_CASE("ranks stop at a column a row shorter than the table, and at a row equal to its length") {
    scene::ItemTable whole;
    for (std::uint32_t i = 0; i < 3; ++i) {
        whole.add({.order = scene::order_of(0, i), .slots = {10, 5, 2, 1}, .radius = 20.0F, .tile = 1});
    }
    whole.remove(2); // a free row: no loop reads its radius, so only a check of the column's length sees it missing
    frame::Selectors selectors;
    selectors.set(selectors.kind("building"), 300.0, 600.0, 1200.0);
    const view::Camera camera({.target = {0, 0, 0},
                               .yaw = 30.0,
                               .pitch = 40.0,
                               .dist = 900,
                               .fov = 36,
                               .width = 412,
                               .height = 916,
                               .cx = std::nullopt,
                               .cy = 440});
    const auto update = [&](const scene::ItemTable& items, std::uint32_t planted) {
        return test::run_in_child([&, planted] {
            frame::Ranks ranks;
            ranks.plant_row(planted);
            ranks.update(items, camera, selectors, {.ground_slots = 100});
        });
    };
    CHECK(update(whole, frame::Ranks::none).signal == 0);
    scene::ItemTable shortened = whole;
    shortened.shorten_radii();
    const auto column = update(shortened, frame::Ranks::none);
    INFO("the column: signal " << column.signal << ", stderr: " << column.stderr_text);
    CHECK(column.trapped());
    CHECK(update(whole, 1).signal == 0);
    const auto row = update(whole, static_cast<std::uint32_t>(whole.rows()));
    INFO("the row: signal " << row.signal << ", stderr: " << row.stderr_text);
    CHECK(row.trapped());
}

// The world's frames rank the rows of the tiles they draw alone (frame::RankOptions::by_tile: the cover's tiles and
// those kept under ones fading in). The walls' near tiles and the passes' near-first sorts read the order, so the drawn
// rows keep the order, depths, bands and details they have among every row, as the tiles drawn change from frame to
// frame and the camera turns; the other tiles' rows take no rank.
TEST_CASE("ranks leave out the rows of the tiles not drawn, and keep the drawn rows' order as it is among every row") {
    frame::Selectors selectors;
    const std::uint16_t kind = selectors.kind("building");
    selectors.set(kind, 300.0, 600.0, 1200.0);
    const std::array<double, 3> details{600.0, 300.0, 1200.0};
    selectors.set_details(kind, details);
    scene::ItemTable items;
    std::mt19937_64 rng = seeded(11);
    std::uniform_real_distribution<double> u(-800.0, 800.0);
    std::uint32_t source = 0;
    const auto add = [&](std::uint32_t tile) {
        const double x = std::round(u(rng)); // whole metres: equal depths happen, and the gather order breaks them
        const double z = std::round(u(rng));
        const std::uint32_t n = source++;
        return items.add({.x = x,
                          .y = 4,
                          .z = z,
                          .offset = (n % 3 == 0) ? -0.01 * (n % 11) : 0.0,
                          .cut_x = x,
                          .cut_z = z,
                          .order = scene::order_of(n % 2, n),
                          .kind = kind,
                          .slots = {10, 5, 2, 1},
                          .min_depth = 2.0F,
                          .radius = 20.0F,
                          .tile = tile});
    };
    // three tiles' rows, each tile's added together in runs; then a part of tile 2 gone and tile 4 in the rows it
    // freed (a freed row is reused), so that tile 4's rows lie among tile 2's
    std::vector<std::uint32_t> second;
    for (std::uint32_t i = 0; i < 4500; ++i) {
        const std::uint32_t tile = 1 + ((i / 500) % 3);
        const std::uint32_t row = add(tile);
        if (tile == 2) second.push_back(row);
    }
    for (std::size_t i = 0; i < second.size(); i += 3) items.remove(second[i]);
    for (std::uint32_t i = 0; i < 700; ++i) (void)add(4);
    const std::span<const std::uint32_t> tile = items.tile();

    // the tiles drawn, frame by frame: tiles come and go between frames, and for a while none is drawn
    const std::array<std::vector<std::uint32_t>, 6> drawn_sets{{{1, 3}, {1, 2, 3, 4}, {2}, {}, {3, 4}, {1, 2, 4}}};
    frame::Ranks every; // every tile's rows, as a scene without a cover ranks them
    frame::Ranks ranks; // the drawn tiles' rows
    frame::Ranks with;  // the others ranked all the same (rank_undrawn), and counted
    std::size_t left_out_most = 0;
    std::size_t ranked_most = 0;
    for (int f = 0; f < 48; ++f) {
        const std::vector<std::uint32_t>& drawn = drawn_sets.at(static_cast<std::size_t>(f / 8));
        const auto is_drawn = [&](std::uint32_t row) { return std::ranges::binary_search(drawn, tile[row]); };
        const view::Camera camera({.target = {0, 0, 0},
                                   .yaw = 30.0 + f * 1.5,
                                   .pitch = 40.0 + f * 0.2,
                                   .dist = 900,
                                   .fov = 36,
                                   .width = 412,
                                   .height = 916,
                                   .cx = std::nullopt,
                                   .cy = 440});
        every.update(items, camera, selectors, {.ground_slots = 100});
        ranks.update(items, camera, selectors, {.ground_slots = 100, .tiles = drawn, .by_tile = true});
        with.update(items, camera, selectors,
                    {.ground_slots = 100, .tiles = drawn, .by_tile = true, .rank_undrawn = true});
        // the drawn rows in the order they have among every row
        std::vector<std::uint32_t> want;
        std::size_t others_ranked = 0;
        for (const std::uint32_t row : every.order()) {
            if (is_drawn(row)) {
                want.push_back(row);
            } else {
                ++others_ranked;
            }
        }
        CAPTURE(f);
        CHECK(std::ranges::equal(want, ranks.order()));
        // each with the depth, band and detail it has there, in slots of its own from the ground's
        std::uint32_t at = 100;
        for (const std::uint32_t row : ranks.order()) {
            CHECK(ranks.depth()[row] == every.depth()[row]);
            CHECK(ranks.band()[row] == every.band()[row]);
            CHECK(ranks.first_slot()[row] == at);
            CHECK(ranks.table()[row] == shaders::rank_entry(at, shaders::rank_detail(every.table()[row])));
            at += items.slots(row, ranks.band()[row]);
        }
        CHECK(ranks.slots() == at);
        // the other tiles' rows take no rank, in view or not, and are counted: every live row of a tile not drawn
        std::size_t others = 0;
        for (std::uint32_t row = 0; row < items.rows(); ++row) {
            if (!items.alive(row) || is_drawn(row)) continue;
            ++others;
            CHECK(ranks.first_slot()[row] == frame::Ranks::none);
            CHECK(ranks.table()[row] == shaders::RANK_NONE);
            CHECK(ranks.band()[row] == 0);
        }
        CHECK(ranks.undrawn() == others);
        // ranked all the same, the ranks are every row's, and the count is of those ranked
        CHECK(std::ranges::equal(every.order(), with.order()));
        CHECK(std::ranges::equal(every.table(), with.table()));
        CHECK(with.undrawn() == others_ranked);
        CHECK(every.undrawn() == 0);
        left_out_most = std::max(left_out_most, others);
        ranked_most = std::max(ranked_most, ranks.order().size());
        if (drawn.empty()) CHECK(ranks.order().empty());
    }
    CHECK(ranked_most > 500);
    CHECK(left_out_most == items.live());
    MESSAGE("over 48 frames of six sets of tiles drawn: at most " << ranked_most << " rows ranked, " << left_out_most
                                                                  << " left out with no tile drawn");
}

// A tile's rows come thousands at once, as it arrives or is first drawn. The insertion pass would move each past half
// the order, and fell back on a full sort of the order; they are sorted among themselves and merged in, which gives the
// same order.
TEST_CASE("a tile's rows new to the ranks are merged into last frame's order: the full sort's order, without it") {
    frame::Selectors selectors;
    const std::uint16_t kind = selectors.kind("building");
    selectors.set(kind, 300.0, 600.0, 1200.0);
    scene::ItemTable items;
    std::mt19937_64 rng = seeded(5);
    std::uniform_real_distribution<double> u(-3000.0, 3000.0);
    constexpr std::uint32_t tiles = 12;
    constexpr std::uint32_t each = 12'000;
    for (std::uint32_t i = 0; i < tiles * each; ++i) {
        const double x = std::round(u(rng)); // whole metres: equal depths happen, and the gather order breaks them
        const double z = std::round(u(rng));
        items.add({.x = x,
                   .y = 4,
                   .z = z,
                   .cut_x = x,
                   .cut_z = z,
                   .order = scene::order_of(i % 2, i),
                   .kind = kind,
                   .slots = {10, 5, 2, 1},
                   .min_depth = 2.0F,
                   .radius = 20.0F,
                   .tile = 1 + (i / each)});
    }
    const auto camera_at = [](double yaw) {
        return view::Camera({.target = {0, 0, 0},
                             .yaw = yaw,
                             .pitch = 48.0,
                             .dist = 5000,
                             .fov = 36,
                             .width = 412,
                             .height = 916,
                             .cx = std::nullopt,
                             .cy = 440});
    };
    std::vector<std::uint32_t> drawn(tiles - 1);
    std::ranges::iota(drawn, 1U);
    frame::Ranks ranks;
    ranks.update(items, camera_at(22.0), selectors, {.tiles = drawn, .by_tile = true});
    const std::size_t before = ranks.order().size();
    // the same frame again, nothing new: the scan and the insertion pass alone, the merge's baseline
    const auto again = std::chrono::steady_clock::now();
    ranks.update(items, camera_at(22.0), selectors, {.tiles = drawn, .by_tile = true});
    const double again_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - again).count();
    // the last tile drawn too, the camera still (a turn moves the old rows, which is the insertion pass's case, not
    // the merge's: these rows lie evenly over 6 km, and a 0.2 degree turn moves them past its budget): its rows join
    // the others' order
    drawn.push_back(tiles);
    const auto started = std::chrono::steady_clock::now();
    ranks.update(items, camera_at(22.0), selectors, {.tiles = drawn, .by_tile = true});
    const double merged_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    CHECK_FALSE(ranks.sorted_fully());
    const std::size_t joined = ranks.order().size() - before;
    CHECK(joined > 2000);
    // the order the full sort gives (the key is total: depth, then the gather order), timed as the insertion pass's
    // fallback ran it: last frame's order with the new rows after it
    const auto by_key = [&](std::uint32_t a, std::uint32_t b) {
        return ranks.depth()[a] > ranks.depth()[b] ||
               (ranks.depth()[a] == ranks.depth()[b] && items.order()[a] < items.order()[b]);
    };
    std::vector<std::uint32_t> want;
    std::vector<std::uint32_t> fresh;
    for (const std::uint32_t row : ranks.order()) (items.tile()[row] == tiles ? fresh : want).push_back(row);
    want.insert(want.end(), fresh.begin(), fresh.end());
    const auto sorting = std::chrono::steady_clock::now();
    std::ranges::sort(want, by_key);
    const double sorted_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - sorting).count();
    CHECK(std::ranges::equal(want, ranks.order()));
    MESSAGE(std::format("{} rows of a tile joined {} ranked: the ranks' update {:.2f} ms with their merge and {} "
                        "insertion moves, {:.2f} ms with nothing new; a full sort of the order alone {:.2f} ms",
                        joined, before, merged_ms, ranks.moves(), again_ms, sorted_ms));
}

// The item table's room (scene::ItemTable::reserve): the world makes it at rest, so that a tile's rows added in a
// pinch grow no column. A reserve leaves the table row for row as it was, and the rows added within the room, the freed
// rows first, grow nothing.
TEST_CASE("the item table's room: a reserve changes no row, and the rows added within it grow no column") {
    scene::ItemTable items;
    const auto spec = [](std::uint32_t i) {
        return scene::ItemSpec{.x = 1.5 * i,
                               .y = 4.0 + (i % 5),
                               .z = -2.25 * i,
                               .offset = (i % 3 == 0) ? -0.01 * (i % 11) : 0.0,
                               .cut_x = 1.5 * i + 0.5,
                               .cut_z = -2.25 * i - 0.5,
                               .order = scene::order_of(i % 5, i),
                               .kind = static_cast<std::uint16_t>(i % 7),
                               .flags = static_cast<std::uint16_t>(i % 4 == 0 ? scene::item_flag::radius : 0),
                               .slots = {10 + i, 5, 2 + (i % 3), 1},
                               .min_depth = 2.0F + static_cast<float>(i % 2),
                               .max_depth = i % 9 == 0 ? 75.0F : std::numeric_limits<float>::infinity(),
                               .radius = 20.0F + static_cast<float>(i % 13),
                               .tile = 1 + (i / 100),
                               .cell = static_cast<std::uint8_t>(i % 64),
                               .owner = scene::owner_key(2, 1000 + i),
                               .building = scene::owner_key(scene::owner_kind_area, 500 + (i / 4))};
    };
    const std::uint32_t place = items.add_place({.x0 = 10, .sx = 1.001, .z0 = -20, .sz = 0.999});
    for (std::uint32_t i = 0; i < 1000; ++i) {
        const std::uint32_t row = items.add(spec(i));
        if (i % 3 == 0) items.set_place(row, place);
        if (i % 17 == 0) items.set_flag(row, scene::item_flag::masked, true);
    }
    for (std::uint32_t row = 5; row < 1000; row += 10) items.remove(row); // a hundred rows freed
    CHECK(items.capacity() >= items.rows());

    // the table as it is: every column, row for row
    struct Copy {
        std::vector<double> x, y, z, offset, cut_x, cut_z;
        std::vector<std::uint64_t> order, owner, building;
        std::vector<std::uint16_t> kind, flags;
        std::vector<float> min_depth, max_depth, radius;
        std::vector<std::uint32_t> tile, place, slots;
        std::vector<std::uint8_t> cell, alive;
        std::size_t live = 0;
        std::size_t rows = 0;
        std::uint64_t changes = 0;
        bool operator==(const Copy&) const = default;
    };
    const auto copy = [](const scene::ItemTable& t) {
        const auto of = [](const auto& span) { return std::vector(span.begin(), span.end()); };
        Copy c{.x = of(t.x()),
               .y = of(t.y()),
               .z = of(t.z()),
               .offset = of(t.offset()),
               .cut_x = of(t.cut_x()),
               .cut_z = of(t.cut_z()),
               .order = of(t.order()),
               .owner = of(t.owner()),
               .building = of(t.building()),
               .kind = of(t.kind()),
               .flags = of(t.flags()),
               .min_depth = of(t.min_depth()),
               .max_depth = of(t.max_depth()),
               .radius = of(t.radius()),
               .tile = of(t.tile()),
               .place = of(t.place()),
               .slots = {},
               .cell = of(t.cell()),
               .alive = of(t.alive_rows()),
               .live = t.live(),
               .rows = t.rows(),
               .changes = t.changes()};
        for (std::uint32_t row = 0; row < t.rows(); ++row) {
            for (std::size_t b = 0; b < scene::bands; ++b) c.slots.push_back(t.slots(row, b));
        }
        return c;
    };
    const Copy before = copy(items);
    const std::uint64_t growths = items.growths();
    items.reserve(5000);
    CHECK(items.capacity() >= 5000);
    CHECK(items.growths() == growths + 1);
    CHECK(copy(items) == before); // max_depth's infinities compare equal; no column holds a NaN
    CHECK(items.places()[place].sx == 1.001);
    // room asked for that is there already: nothing done
    items.reserve(100);
    items.reserve(items.capacity());
    CHECK(items.growths() == growths + 1);

    // rows added within the room: the freed rows first (the last freed first), then new ones, no column moved
    const double* const xs = items.x().data();
    const std::uint32_t* const tiles_at = items.tile().data();
    const std::uint8_t* const alive_at = items.alive_rows().data();
    const std::size_t room = items.capacity();
    CHECK(items.add(spec(2000)) == 995);
    CHECK(items.add(spec(2001)) == 985);
    std::uint32_t i = 2002;
    while (items.live() < room) (void)items.add(spec(i++));
    CHECK(items.rows() == room);
    CHECK(items.capacity() == room);
    CHECK(items.growths() == growths + 1);
    CHECK(items.x().data() == xs);
    CHECK(items.tile().data() == tiles_at);
    CHECK(items.alive_rows().data() == alive_at);
    // the rows that were there are as they were (but the freed ones, in use again)
    for (std::uint32_t row = 0; row < 1000; ++row) {
        if (before.alive[row] == 0) continue;
        CHECK(items.x()[row] == before.x[row]);
        CHECK(items.order()[row] == before.order[row]);
        CHECK(items.place()[row] == before.place[row]);
        CHECK(items.flags()[row] == before.flags[row]);
        CHECK(items.slots(row, 0) == before.slots[row * scene::bands]);
    }
    // one row more than the room: every column grows at once, to twice the rows, and keeps its rows
    const Copy full = copy(items);
    const std::uint32_t over = items.add(spec(i));
    CHECK(over == room);
    CHECK(items.growths() == growths + 2);
    CHECK(items.capacity() >= 2 * room);
    items.remove(over);
    Copy after = copy(items);
    CHECK(after.rows == full.rows + 1);
    CHECK(after.live == full.live);
    after.x.resize(room);
    CHECK(after.x == full.x);
    after.tile.resize(room);
    CHECK(after.tile == full.tile);
    after.slots.resize(room * scene::bands);
    CHECK(after.slots == full.slots);
}

TEST_CASE("ranks take an item flagged for the app's map only in it, and one flagged for the renders' frames only "
          "outside it") {
    frame::Selectors selectors;
    const std::uint16_t kind = selectors.kind("building");
    selectors.set(kind, 300.0, 600.0, 1200.0);
    // three items in a row about the target: a railing's piece of the app's map's set, one of the renders' set, and
    // one of neither (drawn in both)
    const std::array<std::uint16_t, 3> flags{scene::item_flag::app, scene::item_flag::renders, 0};
    scene::ItemTable items;
    for (std::uint32_t i = 0; i < flags.size(); ++i) {
        const double x = (10.0 * i) - 10.0;
        items.add({.x = x,
                   .y = 1,
                   .z = 0,
                   .cut_x = x,
                   .cut_z = 0,
                   .order = scene::order_of(0, i),
                   .kind = kind,
                   .flags = flags.at(i),
                   .slots = {1, 1, 1, 1},
                   .min_depth = 0.8F,
                   .radius = 2.0F,
                   .tile = 1});
    }
    const view::Camera camera({.target = {0, 0, 0},
                               .yaw = 30.0,
                               .pitch = 45.0,
                               .dist = 100,
                               .fov = 36,
                               .width = 412,
                               .height = 916,
                               .cx = std::nullopt,
                               .cy = 440});
    for (const bool grounded : {false, true}) {
        CAPTURE(grounded);
        frame::Ranks ranks;
        ranks.update(items, camera, selectors, {.ground_slots = 100, .grounded = grounded});
        const auto ranked = [&](std::uint32_t row) {
            return std::ranges::find(ranks.order(), row) != ranks.order().end();
        };
        CHECK(ranked(0) == grounded);
        CHECK(ranked(1) == !grounded);
        CHECK(ranked(2));
        CHECK(ranks.order().size() == 2);
        CHECK((ranks.table()[grounded ? 1 : 0] == shaders::RANK_NONE));
    }
}

TEST_CASE("ranks leave out the items of the building a house stands in the place of, and mark the asked one's") {
    frame::Selectors selectors;
    const std::uint16_t kind = selectors.kind("building");
    selectors.set(kind, 300.0, 600.0, 1200.0);
    // three items in a row about the target: a building's own, a part's keyed by that building, and another building's
    const std::uint64_t asked = scene::owner_key(scene::owner_kind_area, 100);
    const std::uint64_t other = scene::owner_key(scene::owner_kind_area, 101);
    const std::array<std::uint64_t, 3> buildings{asked, asked, other};
    scene::ItemTable items;
    for (std::uint32_t i = 0; i < buildings.size(); ++i) {
        const double x = (10.0 * i) - 10.0;
        items.add({.x = x,
                   .y = 1,
                   .z = 0,
                   .cut_x = x,
                   .cut_z = 0,
                   .order = scene::order_of(0, i),
                   .kind = kind,
                   .slots = {1, 1, 1, 1},
                   .min_depth = 0.8F,
                   .radius = 2.0F,
                   .tile = 1,
                   .building = buildings.at(i)});
    }
    const view::Camera camera({.target = {0, 0, 0},
                               .yaw = 30.0,
                               .pitch = 45.0,
                               .dist = 100,
                               .fov = 36,
                               .width = 412,
                               .height = 916,
                               .cx = std::nullopt,
                               .cy = 440});
    frame::Ranks ranks;
    // asked about, its own building drawn: every item ranked, the asked building's two marked for the hatch
    ranks.update(items, camera, selectors, {.ground_slots = 100, .asked = asked, .hatched = true});
    CHECK(ranks.order().size() == 3);
    CHECK((ranks.table()[0] & shaders::RANK_ASKED) != 0U);
    CHECK((ranks.table()[1] & shaders::RANK_ASKED) != 0U);
    CHECK((ranks.table()[2] & shaders::RANK_ASKED) == 0U);
    // its house in its place: the building's items, its part's too, take no rank; the other building's keeps its own
    ranks.update(items, camera, selectors, {.ground_slots = 100, .asked = asked, .hatched = true, .replaced = asked});
    CHECK(ranks.order().size() == 1);
    CHECK(ranks.order()[0] == 2);
    CHECK(ranks.table()[0] == shaders::RANK_NONE);
    CHECK(ranks.table()[1] == shaders::RANK_NONE);
    CHECK(ranks.table()[2] != shaders::RANK_NONE);
    CHECK(ranks.slots() == 101);
    // and back
    ranks.update(items, camera, selectors, {.ground_slots = 100});
    CHECK(ranks.order().size() == 3);
}

TEST_CASE("an item's band and detail are the ranks' choice in double, which a float depth or threshold can miss") {
    // The camera looks north from 1,000 m south of the origin at street level: an item on the axis at z has depth
    // 1,000 − z. Two items lie just short of their kind's first threshold, where a float would put them past it: one
    // within a float step of 460 m (its depth rounds to 460.0f), one between win_d-like 412.3456789 m and that
    // threshold rounded to float.
    frame::Selectors selectors;
    const std::uint16_t walls = selectors.kind("walls");
    const std::uint16_t windows = selectors.kind("windows");
    selectors.set(walls, 460.0);
    selectors.set(windows, 412.3456789);
    const std::array<double, 1> wall_detail{460.0};
    const std::array<double, 1> window_detail{412.3456789};
    selectors.set_details(walls, wall_detail);
    selectors.set_details(windows, window_detail);
    scene::ItemTable items;
    auto add = [&items](double z, std::uint16_t kind) {
        return items.add({.x = 0,
                          .y = 4,
                          .z = z,
                          .offset = 0,
                          .cut_x = 0,
                          .cut_z = z,
                          .order = scene::order_of(0, static_cast<std::uint64_t>(items.rows())),
                          .kind = kind,
                          .flags = 0,
                          .slots = {7, 3, 1, 1},
                          .min_depth = 2.0F,
                          .radius = 5.0F,
                          .tile = 1});
    };
    const std::uint32_t wall = add(540.00001, walls);
    const std::uint32_t window = add(1000.0 - 412.345675, windows);
    const view::Camera camera({.target = {0, 0, 0},
                               .yaw = 0,
                               .pitch = 0,
                               .dist = 1000,
                               .fov = 36,
                               .width = 412,
                               .height = 916,
                               .cx = std::nullopt,
                               .cy = std::nullopt});
    frame::Ranks ranks;
    ranks.update(items, camera, selectors);
    for (const std::uint32_t row : {wall, window}) {
        REQUIRE(ranks.first_slot()[row] != frame::Ranks::none);
        const double depth = ranks.depth()[row];
        const std::uint16_t kind = items.kind()[row];
        CHECK(depth < selectors.thresholds(kind)[0]);
        // A float depth, or the threshold as the selector table holds it, would say band 1.
        const hlsl::float4 t = selectors.table()[kind];
        CHECK((static_cast<float>(depth) >= t.x || depth >= static_cast<double>(t.x)));
        CHECK(ranks.band()[row] == 0);
        CHECK(shaders::rank_detail(ranks.table()[row]) == 1U);
    }
    // The wall, at 460 m less a hair, is the farther: first in painter's order, its band-0 slots before the window's.
    CHECK(ranks.order().front() == wall);
    CHECK(shaders::rank_slot(ranks.table()[window]) == 7);
}

TEST_CASE("the screen layers of a camera and a theme: the 17 stops, the eye-level band, the sun, fin and the rain") {
    style::ThemeBlock th{};
    th.version = style::theme_block_version;
    th.flags = style::theme_flag::weather | style::theme_flag::wet | style::theme_flag::wet_set |
               style::theme_flag::cloud_shadows;
    th.haze_max = 0.5;
    th.cloud = 0.4;
    th.cloud_shadows = 0.6;
    th.wind = 23.0;
    th.sun_vector = {0.3, 0.5, -0.8124};
    const view::CameraSpec spec{
        .target = {0, 0, 0}, .yaw = 52, .pitch = 38, .dist = 430, .width = 412, .height = 916, .cy = 440};
    const view::Camera cam(spec);
    const view::Layers l =
        view::layers_of(cam, th, {.width = 412, .height = 916, .pitch = 38, .haze0 = 380, .haze1 = 800});
    CHECK(l.weather);
    CHECK_FALSE(l.eye);
    CHECK(l.haze.count == 17);
    CHECK(l.haze.y1 == 916);
    CHECK(l.haze.offsets[16] == 1.0);
    CHECK(l.rain_angle.value_or(-1) == 18); // int(23 · 0.8)
    // the composite's rain runs where it rains, never in a render's "front" layer
    CHECK((view::block_of(l, th, ~0U, 255).steps.x & shaders::COMPOSITE_RAIN) != 0U);
    view::Layers front = l;
    front.front = true;
    CHECK((view::block_of(front, th, ~0U, 255).steps.x & shaders::COMPOSITE_RAIN) == 0U);
    view::Layers dry = l;
    dry.rain_angle.reset();
    CHECK((view::block_of(dry, th, ~0U, 255).steps.x & shaders::COMPOSITE_RAIN) == 0U);
    CHECK(l.cloud_shadows());
    CHECK(l.cloud_shadow_cut == doctest::Approx(-7 * (0.62 - 0.6 * 0.3)));
    CHECK(l.draws_fin);
    CHECK_FALSE(l.clouds.has_value()); // the horizon is above the frame: no sky layer
    CHECK(l.horizon < 4);
    // A low camera sees its horizon: the sky layer's clouds, and the sun's glow where it reaches the frame.
    const view::Camera sky(
        {.target = {0, 0, 0}, .yaw = 52, .pitch = 12, .dist = 430, .width = 412, .height = 916, .cy = 440});
    const view::Layers ls = view::layers_of(sky, th, {.width = 412, .height = 916, .pitch = 12});
    CHECK(ls.horizon > 4);
    REQUIRE(ls.clouds.has_value());
    CHECK(ls.clouds.value_or(view::Clouds{}).t == doctest::Approx(0.62 - 0.4 * 0.25));
    CHECK(ls.sky_bottom == pymath::min(916.0, ls.horizon + 2));
    // At eye level: the 25-stop band around the horizon, no fin.
    const view::Camera low(
        {.target = {0, 1.6, 0}, .yaw = 52, .pitch = 4, .dist = 60, .width = 412, .height = 916, .cy = 440});
    const view::Layers e = view::layers_of(low, th, {.width = 412, .height = 916, .pitch = 4, .ground_y = 1.6});
    CHECK(e.eye);
    CHECK(e.haze.band);
    CHECK(e.haze.count == 25);
    CHECK_FALSE(e.draws_fin);
    CHECK_FALSE(e.cloud_shadows());
    // What the composite gets: the stops as the SVG prints them.
    const shaders::FrameLayers b = view::block_of(l, th, shaders::COMPOSITE_HAZE | shaders::COMPOSITE_VIGNETTE, 255);
    CHECK(b.steps.x == (shaders::COMPOSITE_HAZE | shaders::COMPOSITE_VIGNETTE));
    CHECK(b.steps.y == 255U);
    CHECK(b.haze.w == 17.0F);
    CHECK(static_cast<double>(b.haze_alphas[0].x) == doctest::Approx(view::decimals(l.haze.alphas[0], 3)));
    CHECK(b.vignette.x == doctest::Approx(0.2F));
    // The moment's weather over the screen where the style ladder thins it (LayerSettings::weather_gone): none gone
    // unless the setting says so, and then the layers' block carries how much.
    CHECK(b.vignette.y == 0.0F);
    const view::Layers thinned = view::layers_of(
        cam, th, {.width = 412, .height = 916, .pitch = 38, .haze0 = 380, .haze1 = 800, .weather_gone = 0.5});
    shaders::FrameLayers w = view::block_of(thinned, th, ~0U, 255);
    CHECK(w.vignette.y == 0.5F);
    CHECK(shaders::composite_weather_kept(b) == 4096);
    CHECK(shaders::composite_weather_kept(w) == 2048);
    CHECK(shaders::composite_kept(573, 4096) == 573);
    CHECK(shaders::composite_kept(573, 2048) == 287);
    CHECK(shaders::composite_kept(573, 0) == 0);
    for (int a = 0; a <= 4096; ++a) CHECK(shaders::composite_kept(a, 4096) == a);
    // A pixel under a cloud's shadow, a rain streak and the wash: with none of the weather gone as the steps draw it,
    // with all of it gone as without the three steps, to the level; between the two half way.
    const hlsl::float3 levels{120.0F, 150.0F, 180.0F};
    const std::uint32_t cloud = (0x80U << 24U) | (0x20U << 16U) | (0x28U << 8U) | 0x30U; // a shadow at half cover
    const auto finished = [&](float gone, std::uint32_t steps) {
        shaders::FrameLayers f = w;
        f.vignette.y = gone;
        f.steps.x = steps;
        f.haze.w = 0.0F; // no haze: the weather's steps alone
        return shaders::composite_steps_alphas(f, levels, cloud, 1500, 0, 600, 0, hlsl::uint3{0U, 0U, 0U});
    };
    const std::uint32_t weather = shaders::COMPOSITE_CLOUD_SHADOWS | shaders::COMPOSITE_RAIN | shaders::COMPOSITE_WASH;
    const hlsl::float3 whole = finished(0.0F, weather);
    const hlsl::float3 without = finished(0.0F, 0U);
    const hlsl::float3 gone = finished(1.0F, weather);
    const hlsl::float3 half = finished(0.5F, weather);
    CHECK(without.x == levels.x);
    CHECK(whole.x != without.x);
    CHECK(whole.z != without.z);
    for (const auto& [all, some, none] :
         {std::array{whole.x, half.x, without.x}, std::array{whole.y, half.y, without.y},
          std::array{whole.z, half.z, without.z}}) {
        CHECK(some >= std::min(all, none));
        CHECK(some <= std::max(all, none));
    }
    CHECK(half.x != whole.x);
    CHECK(gone.x == without.x);
    CHECK(gone.y == without.y);
    CHECK(gone.z == without.z);
    // beyond its ends the setting is its nearest end
    CHECK(shaders::composite_weather_kept(
              view::block_of(view::layers_of(cam, th, {.width = 412, .height = 916, .pitch = 38, .weather_gone = 3.0}),
                             th, ~0U, 255)) == 0);
    // The clouds' shadows on the ground, which the ladder's caps take sooner (LayerSettings::clouds_gone): their own
    // share in the block's vignette.z, none unless the setting says so; they keep what neither share takes, the larger;
    // the rain and the wash keep the weather's alone.
    const shaders::FrameLayers by_caps = view::block_of(
        view::layers_of(cam, th,
                        {.width = 412, .height = 916, .pitch = 38, .haze0 = 380, .haze1 = 800, .clouds_gone = 0.75}),
        th, ~0U, 255);
    CHECK(b.vignette.z == 0.0F);
    CHECK(w.vignette.z == 0.0F);
    CHECK(by_caps.vignette.y == 0.0F);
    CHECK(by_caps.vignette.z == 0.75F);
    CHECK(shaders::composite_clouds_kept(b) == 4096);
    CHECK(shaders::composite_clouds_kept(w) == 2048);
    CHECK(shaders::composite_weather_kept(by_caps) == 4096);
    CHECK(shaders::composite_clouds_kept(by_caps) == 1024);
    shaders::FrameLayers more_weather = by_caps;
    more_weather.vignette.y = 0.875F;
    CHECK(shaders::composite_clouds_kept(more_weather) == 512);
    // with none of the weather gone: the clouds' share none, as the steps drew it; whole, a shadow as without its step
    // and the rain and the wash as with none gone
    const auto clouds_gone = [&](float gone, std::uint32_t steps) {
        shaders::FrameLayers f = w;
        f.vignette.y = 0.0F;
        f.vignette.z = gone;
        f.steps.x = steps;
        f.haze.w = 0.0F;
        return shaders::composite_steps_alphas(f, levels, cloud, 1500, 0, 600, 0, hlsl::uint3{0U, 0U, 0U});
    };
    const hlsl::float3 none_gone = clouds_gone(0.0F, weather);
    const hlsl::float3 all_gone = clouds_gone(1.0F, shaders::COMPOSITE_CLOUD_SHADOWS);
    const hlsl::float3 rain_and_wash = clouds_gone(1.0F, shaders::COMPOSITE_RAIN | shaders::COMPOSITE_WASH);
    const hlsl::float3 whole_rain_and_wash = finished(0.0F, shaders::COMPOSITE_RAIN | shaders::COMPOSITE_WASH);
    CHECK(none_gone.x == whole.x);
    CHECK(none_gone.y == whole.y);
    CHECK(none_gone.z == whole.z);
    CHECK(all_gone.x == levels.x);
    CHECK(all_gone.y == levels.y);
    CHECK(all_gone.z == levels.z);
    CHECK(rain_and_wash.x == whole_rain_and_wash.x);
    CHECK(rain_and_wash.y == whole_rain_and_wash.y);
    CHECK(rain_and_wash.z == whole_rain_and_wash.z);
}
