// The fact at the camera's target (scene/AtTarget.hpp, loadfacts part 4): what the frame drew at the L14 place under
// it, what it wanted there and lacked, and the reach the place's depth fell in, from what the frame saw; and the int
// the presented upcall carries it in, bit for bit as Kotlin's AtTarget reads it (EdgeTest pins the same ints).
#include "scene/AtTarget.hpp"
#include "scene/WorldTiles.hpp"

#include <doctest/doctest.h>

#include <cstdint>

using namespace atlas;
using scene::TargetDrawn;
using scene::TargetReach;
using scene::TargetWants;

TEST_CASE("the fact at the target: a window drawn 10 km deep with no levels is drawn, and nothing is wanted there") {
    // window 8414's own tile planned and resident at 10 km of depth (the cover draws a place without levels to its
    // 12 km), no level wanted: the cover's reach, not the windows'
    const scene::AtTarget a = scene::at_target(
        {.planned = 14, .fine = 14, .resident = true, .depth = 10'000.0, .distance = 10'000.0, .cover_far = 20'000.0});
    CHECK(a.known);
    CHECK(a.drawn == TargetDrawn::window);
    CHECK_FALSE(a.stand_in);
    CHECK(a.wants == TargetWants::nothing);
    CHECK(a.reach == TargetReach::levels);
    CHECK(a.depth == 10'000.0);
    CHECK(a.packed() == (1 | (3 << 1) | (1 << 6)));
}

TEST_CASE("the fact at the target: a place 6 km deep with no window has none wanted, in the cover's reach") {
    // Lille from 6 km: no pack has the place, no world on the phone, beyond the windows' 4.7 km: nothing drawn,
    // nothing wanted, a nearer view would want its window
    const scene::AtTarget a = scene::at_target({.depth = 6'000.0, .distance = 6'000.0, .cover_far = 12'000.0});
    CHECK(a.drawn == TargetDrawn::nothing);
    CHECK(a.wants == TargetWants::nothing);
    CHECK(a.reach == TargetReach::levels);
    CHECK(a.packed() == (1 | (1 << 6)));
}

TEST_CASE("the fact at the target: within the windows' reach a wanted window is wanted, whatever stands in") {
    const scene::AtTarget nothing =
        scene::at_target({.window_wanted = true, .depth = 1'600.0, .distance = 1'600.0, .cover_far = 12'000.0});
    CHECK(nothing.drawn == TargetDrawn::nothing);
    CHECK(nothing.wants == TargetWants::window);
    CHECK(nothing.reach == TargetReach::windows);
    CHECK(nothing.packed() == (1 | (2 << 4)));
    // the frame cell's L12 drawn there meanwhile, resident; or still coming (it stands in for nothing yet)
    const scene::AtTarget level = scene::at_target(
        {.planned = 12, .fine = 14, .resident = true, .window_wanted = true, .depth = 1'600.0, .distance = 1'600.0});
    CHECK(level.drawn == TargetDrawn::level);
    CHECK(level.wants == TargetWants::window);
    CHECK_FALSE(level.stand_in);
    const scene::AtTarget coming = scene::at_target({.planned = 12, .fine = 14, .window_wanted = true});
    CHECK(coming.drawn == TargetDrawn::level);
    CHECK(coming.stand_in);
    CHECK(coming.packed() == (1 | (2 << 1) | (1 << 3) | (2 << 4)));
    // the world under the cover where no country's levels are
    const scene::AtTarget world = scene::at_target({.world = true, .window_wanted = true, .depth = 2'000.0});
    CHECK(world.drawn == TargetDrawn::world);
    CHECK(world.wants == TargetWants::window);
}

TEST_CASE("the fact at the target: a level wanted counts only where it is finer than what is drawn") {
    // nothing or the world drawn: the level is what the place lacks
    CHECK(scene::at_target({.level_wanted = 12, .depth = 9'000.0, .distance = 9'000.0}).wants == TargetWants::level);
    CHECK(scene::at_target({.world = true, .level_wanted = 13, .depth = 9'000.0}).wants == TargetWants::level);
    // the place's L12 drawn, its L13 wanted: finer, so lacking
    CHECK(scene::at_target({.planned = 12, .fine = 14, .resident = true, .level_wanted = 13}).wants ==
          TargetWants::level);
    // the place's own window drawn, or its L13 drawn while the L12 under every view comes: drawn, nothing lacking
    CHECK(scene::at_target({.planned = 14, .fine = 14, .resident = true, .level_wanted = 12}).wants ==
          TargetWants::nothing);
    CHECK(scene::at_target({.planned = 13, .fine = 14, .resident = true, .level_wanted = 12}).wants ==
          TargetWants::nothing);
    // the window wanted is finer than any level
    CHECK(scene::at_target({.window_wanted = true, .level_wanted = 12}).wants == TargetWants::window);
}

TEST_CASE("the fact at the target: the reaches, the windows' to their depth, the world's beyond the cover or its "
          "start") {
    const auto reach = [](double depth, double distance, double far) {
        return scene::at_target({.depth = depth, .distance = distance, .windows_reach = 4'700.0, .cover_far = far})
            .reach;
    };
    CHECK(reach(4'700.0, 4'700.0, 12'000.0) == TargetReach::windows);
    CHECK(reach(4'701.0, 4'701.0, 12'000.0) == TargetReach::levels);
    CHECK(reach(12'000.0, 9'000.0, 12'000.0) == TargetReach::levels);
    CHECK(reach(12'001.0, 9'000.0, 12'000.0) == TargetReach::world);
    // beyond the world's start the world draws, however far the cover reaches
    CHECK(reach(scene::world_from, scene::world_from, 30'000.0) == TargetReach::levels);
    CHECK(reach(scene::world_from + 1.0, scene::world_from + 1.0, 30'000.0) == TargetReach::world);
    // the world drawn there: drawn, whatever the reach
    const scene::AtTarget far = scene::at_target({.world = true, .depth = 20'000.0, .distance = 20'000.0});
    CHECK(far.drawn == TargetDrawn::world);
    CHECK(far.wants == TargetWants::nothing);
    CHECK(far.reach == TargetReach::world);
    CHECK(far.packed() == (1 | (1 << 1) | (2 << 6)));
}

TEST_CASE("the fact at the target: before any frame it is unknown, and its int 0") {
    const scene::AtTarget none{};
    CHECK_FALSE(none.known);
    CHECK(none.packed() == 0);
    // nothing drawn, nothing wanted, within the windows' reach (Kotlin's MapPlace reads WINDOWS): known, so never 0
    const scene::AtTarget odd = scene::at_target({.depth = 1'000.0, .distance = 1'000.0});
    CHECK(odd.drawn == TargetDrawn::nothing);
    CHECK(odd.wants == TargetWants::nothing);
    CHECK(odd.reach == TargetReach::windows);
    CHECK(odd.packed() == 1);
}
