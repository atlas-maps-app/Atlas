// The places shown by their own shapes on the ground (frame/Chosen.hpp's GroundShape; passes/Chosen.cpp), on the
// host's Vulkan at the Westerkerk home in the app's map over the bundled render packs (ATLAS_TILES_DIR), the ground
// and the buildings drawn as the registry draws them: a polygon of 240 m about the home's target with a hole of 70 m
// in it, and a line of two points 200 m beyond it. Where the finger's ray meets the street inside the polygon and out
// of its hole, its fill is drawn, over the roads it crosses (those the ground's pick names) as over the rest; in its
// hole, nothing; where a building that stands on it meets the ray first, the building as it was; along the line, the
// line. With nothing chosen again, the frame as it was. And the measured frame MapController's bounds come from: the
// chosen pass's draws and triangles at the app's bounds and at the core's, against today's frame and the budget.
#if !defined(__ANDROID__)

#include "base/pymath/PyMath.hpp"
#include "frame/Chosen.hpp"
#include "frame/Counters.hpp"
#include "frame/FrameBuilder.hpp"
#include "frame/PassRegistry.hpp"
#include "geometry/Ground.hpp"
#include "gpu/Frames.hpp"
#include "gpu/Offscreen.hpp"
#include "gpu/PipelineCache.hpp"
#include "passes/Chosen.hpp"
#include "passes/Ground.hpp"
#include "scene/House.hpp"
#include "scene/Pick.hpp"
#include "scene/World.hpp"
#include "style/CameraState.hpp"
#include "tests/base/require.hpp"
#include "tests/gpu/gpu_fixture.hpp"
#include "tests/ground/ground_draw.hpp"
#include "tests/ground/ground_support.hpp"
#include "tests/scene/pick_packs.hpp"
#include "tests/tiles/support.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace atlas;

namespace {

/// What the samples of one kind showed: how many, and how many of them the shapes changed.
struct Tally {
    std::size_t seen = 0;
    std::size_t changed = 0;

    void add(bool c) noexcept {
        ++seen;
        changed += c ? 1 : 0;
    }
    [[nodiscard]] double share() const noexcept {
        return seen == 0 ? 0.0 : static_cast<double>(changed) / static_cast<double>(seen);
    }
};

/// Whether pixel (x, y) of `a` differs from `b`'s by more than 2 levels in a channel.
[[nodiscard]] bool differs(const gpu::Pixels& a, const gpu::Pixels& b, std::uint32_t x, std::uint32_t y) noexcept {
    const std::size_t i = 4 * ((static_cast<std::size_t>(y) * a.width) + x);
    for (std::size_t k = 0; k < 3; ++k) {
        if (std::abs(static_cast<int>(a.rgba[i + k]) - static_cast<int>(b.rgba[i + k])) > 2) return true;
    }
    return false;
}

} // namespace

