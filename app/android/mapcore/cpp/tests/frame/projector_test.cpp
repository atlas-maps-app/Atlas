// The vertex stage on the CPU (view/Projector.hpp): the projector puts a point where the camera's double maths does,
// within the float camera's error, snapped as '%.1f' prints at rest.
#include "view/Camera.hpp"
#include "view/Projector.hpp"
#include "view/Snap.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>

using namespace atlas;

TEST_CASE("the projector puts points where the vertex stage does, snapped as '%.1f' prints at rest") {
    const view::View v({.target = {120, 0, -340},
                        .yaw = 52,
                        .pitch = 38,
                        .dist = 430,
                        .fov = 36,
                        .width = 412,
                        .height = 916,
                        .cx = std::nullopt,
                        .cy = 440},
                       {.density = 1080.0 / 412.0, .width_px = 1080, .height_px = 2400, .quarter_turns = 0});
    const view::Projector moving(v.block(false, false, 0));
    const view::Projector resting(v.block(true, false, 0));
    CHECK_FALSE(moving.rests());
    CHECK(resting.rests());
    const view::Vec3 origin{0, 0, -1024};
    const shaders::TilePlace place = v.tile_place(origin, 1.0, 1.0);
    double worst = 0;
    std::size_t near = 0;
    std::size_t checked = 0;
    for (int i = 0; i <= 40; ++i) {
        for (int j = 0; j <= 40; ++j) {
            const hlsl::float3 local{static_cast<float>(i) * 25.0F, static_cast<float>(j % 7) * 6.0F,
                                     static_cast<float>(j) * 25.0F};
            const view::Vec3 world{origin.x + static_cast<double>(local.x), static_cast<double>(local.y),
                                   origin.z + static_cast<double>(local.z)};
            const auto want = v.camera().proj(world);
            const auto got = moving.css(place, local);
            if (!want || !got) {
                near += (!want && !got) ? 1U : 0U;
                continue;
            }
            // Within the frame and a frame around it, the float camera keeps a few thousandths of a pixel.
            if (want->x < -412 || want->x > 824 || want->y < -916 || want->y > 1832) continue;
            worst = std::max({worst, std::fabs(static_cast<double>(got->x) - want->x),
                              std::fabs(static_cast<double>(got->y) - want->y)});
            const auto snapped = resting.css(place, local);
            CHECK(snapped.has_value());
            const view::Point s = snapped.value_or(view::Point{.x = -1.0F, .y = -1.0F});
            CHECK(s.x == view::snap_tenth(got->x));
            CHECK(s.y == view::snap_tenth(got->y));
            ++checked;
        }
    }
    CHECK(checked > 500);
    CHECK(worst < 2e-3);
    MESSAGE(checked << " points: the float camera within " << worst << " CSS px of the double one; " << near
                    << " behind the near plane for both");
}
