// A place shown by its own shape instead of a pin (the user's notes of 2 and 6 December 2026: "the buildings outline
// should be highlighted", "visualize their area", "outline streets and paths when you search them"): the buildings
// the app has chosen, each by its id, drawn with its own walls, roof and detail and read as chosen; and shapes on the
// ground, a polygon with holes (a park, a square, a quarter) or a line (a street's run, a path), in latitude and
// longitude.
//
// A chosen building keeps everything its tile draws. Over it the chosen pass (passes/Chosen.hpp) draws a lit rim along
// its outline: its footprint at its base, the top of its walls, and its corners, read from its tile as the asked
// house is (scene/House.hpp's outline_of). Where another building stands in front, the rim shows through it, fainter.
// The buildings pass tints its walls and roofs toward its colour (passes/Light.cpp). At night a soft glow lies round
// the rim. One is "chosen" (the place open), the others "listed" (the results), lighter.
//
// A ground shape lies on the ground at a painter slot of its own after the ground's (passes/Chosen.hpp): over the land
// and the roads, under the buildings, the trees, the labels and the markers.
//
// Stage 1 of the job (~/atlas/home/notes/engine/plans/chosen.md): `look` picks which of the three looks draws, for the
// user's pictures; stage 2 keeps the one the user picks.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace atlas::frame {

/// One building the app has chosen.
struct ChosenBuilding {
    std::int64_t id = 0;   ///< its OSM id
    bool relation = false; ///< a multipolygon's (else a way's)
    std::uint32_t rgb = 0; ///< its colour, 0xRRGGBB (as a pin has its family's colour)
    bool listed = false;   ///< one of the results, drawn lighter (else the chosen one)

    friend constexpr bool operator==(const ChosenBuilding&, const ChosenBuilding&) = default;
};

/// A shape on the ground: a polygon (its first ring the outer, the others its holes) or a line (each ring a run of
/// it), its points latitude and longitude in degrees, with the app's fill and stroke (0xAARRGGBB, not premultiplied)
/// and the stroke's (or a line's) width in dp.
struct GroundShape {
    std::vector<std::vector<std::array<double, 2>>> rings;
    bool line = false;
    std::uint32_t fill = 0;
    std::uint32_t stroke = 0;
    float width_dp = 2.0F;
};

/// The looks of stage 1 (bits of Chosen::look).
namespace chosen_look {
inline constexpr std::uint32_t rim = 1U;  ///< the lit rim along the outline
inline constexpr std::uint32_t tint = 2U; ///< the walls and roofs toward the colour
inline constexpr std::uint32_t glow = 4U; ///< a soft glow round the rim, at night
} // namespace chosen_look

/// What the app has chosen.
struct Chosen {
    std::vector<ChosenBuilding> buildings;
    std::vector<GroundShape> shapes;
    std::uint32_t look = chosen_look::rim | chosen_look::tint;
};

} // namespace atlas::frame
