// A church's own windows (render/closeup.py's church_windows; ENGINE.md step 4's facades): building=church draws, with
// weather and within 520 m, tall round-arched windows on each wall instead of its rows of plain ones, one per bay of
// about six metres (a generic detail of the type, not a mapped tag). Each window is three arches of the same form, a
// rectangle closed by a half circle: the stone around it (grown by 0.22 m) and the reveal on the wall's plane, the
// glass 0.38 m into the wall; and its leading, a mullion and a transom every metre and a half, 0.37 m in. What the
// frame then draws of them (the stone of at least 4 px², the leading of glass over 60 px², the colours) is the
// caller's.
#pragma once

#include "geometry/RoofShapes.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace atlas::geometry {

/// An arch's points: its foot's two corners, then its half circle from the right through the top to the left (nine
/// points, at angles pi k / 8), as the renders list them.
inline constexpr std::size_t arch_points = 11;

/// One church window.
struct ChurchWindow {
    std::array<V3, arch_points> stone{};  ///< the stone around it, on the wall's plane
    std::array<V3, arch_points> reveal{}; ///< the window's outline, on the wall's plane
    std::array<V3, arch_points> glass{};  ///< the glass, 0.38 m into the wall
    /// The leading: the mullion first, then the transoms upward, each its two ends, 0.37 m into the wall.
    std::vector<std::array<V3, 2>> lead;
};

/// The most of each count, bays and a window's transoms, that a wall's record keeps (WindowWall's 16 bits): a wall
/// past it keeps this many.
inline constexpr std::uint32_t most_church_count = 0xFFFF;

/// The most of each that the frame draws (the frame's jobs carry each in a byte, twin/building/BuildingTile.cpp), and
/// so the most church_windows makes: a wall over 1.5 km long lays 255 bays along its whole length, as the frame does,
/// and a window over about 380 m tall keeps its lowest 255 transoms.
inline constexpr std::uint32_t most_drawn_church_count = 0xFF;

/// A wall's church windows counted, none made: its bays, and each window's transoms.
struct ChurchWindowCounts {
    std::uint32_t bays = 0;
    std::uint32_t transoms = 0;
    bool operator==(const ChurchWindowCounts&) const = default;
};

/// The church windows of the wall from `a` to `b` (its foot's corners, frame metres), standing from `y0` to `top`,
/// `nrm` its unit normal out of the building: none where the wall stands under 6 m tall or 3 m long, or where its
/// windows would have under 2 m between their sill and the spring of their arch, or where a corner, its foot or its
/// top is not finite. At most most_drawn_church_count bays, each with at most that many transoms: what the frame
/// draws, so bays and transoms are bounded together.
[[nodiscard]] std::vector<ChurchWindow> church_windows(V2 a, V2 b, double y0, double top, V2 nrm);

/// church_windows' counts on the same wall, without making a window (stage T keeps only these): the renders' bays and
/// transoms, each at most most_church_count; none where church_windows makes none.
[[nodiscard]] ChurchWindowCounts church_window_counts(V2 a, V2 b, double y0, double top);

} // namespace atlas::geometry