TEST_CASE("chosen ground: a shape on the ground lies over the roads it crosses and under the buildings standing on "
          "it, its hole open; a line of two points drawn") {
    const std::string dir = test::environment("ATLAS_TILES_DIR");
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the chosen shapes are not drawn over the bundled packs here");
        return;
    }
    auto session = test::open_session();
    if (!session) return;
    const gpu::Device& device = *session->device;
    auto cache = gpu::PipelineCache::open(device.handle(), device.facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value());
    // the ground, the buildings on it and the chosen shapes, in the registry's order, in the app's map
    constexpr std::array<std::string_view, 5> names{"composite", "frosted", "ground", "buildings", "chosen"};
    std::vector<std::unique_ptr<frame::Pass>> passes = frame::make_passes(names);
    const passes::Ground* ground = test::ground_of(passes);
    const passes::Chosen* chosen_pass = nullptr;
    for (const std::unique_ptr<frame::Pass>& p : passes) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): "chosen" is passes::Chosen
        if (p->name() == "chosen") chosen_pass = static_cast<const passes::Chosen*>(p.get());
    }
    ATLAS_REQUIRE(chosen_pass != nullptr);
    auto builder = frame::FrameBuilder::create(device, *cache, std::move(passes), {.steps = 0, .grounded = true});
    ATLAS_REQUIRE(builder.has_value());
    double now = 0;
    scene::WorldOptions world_options{.workers = 3, .sun = {.enabled = false}, .clock = [&now] { return now; }};
    auto world = scene::World::create(device, (*builder)->passes(), world_options);
    ATLAS_REQUIRE(world.has_value());
    for (const char* name : {"amsterdam", "grachten"}) {
        const std::filesystem::path path = std::filesystem::path(dir) / (std::string(name) + ".atlas");
        // set, the folder must hold the pack (CI sets it only where it does): one missing fails, not skips
        ATLAS_REQUIRE(std::filesystem::exists(path), "ATLAS_TILES_DIR has no " << path.string());
        ATLAS_REQUIRE(
            (*world)->store().add({.id = name, .kind = tiles::PackKind::bundled, .path = path.string()}).has_value());
    }
    (*world)->set_active("amsterdam");
    // the home in the app's map, without what moves or lies over the fills (ground_pick_vk_test's parts)
    namespace part = style::camera_part;
    style::CameraState camera = test::home_camera();
    camera.flags &= ~style::camera_flag::engine_mode;
    camera.parts = part::ground_lines | part::setts | part::ground_text | part::building_shadows | part::park_shadows |
                   part::cloud_shadows | part::water_light | part::lit_streets | part::wet_cores | part::lamp_pools |
                   part::lamp_halos | part::lamp_streaks | part::rain | part::golden_wash | part::canopy |
                   part::frosted;
    const style::ThemeBlock theme = test::sunny();

    // the shapes about the home's target: metres east and north of it
    const double kx = 111320.0 * pymath::cos(pymath::radians(camera.latitude));
    constexpr double kz = 110540.0;
    const auto place = [&](double east, double north) {
        return std::array<double, 2>{camera.latitude + (north / kz), camera.longitude + (east / kx)};
    };
    const auto square = [&](double east, double north, double half) {
        return std::vector<std::array<double, 2>>{place(east - half, north - half), place(east + half, north - half),
                                                  place(east + half, north + half), place(east - half, north + half)};
    };
    constexpr double outer = 120.0;    // the polygon's half-side, about the target
    constexpr double hole_east = 60.0; // its hole's middle, east of the target
    constexpr double hole = 35.0;      // the hole's half-side
    // the line: down the middle of the Keizersgracht's water ahead of the view, out of the polygon and on the frame
    // (its ends 156 and 52 dp from the top), on no building (data/ams/raw.json: water way 74080772, its banks 11 m
    // and more from the line, no building within 3 m of it); 114 m. Metres east and north of the target.
    // (200 m north of the target, east to west, it lay under houses or off the frame: 1 sample of it seen on CI.)
    constexpr std::array<double, 2> line_from{166.0, 96.0};
    constexpr std::array<double, 2> line_to{222.0, 196.0};
    frame::Chosen chosen;
    chosen.shapes.push_back({.key = 1,
                             .rings = {square(0.0, 0.0, outer), square(hole_east, 0.0, hole)},
                             .line = false,
                             .fill = 0x992E'5BFFU,
                             .stroke = 0,
                             .width_dp = 2.0F});
    chosen.shapes.push_back({.key = 2,
                             .rings = {{place(line_from[0], line_from[1]), place(line_to[0], line_to[1])}},
                             .line = true,
                             .fill = 0,
                             .stroke = 0xFFE0'402BU,
                             .width_dp = 12.0F});

    const auto inputs = [&](const frame::Chosen* c) {
        (*builder)->set_inputs({.camera = camera,
                                .theme = theme,
                                .seconds = 0,
                                .mode = frame::Mode::structural,
                                .scene = world->get(),
                                .chosen = c});
    };
    const vk::Extent2D extent{.width = camera.width_px, .height = camera.height_px};
    auto output = gpu::Offscreen::create(device, extent, 2);
    ATLAS_REQUIRE(output.has_value());
    const gpu::Configuration config{.config = gpu::FrameConfig::c,
                                    .route = gpu::Route::renderpass,
                                    .form = gpu::FrameForm::composite,
                                    .target = gpu::CompositeTarget::resolve};
    auto renderer = gpu::Renderer::create(device, **output, **builder, config);
    ATLAS_REQUIRE(renderer.has_value(), renderer.error().text());
    // `frames` frames; the world's clock moves only while the tiles settle (`settling`), so the frames after are alike
    int drawn = 0;
    const auto draw = [&](int frames, bool settling) -> std::optional<gpu::Pixels> {
        for (int k = 0; k < frames; ++k) {
            if (settling) now = static_cast<double>(drawn) * 0.05;
            ++drawn;
            auto report = (*renderer)->draw(0);
            if (!report) {
                MESSAGE("draw: " << report.error().text());
                return std::nullopt;
            }
            (*world)->residency().wait_idle();
        }
        (*renderer)->drain();
        auto packed = (*output)->read_packed((*output)->latest());
        if (!packed) return std::nullopt;
        return gpu::to_rgba8(*packed);
    };
    // every tile the cover wants built and faded in, nothing chosen
    inputs(nullptr);
    ATLAS_REQUIRE(draw(40, true).has_value(), "the home was not drawn");
    const std::optional<gpu::Pixels> today = draw(2, false);
    ATLAS_REQUIRE(today.has_value());
    // the shapes chosen: frames until the pass's pipelines are made, then the two that take and draw them
    inputs(&chosen);
    for (int n = 0; n < 300 && !chosen_pass->made(); ++n) {
        ATLAS_REQUIRE(draw(1, false).has_value());
        if (!chosen_pass->made()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ATLAS_REQUIRE(chosen_pass->made());
    const std::optional<gpu::Pixels> shown = draw(2, false);
    ATLAS_REQUIRE(shown.has_value());
    std::uint32_t pass_draws = 0;
    for (const frame::PassCounters& c : (*builder)->counters()) {
        if (c.pass() == "chosen") pass_draws = c.total().draws;
    }
    const frame::FrameState& state = (*builder)->state();
    ATLAS_REQUIRE(state.view.has_value());
    ATLAS_REQUIRE(state.ground_frame.has_value());
    const view::View& view = *state.view;
    const view::GroundFrame& f = *state.ground_frame;
    const view::Vec3 eye = view.camera().eye();
    const auto resident = (*world)->residency().resident();
    const std::vector<scene::PickPack> packs = test::pick_packs(resident);

    // the frame sampled, every 6 px on the line and in the hole, every 24 over the rest of the polygon (about 6,800
    // picks, each a decode of the tiles its ray may meet: every 6 px throughout, 48,000, took 7 minutes in release, 27
    // in debug, and past the job's 90 under TSan): where the ray meets the street, and the building it meets first, if
    // any. The hole keeps them all: houses stand before most of it, and 14 of the 170 or so that reach its street lie
    // on its north side, enough for a fault there alone to fail the hole's share; every 12 px left 2 of 40, and passed
    Tally street;    // the street inside the polygon, 3 m and more from its edges, out of its hole
    Tally roads;     // of those, the roads (the ground's pick: a road's or a big road's fill)
    Tally in_hole;   // the street inside the hole, 3 m and more from its edges
    Tally buildings; // a building first, where it is met inside the polygon, 3 m and more from its edges
    Tally along; // the canal (or a bridge over it) within 1.5 m of the line's middle (2.8 dp of its 6 dp half-width on
                 // the frame), 3 m and more from its ends
    const auto inside = [](double east, double north, double half, double margin) {
        return std::abs(east) <= half - margin && std::abs(north) <= half - margin;
    };
    const double line_east = line_to[0] - line_from[0];
    const double line_north = line_to[1] - line_from[1];
    const double line_length = std::sqrt((line_east * line_east) + (line_north * line_north));
    const auto on_the_line = [&](double east, double north) {
        const double e = east - line_from[0];
        const double n = north - line_from[1];
        const double along = ((e * line_east) + (n * line_north)) / line_length;
        const double across = std::abs((e * line_north) - (n * line_east)) / line_length;
        return across <= 1.5 && along >= 3.0 && along <= line_length - 3.0;
    };
    for (std::uint32_t y = 3; y < today->height; y += 6) {
        for (std::uint32_t x = 3; x < today->width; x += 6) {
            const double sx = static_cast<double>(x) + 0.5;
            const double sy = static_cast<double>(y) + 0.5;
            const view::Vec3 ray = scene::ray_of(view, sx, sy);
            if (!(ray.y < 0.0) || !(eye.y > 0.0)) continue;
            const double t = -eye.y / ray.y;
            const double lat = f.lat0 - ((eye.z + (t * ray.z)) / f.kz);
            const double lon = f.lon0 + ((eye.x + (t * ray.x)) / f.kx);
            const double east = (lon - camera.longitude) * kx;
            const double north = (lat - camera.latitude) * kz;
            const bool in_polygon = inside(east, north, outer, 0.0);
            const bool on_line = on_the_line(east, north);
            if (!in_polygon && !on_line) continue;
            const std::uint32_t every = on_line || inside(east - hole_east, north, hole, 3.0) ? 6 : 24;
            if ((x - 3) % every != 0 || (y - 3) % every != 0) continue;
            const bool changed = differs(*shown, *today, x, y);
            const auto building = scene::pick_building((*world)->store(), packs, f, eye, ray);
            if (building) {
                const double be = (building->longitude - camera.longitude) * kx;
                const double bn = (building->latitude - camera.latitude) * kz;
                if (inside(be, bn, outer, 3.0) && !inside(be - hole_east, bn, hole, -3.0)) buildings.add(changed);
                continue;
            }
            if (on_line) {
                along.add(changed);
                continue;
            }
            if (!inside(east, north, outer, 3.0)) continue;
            if (inside(east - hole_east, north, hole, 3.0)) {
                in_hole.add(changed);
                continue;
            }
            if (inside(east - hole_east, north, hole, -3.0)) continue; // about the hole's edge
            street.add(changed);
            const auto met = ground->pick(state, sx, sy);
            if (met && met->what == scene::PickedGround::What::fill &&
                (met->kind == geometry::FillKind::road || met->kind == geometry::FillKind::big)) {
                roads.add(changed);
            }
        }
    }
    // nothing chosen again
    inputs(nullptr);
    const std::optional<gpu::Pixels> again = draw(2, false);
    ATLAS_REQUIRE(again.has_value());
    std::size_t differ = 0;
    for (std::uint32_t y = 0; y < today->height; ++y) {
        for (std::uint32_t x = 0; x < today->width; ++x) differ += differs(*again, *today, x, y) ? 1 : 0;
    }
    MESSAGE(std::format("chosen ground, {} draws: the street in the polygon {} of {} changed, its roads {} of {}; its "
                        "hole {} of {}; the buildings on it {} of {}; along the line {} of {}; nothing chosen again, "
                        "{} pixels differ",
                        pass_draws, street.changed, street.seen, roads.changed, roads.seen, in_hole.changed,
                        in_hole.seen, buildings.changed, buildings.seen, along.changed, along.seen, differ));
    if (const std::string out = test::environment("ATLAS_CHOSEN_PPM"); !out.empty()) {
        test::write_ppm(*today, std::filesystem::path(out) / "chosen-ground-before.ppm");
        test::write_ppm(*shown, std::filesystem::path(out) / "chosen-ground.ppm");
    }
    CHECK(pass_draws >= 2);
    CHECK(street.seen >= 200);
    CHECK(street.share() >= 0.9);
    CHECK(roads.seen >= 30);
    CHECK(roads.share() >= 0.9);
    CHECK(in_hole.seen >= 20);
    CHECK(in_hole.share() <= 0.05);
    CHECK(buildings.seen >= 200);
    CHECK(buildings.share() <= 0.08);
    CHECK(along.seen >= 20);
    CHECK(along.share() >= 0.85);
    CHECK(differ * 1000 <= static_cast<std::size_t>(today->width) * today->height);
    renderer->reset();
}

TEST_CASE("chosen ground: the measured frame the bounds come from: the chosen pass's draws and triangles at the app's "
          "bounds and at the core's, against today's frame and the budget; at the core's, under each look, every shape "
          "counted as shown drawn whole") {
    // MapController's bounds (ShapeBounds: 16 buildings, 4096 points of ground shapes) from a measured frame: the
    // Westerkerk home in the app's map with every pass of the registry, the buildings the view shows chosen (the first
    // one chosen, the rest listed) and ground shapes of that many points (a park's ring and a street's run of 96); and
    // at the core's own bounds (frame::Chosen's 64 and 16384). The counts are said for the report; at the app's bounds
    // the pass draws a few draws and a tenth of a moving frame's budget of triangles at most, and the frame stays
    // within the budget where today's does. At the core's bounds, where the buffers cannot hold it all, under each of
    // the three looks (the rim; the rim and the tint; with the glow, at night), a shape counts as shown (its pin gives
    // way) only where all the corners and segments its look asks for are in the pass's buffers: never neither
    const std::string dir = test::environment("ATLAS_TILES_DIR");
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the chosen shapes are not measured over the bundled packs here");
        return;
    }
    auto session = test::open_session();
    if (!session) return;
    const gpu::Device& device = *session->device;
    auto cache = gpu::PipelineCache::open(device.handle(), device.facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value());
    std::vector<std::unique_ptr<frame::Pass>> passes = frame::make_passes();
    const passes::Chosen* chosen_pass = nullptr;
    for (const std::unique_ptr<frame::Pass>& p : passes) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): "chosen" is passes::Chosen
        if (p->name() == "chosen") chosen_pass = static_cast<const passes::Chosen*>(p.get());
    }
    ATLAS_REQUIRE(chosen_pass != nullptr);
    auto builder = frame::FrameBuilder::create(device, *cache, std::move(passes), {.steps = 0, .grounded = true});
    ATLAS_REQUIRE(builder.has_value());
    double now = 0;
    scene::WorldOptions world_options{.workers = 3, .sun = {.enabled = false}, .clock = [&now] { return now; }};
    auto world = scene::World::create(device, (*builder)->passes(), world_options);
    ATLAS_REQUIRE(world.has_value());
    for (const char* name : {"amsterdam", "grachten"}) {
        const std::filesystem::path path = std::filesystem::path(dir) / (std::string(name) + ".atlas");
        ATLAS_REQUIRE(std::filesystem::exists(path), "ATLAS_TILES_DIR has no " << path.string());
        ATLAS_REQUIRE(
            (*world)->store().add({.id = name, .kind = tiles::PackKind::bundled, .path = path.string()}).has_value());
    }
    (*world)->set_active("amsterdam");
    style::CameraState camera = test::home_camera();
    camera.flags &= ~style::camera_flag::engine_mode;
    style::ThemeBlock theme = test::sunny();
    const double kx = 111320.0 * pymath::cos(pymath::radians(camera.latitude));
    constexpr double kz = 110540.0;
    const auto place = [&](double east, double north) {
        return std::array<double, 2>{camera.latitude + (north / kz), camera.longitude + (east / kx)};
    };
    std::span<const std::shared_ptr<const scene::Outline>> drawn_outlines;
    const auto inputs = [&](const frame::Chosen* c) {
        (*builder)->set_inputs({.camera = camera,
                                .theme = theme,
                                .seconds = 0,
                                .mode = frame::Mode::structural,
                                .scene = world->get(),
                                .chosen = c,
                                .outlines = drawn_outlines});
    };
    const vk::Extent2D extent{.width = camera.width_px, .height = camera.height_px};
    auto output = gpu::Offscreen::create(device, extent, 2);
    ATLAS_REQUIRE(output.has_value());
    const gpu::Configuration config{.config = gpu::FrameConfig::c,
                                    .route = gpu::Route::renderpass,
                                    .form = gpu::FrameForm::composite,
                                    .target = gpu::CompositeTarget::resolve};
    auto renderer = gpu::Renderer::create(device, **output, **builder, config);
    ATLAS_REQUIRE(renderer.has_value(), renderer.error().text());
    int frames_drawn = 0;
    const auto draw = [&](int frames, bool settling) {
        for (int k = 0; k < frames; ++k) {
            if (settling) now = static_cast<double>(frames_drawn) * 0.05;
            ++frames_drawn;
            auto report = (*renderer)->draw(0);
            ATLAS_REQUIRE_OR_RETURN(false, report.has_value(), report.error().text());
            (*world)->residency().wait_idle();
        }
        (*renderer)->drain();
        return true;
    };
    const auto pass_count = [&]() {
        for (const frame::PassCounters& c : (*builder)->counters()) {
            if (c.pass() == "chosen") return c.total();
        }
        return frame::Count{};
    };
    inputs(nullptr);
    ATLAS_REQUIRE(draw(40, true));
    ATLAS_REQUIRE(draw(2, false));
    const frame::Count today = (*builder)->total();
    const std::string today_over = frame::over_budget(today);
    // the buildings the view shows, as a long press picks them, each once, up to the core's bound
    const frame::FrameState& state = (*builder)->state();
    ATLAS_REQUIRE(state.view.has_value());
    ATLAS_REQUIRE(state.ground_frame.has_value());
    const auto resident = (*world)->residency().resident();
    const std::vector<scene::PickPack> packs = test::pick_packs(resident);
    std::vector<std::shared_ptr<const scene::Outline>> outlines;
    std::vector<std::int64_t> met;
    for (int row = 1; row < 40 && outlines.size() < frame::Chosen::max_buildings; ++row) {
        for (int col = 1; col < 20 && outlines.size() < frame::Chosen::max_buildings; ++col) {
            const double x = static_cast<double>(camera.width_px) * col / 20.0;
            const double y = static_cast<double>(camera.height_px) * row / 40.0;
            const auto picked = scene::pick_building((*world)->store(), packs, *state.ground_frame,
                                                     state.view->camera().eye(), scene::ray_of(*state.view, x, y));
            if (!picked || std::ranges::find(met, picked->id) != met.end()) continue;
            met.push_back(picked->id);
            const scene::ResidentTile* from = scene::house_tile(resident, picked->id);
            if (from == nullptr) continue;
            auto outline = scene::outline_of((*world)->store(), *from, picked->id, picked->relation);
            if (outline) outlines.push_back(std::move(outline));
        }
    }
    ATLAS_REQUIRE(outlines.size() >= 16);
    // `buildings` of them and ground shapes of `points` points: a park's ring 100 m about the target and a street's
    // run of 96 points 200 m beyond it
    const auto chosen_of = [&](std::size_t buildings, std::size_t points) {
        frame::Chosen c;
        for (std::size_t i = 0; i < buildings && i < outlines.size(); ++i) {
            c.buildings.push_back({.key = static_cast<std::uint32_t>(100 + i),
                                   .id = outlines[i]->id,
                                   .relation = outlines[i]->relation,
                                   .rgb = 0x2E5BFFU,
                                   .listed = i > 0});
        }
        constexpr std::size_t run_points = 96;
        const std::size_t ring_points = points - run_points;
        std::vector<std::array<double, 2>> ring;
        ring.reserve(ring_points);
        for (std::size_t k = 0; k < ring_points; ++k) {
            const double a = 2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(ring_points);
            ring.push_back(place(100.0 * pymath::cos(a), 100.0 * pymath::sin(a)));
        }
        std::vector<std::array<double, 2>> run;
        for (std::size_t k = 0; k < run_points; ++k) {
            const double t = static_cast<double>(k) / static_cast<double>(run_points - 1);
            run.push_back(place(-170.0 + (340.0 * t), 200.0 + (k % 2 == 0 ? 0.0 : 4.0)));
        }
        c.shapes.push_back({.key = 1,
                            .rings = {std::move(ring)},
                            .line = false,
                            .fill = 0x662E'5BFFU,
                            .stroke = 0xFF2E'5BFFU,
                            .width_dp = 2.0F});
        c.shapes.push_back(
            {.key = 2, .rings = {std::move(run)}, .line = true, .fill = 0, .stroke = 0xFFE0'402BU, .width_dp = 6.0F});
        return c;
    };
    struct Measured {
        std::size_t buildings = 0;
        std::size_t points = 0;
        frame::Count pass;
        frame::Count frame;
        std::size_t shown = 0;
    };
    struct Case {
        std::size_t buildings = 0;
        std::size_t points = 0;
        std::uint32_t look = 0;
        bool night = false;
    };
    constexpr std::uint32_t rim = frame::chosen_look::rim;
    constexpr std::uint32_t tint = frame::chosen_look::tint;
    constexpr std::uint32_t glow = frame::chosen_look::glow;
    constexpr std::size_t most = frame::Chosen::max_buildings;
    constexpr std::size_t most_points = frame::Chosen::max_points;
    std::vector<Measured> measured;
    for (const Case& k : {Case{.buildings = 16, .points = 4096, .look = rim | tint, .night = false},
                          Case{.buildings = most, .points = most_points, .look = rim | tint, .night = false},
                          Case{.buildings = most, .points = most_points, .look = rim, .night = false},
                          Case{.buildings = most, .points = most_points, .look = rim | tint | glow, .night = true}}) {
        frame::Chosen c = chosen_of(k.buildings, k.points);
        c.look = k.look;
        theme = test::sunny();
        if (k.night) theme.flags |= style::theme_flag::night;
        drawn_outlines = std::span(outlines).first(std::min(k.buildings, outlines.size()));
        inputs(&c);
        for (int n = 0; n < 300 && !chosen_pass->made(); ++n) {
            ATLAS_REQUIRE(draw(1, false));
            if (!chosen_pass->made()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        ATLAS_REQUIRE(chosen_pass->made());
        ATLAS_REQUIRE(draw(2, false));
        const frame::ChosenShown* shown = (*builder)->state().chosen_shown;
        ATLAS_REQUIRE(shown != nullptr);
        // each shape counted as shown, drawn whole: all its look asked of the buffers is in them
        const std::span<const passes::Chosen::Gathered> gathered = chosen_pass->gathered();
        std::size_t whole = 0;
        std::vector<std::string> not_whole;
        for (const frame::ShownShape& sh : shown->shapes) {
            const auto g = std::ranges::find(gathered, sh.key, &passes::Chosen::Gathered::key);
            if (g != gathered.end() && g->wanted > 0 && g->put == g->wanted) {
                ++whole;
            } else if (g != gathered.end()) {
                not_whole.push_back(std::format("{} ({} of {})", sh.key, g->put, g->wanted));
            } else {
                not_whole.push_back(std::format("{} (not gathered)", sh.key));
            }
        }
        std::size_t left_out = 0;
        for (const passes::Chosen::Gathered& g : gathered) left_out += g.put < g.wanted ? 1 : 0;
        measured.push_back({.buildings = c.buildings.size(),
                            .points = k.points,
                            .pass = pass_count(),
                            .frame = (*builder)->total(),
                            .shown = shown->shapes.size()});
        const Measured& m = measured.back();
        MESSAGE(std::format(
            "{} buildings and {} points chosen, look {}{}: the chosen pass {}; {} shapes shown, {} of them drawn "
            "whole{}; {} shapes not whole in the buffers; the frame {} (today's {}){}",
            m.buildings, m.points, k.look, k.night ? " at night" : "", frame::text_of(m.pass), m.shown, whole,
            not_whole.empty() ? std::string() : std::format(", shown but not whole: {}", not_whole.size()), left_out,
            frame::text_of(m.frame), frame::text_of(today),
            frame::over_budget(m.frame).empty() ? std::string() : "; over the budget: " + frame::over_budget(m.frame)));
        for (const std::string& n : not_whole) MESSAGE("shown but not whole: shape " << n);
        CHECK(not_whole.empty());
        CHECK(whole >= 1);
    }
    inputs(nullptr);
    drawn_outlines = {};
    ATLAS_REQUIRE(draw(2, false));
    ATLAS_REQUIRE(measured.size() == 4);
    const Measured& app = measured.front();
    CHECK(app.buildings == 16);
    // the app's bounds drawn as the branch first measured them (CI's run 47973558186, every shard alike)
    CHECK(app.pass.draws == 4);
    CHECK(app.pass.triangles == 14186);
    CHECK(app.pass.triangles <= frame::Budget{}.triangles / 10);
    CHECK(app.shown >= 2);
    if (today_over.empty()) CHECK(frame::over_budget(app.frame).empty());
    renderer->reset();
}

#endif
