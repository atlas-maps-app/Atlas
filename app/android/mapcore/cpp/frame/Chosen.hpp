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
// The app names each shape by a key (a hash of its id, ChosenBlock.kt), and a marker may name the shape that stands
// for it by the same key (markers::Marker::shape). While the chosen pass draws a shape and it spans at least
// pin_bound_dp on the screen, the markers pass leaves its pin out (pin_gives_way); where it is not drawn (its tile not
// loaded, past a bound, the camera too far) or smaller, the pin is drawn. Never neither.
//
// What the app sends is read by read_chosen_block, which trusts none of it: a block that does not read is refused
// whole; a building or a shape past the bounds (max_buildings, max_points), a shape of no points, of points that are
// not places, or of a width that is none, is left out with a line saying so, and its pin stays.
//
// The look: `look` picks among the three of stage 1 (~/atlas/home/notes/engine/plans/chosen.md) until the user's
// pick; the app does not set it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace atlas::frame {

/// One building the app has chosen.
struct ChosenBuilding {
    std::uint32_t key = 0; ///< the app's key of its shape (a marker names it by it; 0: none)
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
    std::uint32_t key = 0; ///< the app's key of the shape (a marker names it by it; 0: none)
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

    /// The most buildings and points of ground shapes the core draws at once, whatever the app sends (it sends fewer:
    /// MapController's bounds): past them the rest are left out and keep their pins.
    static constexpr std::size_t max_buildings = 64;
    static constexpr std::size_t max_points = 16384;
    /// The widest stroke or line (dp).
    static constexpr float max_width_dp = 64.0F;
};

/// The block's first word: 'CHS1' little-endian (ChosenBlock.MAGIC).
inline constexpr std::uint32_t chosen_block_magic = 0x3153'4843U;

/// What a block of chosen shapes holds as the core keeps it, and a line for each building or shape it left out.
struct ChosenRead {
    Chosen chosen;
    std::vector<std::string> left_out;
};

/// The chosen shapes of `block` (ChosenBlock.kt), little-endian: the magic, the counts of buildings and of shapes
/// (u32 each); each building its key (u32), relation and listed flags (u8 each), two zero bytes, its id (i64) and its
/// colour (u32, 0xRRGGBB); each shape its key (u32), a line flag (u8), three zero bytes, its fill and stroke (u32,
/// 0xAARRGGBB), its width (f32, dp) and its count of rings (u32), each ring its count of points (u32) and its points'
/// latitudes and longitudes (f64 each, degrees). A block that does not read so is refused, with why; a building or a
/// shape that reads but cannot be drawn, or lies past the bounds, is left out (ChosenRead::left_out says which).
[[nodiscard]] std::expected<ChosenRead, std::string> read_chosen_block(std::span<const std::byte> block);

/// A shape the chosen pass draws this frame: its key and how far it spans on the screen (device px: the longer side of
/// the box round its points as the view projects them).
struct ShownShape {
    std::uint32_t key = 0;
    float span_px = 0.0F;
};

/// The shapes the chosen pass draws this frame, for the markers pass, which updates after it: emptied before the
/// passes update (FrameState::chosen_shown).
struct ChosenShown {
    std::vector<ShownShape> shapes;
};

/// How far a shape spans on the screen before its pin gives way to it (dp): a listed pin's disc. Smaller, the pin
/// reads better than the shape.
inline constexpr double pin_bound_dp = 30.0;

/// Whether the pin of a marker that names the shape `key` gives way to it: the shape is among `shown` and spans at
/// least `bound_px`. A marker that names none (0), or a shape not drawn or smaller, keeps its pin: never neither.
[[nodiscard]] bool pin_gives_way(std::span<const ShownShape> shown, std::uint32_t key, double bound_px) noexcept;

} // namespace atlas::frame
