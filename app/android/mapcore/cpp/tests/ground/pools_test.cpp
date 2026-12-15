// A street lamp's pool on the picture as the map turns (passes/Pools.cpp's pool_of): a lamp at the camera's target
// is seen alike from every side, so its pool is as high at every bearing; and with north up the pool is the port's
// (amsterdam.py's ry 10 m along z) to the bit. An open place's pool on the ground (passes/Shopfronts.cpp's
// open_pool_of, amsterdam.py's `openpool` of 11 m) likewise.
#include "passes/Ground.hpp"
#include "passes/Shopfronts.hpp"
#include "tests/base/require.hpp"
#include "view/Camera.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>

using namespace atlas;

namespace {

/// The camera at the map's pitch 52° (the engine's 38° down) from 430 m on S1's 412 × 916 dp, its principal point
/// 440 dp down, at `bearing`, looking at `target`.
[[nodiscard]] view::Camera turned(view::Vec3 target, double bearing) {
    return view::Camera(view::CameraSpec{
        .target = target, .yaw = bearing, .pitch = 38.0, .dist = 430.0, .width = 412.0, .height = 916.0, .cy = 440.0});
}

[[nodiscard]] std::uint64_t bits(double v) { return std::bit_cast<std::uint64_t>(v); }

} // namespace

TEST_CASE("ground: a lamp's pool is as high at every bearing, and with north up it is the port's to the bit") {
    const geometry::P2 at{.x = 123.4, .z = -567.8};
    const view::Vec3 target{at.x, 0.0, at.z};
    const view::Camera up = turned(target, 0.0);
    const std::optional<passes::LampPool> north = passes::pool_of(up, at);
    ATLAS_REQUIRE(north.has_value());
    // north up: the port's pool, its height that of the point 10 m along z
    const view::Vec3 c = up.cam(target);
    const view::Vec2 p = up.pc(c);
    const std::optional<view::Vec2> q = up.proj({at.x, 0.0, at.z + 10.0});
    ATLAS_REQUIRE(q.has_value());
    CHECK(bits(north->cx) == bits(p.x));
    CHECK(bits(north->cy) == bits(p.y));
    CHECK(bits(north->rx) == bits((10.0 * up.focal()) / c.z));
    CHECK(bits(north->ry) == bits(std::max(0.6, std::abs(q->y - p.y))));
    for (const double bearing : {90.0, 180.0, 37.0}) {
        const std::optional<passes::LampPool> pool = passes::pool_of(turned(target, bearing), at);
        ATLAS_REQUIRE(pool.has_value());
        INFO("at bearing " << bearing << " the pool is " << pool->ry << " px high, north up " << north->ry);
        CHECK(std::abs(pool->ry - north->ry) <= 0.01);
    }
    // turned, it is the eye's and not the port's, whose 10 m along z (amsterdam.py:812) lie flatter; its centre and
    // width are the port's still
    for (const double bearing : {90.0, 37.0}) {
        const view::Camera cam = turned(target, bearing);
        const std::optional<passes::LampPool> pool = passes::pool_of(cam, at);
        const std::optional<view::Vec2> along = cam.proj({at.x, 0.0, at.z + 10.0});
        ATLAS_REQUIRE(pool.has_value());
        ATLAS_REQUIRE(along.has_value());
        const view::Vec3 foot = cam.cam(target);
        const double port = std::max(0.6, std::abs(along->y - cam.pc(foot).y));
        INFO("at bearing " << bearing << " the port's pool is " << port << " px high, the eye's " << pool->ry);
        CHECK(bits(pool->cx) == bits(cam.pc(foot).x));
        CHECK(bits(pool->rx) == bits((10.0 * cam.focal()) / foot.z));
        CHECK(std::abs(port - pool->ry) > 1.0);
    }
}

TEST_CASE("ground: an open place's pool is as high at every bearing, and with north up it is the port's to the bit") {
    const double x = 123.4;
    const double z = -567.8;
    const view::Vec3 target{x, 0.0, z};
    const view::Camera up = turned(target, 0.0);
    const passes::PoolShape north = passes::open_pool_of(up, x, z);
    // north up: the port's pool, its height that of the point 11 m along z, both at y .05
    const view::Vec3 g0 = up.cam({x, 0.05, z});
    const view::Vec2 pg = up.pc(g0);
    const std::optional<view::Vec2> qg = up.proj({x, 0.05, z + 11.0});
    ATLAS_REQUIRE(qg.has_value());
    CHECK(bits(north.cx) == bits(pg.x));
    CHECK(bits(north.cy) == bits(pg.y));
    CHECK(bits(north.rx) == bits((11.0 * up.focal()) / g0.z));
    CHECK(bits(north.ry) == bits(std::max(1.0, std::abs(qg->y - pg.y))));
    for (const double bearing : {90.0, 180.0, 37.0}) {
        const passes::PoolShape pool = passes::open_pool_of(turned(target, bearing), x, z);
        INFO("at bearing " << bearing << " the open place's pool is " << pool.ry << " px high, north up " << north.ry);
        CHECK(std::abs(pool.ry - north.ry) <= 0.01);
    }
    // turned, it is the eye's and not the port's, whose 11 m along z (amsterdam.py:862) lie flatter; its centre and
    // width are the port's still
    for (const double bearing : {90.0, 37.0}) {
        const view::Camera cam = turned(target, bearing);
        const passes::PoolShape pool = passes::open_pool_of(cam, x, z);
        const std::optional<view::Vec2> along = cam.proj({x, 0.05, z + 11.0});
        ATLAS_REQUIRE(along.has_value());
        const view::Vec3 foot = cam.cam({x, 0.05, z});
        const double port = std::max(1.0, std::abs(along->y - cam.pc(foot).y));
        INFO("at bearing " << bearing << " the port's open pool is " << port << " px high, the eye's " << pool.ry);
        CHECK(bits(pool.cx) == bits(cam.pc(foot).x));
        CHECK(bits(pool.rx) == bits((11.0 * cam.focal()) / foot.z));
        CHECK(std::abs(port - pool.ry) > 1.0);
    }
}
