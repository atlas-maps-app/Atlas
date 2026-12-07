// What a frame has at the camera's target (scene/AtTarget.hpp).
#include "scene/AtTarget.hpp"

#include "scene/WorldTiles.hpp"

#include <cstdint>

namespace atlas::scene {

std::int32_t AtTarget::packed() const noexcept {
    if (!known) return 0;
    const auto bits = 1U | (static_cast<std::uint32_t>(drawn) << 1U) | (stand_in ? 1U << 3U : 0U) |
                      (static_cast<std::uint32_t>(wants) << 4U) | (static_cast<std::uint32_t>(reach) << 6U);
    return static_cast<std::int32_t>(bits);
}

AtTarget at_target(const TargetSeen& seen) noexcept {
    AtTarget a{.known = true, .depth = seen.depth};
    if (seen.planned) {
        a.drawn = *seen.planned >= seen.fine ? TargetDrawn::window : TargetDrawn::level;
        a.stand_in = !seen.resident;
    } else if (seen.world) {
        a.drawn = TargetDrawn::world;
    }
    // a level wanted counts where it is finer than what is drawn: none over the place's own tile, and a coarser one
    // than the level drawn is the picture's (a place's coarsest kept under it), not what the place lacks
    const bool level_lacking =
        seen.level_wanted && (a.drawn == TargetDrawn::nothing || a.drawn == TargetDrawn::world ||
                              (a.drawn == TargetDrawn::level && seen.planned && *seen.planned < *seen.level_wanted));
    if (seen.window_wanted) {
        a.wants = TargetWants::window;
    } else if (level_lacking) {
        a.wants = TargetWants::level;
    }
    if (seen.depth <= seen.windows_reach) {
        a.reach = TargetReach::windows;
    } else if (seen.distance > world_from || seen.depth > seen.cover_far) {
        a.reach = TargetReach::world;
    } else {
        a.reach = TargetReach::levels;
    }
    return a;
}

} // namespace atlas::scene
