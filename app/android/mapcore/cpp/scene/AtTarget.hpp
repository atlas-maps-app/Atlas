// What a frame has at the camera's target (loadfacts part 4): for the L14 place under it, what the frame draws there,
// what it wants there and lacks, how deep the place lies and which reach that depth falls in. The map's status follows
// from it (Kotlin's MapPlace.of): the core says where it draws, where a window is on its way, where a nearer view
// would want one, and where only the world could draw, so no reach is guessed again in Kotlin.
#pragma once

#include <cstdint>
#include <optional>

namespace atlas::scene {

/// What the frame draws over the target, the finest first: the place's own tile (its pack's finest level: a window's,
/// or a render pack's), a coarser level's tile of its pack, the world's (where the cover draws nothing there), or
/// nothing.
enum class TargetDrawn : std::uint8_t { nothing = 0, world = 1, level = 2, window = 3 };

/// What the frame wants at the target and lacks, finer than what it draws there: the place's window (World::
/// wanted_windows holds it), a frame cell's level's tile holding it (World::wanted_levels: wherever no pack on the
/// phone holds one, so whether one can come, a country's tiles holding it, is Kotlin's: MapPlace.at), or nothing.
enum class TargetWants : std::uint8_t { nothing = 0, level = 1, window = 2 };

/// The reach the target's depth falls in: the windows' (a window is wanted where no pack has the place), the cover's
/// (its tiles drawn, the levels' and the windows' to the cover's far plane, but none wanted for the place), or the
/// world's (beyond the cover's reach, or the camera beyond world_from: only the world draws there).
enum class TargetReach : std::uint8_t { windows = 0, levels = 1, world = 2 };

/// The fact for one frame.
struct AtTarget {
    /// Whether a frame made it: none before the first frame that had a view.
    bool known = false;
    TargetDrawn drawn = TargetDrawn::nothing;
    /// The tile the cover plans at the place is not resident yet: another level's stands in, or nothing draws there.
    bool stand_in = false;
    TargetWants wants = TargetWants::nothing;
    /// The eye's distance to the place (its L14 tile's box, 30 m up), metres: the depth the reaches are measured in.
    double depth = 0;
    TargetReach reach = TargetReach::windows;

    /// The fact as the presented upcall carries it to Kotlin (MapPlace's AtTarget reads it): bit 0 known, bits 1-2
    /// drawn, bit 3 stand_in, bits 4-5 wants, bits 6-7 reach; 0 before any frame. The depth stays in the core, so the
    /// int changes only when the place's meaning does (the main thread hears it then, never once a frame).
    [[nodiscard]] std::int32_t packed() const noexcept;
};

/// What a frame saw at the target, the fact's inputs (World::see_target).
struct TargetSeen {
    /// The level of the tile the cover plans at the target's place, and that place's pack's finest level
    /// (Cover::target); none where no pack drawn has a place there.
    std::optional<std::uint8_t> planned;
    std::uint8_t fine = 14;
    /// The planned tile is resident.
    bool resident = false;
    /// The world draws at the target this frame (world_draws_at).
    bool world = false;
    /// The windows wanted hold the target's place; the finest level of the frame cells' levels' tiles wanted that
    /// holds it (none: none does).
    bool window_wanted = false;
    std::optional<std::uint8_t> level_wanted;
    /// The place's depth, the camera's distance from its target, the depth within which windows are wanted
    /// (want_windows' bound) and the cover's far plane (World::reach_of), metres.
    double depth = 0;
    double distance = 0;
    double windows_reach = 4700.0;
    double cover_far = 12'000.0;
};

/// The fact from what the frame saw: drawn, the cover's planned tile (the place's own at its pack's finest level, else
/// a level's), else the world where it draws there, else nothing; a stand-in where the planned tile is not resident;
/// wanted, the window where it is wanted, else a level wanted finer than what is drawn (none where the place's own
/// tile is drawn); the reach, the windows' within their depth, the world's beyond the cover's far plane or with the
/// camera beyond world_from, else the cover's.
[[nodiscard]] AtTarget at_target(const TargetSeen& seen) noexcept;

} // namespace atlas::scene
