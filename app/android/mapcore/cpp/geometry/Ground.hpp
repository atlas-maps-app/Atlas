// The ground of a render tile (plan-vector D10 "Ground" and "Water", D6, K9): stage T, built once per tile on a
// residency worker. What the renders draw on the ground (render/amsterdam.py:615 render, render/regions.py
// draw_under and draw_over), each feature as the port's own geometry in double (the land, the areas, the roads'
// ribbons, the region's rails, big roads and marine works, the water's pieces, the tram tracks, the bridges' lines),
// so the frame decides it per frame as the port does (passes/Ground.cpp: the margin cull, the area test, the kinds'
// order), and as the GPU's triangles and lines, written once into the geometry heaps; and the ground shadows before
// the sun (the solids' footprint hulls and raised outlines, the trees' crowns, from sun::solids_of), which the vertex
// stage moves by the moment's sun (passes/Shadows.cpp).
//
// The painter order: every element carries its group and its order in the group (slot_of below), from the ground
// keys the packer wrote (rendertiles' GroundKeys: stage, class and data order) and the kinds' and sub-elements' places,
// so the frame lays out its painter slots without sorting (passes/Ground.cpp).
#pragma once

#include "geometry/Ribbons.hpp"
#include "tiles/Container.hpp"
#include "tiles/Payload.hpp"
#include "tiles/Sections.hpp"
#include "tiles/Style.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace atlas::sun {
struct TileCasters;
} // namespace atlas::sun

namespace atlas::geometry {

// ---------------------------------------------------------------- the ground's painter order

/// The ground's painter groups, in the renders' order (render's ground layers, amsterdam.py:615, then the marks and
/// the shadows): each group's elements take consecutive painter slots, `order · stride + sub` from the group's start.
/// A land kind is a group of its own (its rank among the kinds drawn is the frame's), each other group holds one
/// stage and class of the packer's ground keys.
namespace group {
inline constexpr std::uint16_t sky = 0;        ///< the sky's gradient and its layer (sub: sky_sub)
inline constexpr std::uint16_t plate = 1;      ///< the ground plate
inline constexpr std::uint16_t canopy = 2;     ///< the forests' canopy (structural: a black fill at .55, K17's in full)
inline constexpr std::uint16_t water = 3;      ///< the water's surface: wgrad's rect (with weather), or every water
                                               ///< ring's fill (without)
inline constexpr std::uint16_t area = 4;       ///< S['areas'], data order
inline constexpr std::uint16_t shadow = 5;     ///< the ground shadows' group
inline constexpr std::uint16_t reflection = 6; ///< the water's reflections (K16), an element a slot in their order
inline constexpr std::uint16_t water_top = 7;  ///< the water's elements over its reflections (sub: water_sub)
inline constexpr std::uint16_t road = 8;       ///< + class (ROAD_ORDER, 12): S['roads'], data order within a class
inline constexpr std::uint16_t over = 24;      ///< + class (rail 0, big 1, aero 2, marine 3, a park's tracks' and
                                               ///< woods' shadows 4, park edges 5)
inline constexpr std::uint16_t marks = 32;     ///< + class (road marks 0, trams 1, canal names 2)
inline constexpr std::uint16_t quay = 40;      ///< the quay walls (K16), by their edge's order
inline constexpr std::uint16_t pools = 41;  ///< the night's light on the ground after the quay walls (sub: pools_sub)
inline constexpr std::uint16_t land = 64;   ///< + the land kind's place in the pack's `land` table
inline constexpr std::uint16_t count = 128; ///< groups the frame's table holds
inline constexpr std::uint16_t land_kinds = count - land;
} // namespace group

/// The sky's elements in the renders' order (amsterdam.py:644's #sky rect, then sky_layer's): the gradient; the sky
/// layer's translucent elements, which write no depth, so several take one slot in their order: the clouds' shadows and
/// the clouds (cloudsh2, cloudf; K17), then the sun's glow and its disc; and the city's glow at night (K18).
namespace sky_sub {
inline constexpr std::uint8_t gradient = 0;
inline constexpr std::uint8_t sun = 1; ///< the clouds (K17), then the sun's glow and its disc
inline constexpr std::uint8_t city = 2;
inline constexpr std::uint8_t count = 3;
} // namespace sky_sub

/// The night's light on the ground in the renders' order (amsterdam.py:812's `pools`, after the quay walls): the lit
/// streets' glow, their cores when wet, then each street lamp's pool (K18).
namespace pools_sub {
inline constexpr std::uint8_t glow = 0;
inline constexpr std::uint8_t cores = 1;
inline constexpr std::uint8_t lamps = 2;
inline constexpr std::uint8_t count = 3;
} // namespace pools_sub

/// The water's elements after its reflections, in the renders' order inside `<g clip-path="url(#wclip)">`
/// (amsterdam.py:457: wgrad's rect, the reflections, then these): group::water_top's.
namespace water_sub {
inline constexpr std::uint8_t tint = 0;    ///< the water colour's rect at .12 (.04 at night)
inline constexpr std::uint8_t glints = 1;  ///< K17
inline constexpr std::uint8_t glitter = 2; ///< K16
inline constexpr std::uint8_t rings = 3;   ///< K16
inline constexpr std::uint8_t count = 4;
} // namespace water_sub

/// A runway's sub-elements in the over group's aero class (draw_over's order): its pavement (a taxiway's too), its
/// centre line (a taxiway's line; a stand's lead-in line is its only one, at 0), then at each end its threshold bars
/// and its designator.
namespace aero_sub {
inline constexpr std::uint8_t pavement = 0;
inline constexpr std::uint8_t centre = 1;
inline constexpr std::uint8_t bars = 2;       ///< + 2 · end
inline constexpr std::uint8_t designator = 3; ///< + 2 · end
inline constexpr std::uint8_t count = 6;
} // namespace aero_sub

/// How many painter slots an element of a group's order takes (its sub-elements): a rail's ballast and its rails, a
/// big road's asphalt, edge lines and lane lines, a runway's (aero_sub), a road's marks (its bridge's lines, then its
/// setts, K15).
[[nodiscard]] constexpr std::uint32_t stride_of(std::uint16_t g) noexcept {
    if (g == group::sky) return sky_sub::count;
    if (g == group::pools) return pools_sub::count;
    if (g == group::water_top) return water_sub::count;
    if (g == group::over + 0) return 2;
    if (g == group::over + 1) return 3;
    if (g == group::over + 2) return aero_sub::count;
    if (g == group::marks + 0) return 2;
    return 1;
}

/// A ground key's group (rendertiles' GroundKey: stage << 28 | class << 22 | order), for every stage but land's, whose
/// group is its kind's.
[[nodiscard]] std::optional<std::uint16_t> group_of_key(std::uint64_t key) noexcept;

// ---------------------------------------------------------------- colours

/// A colour the ground paints, 8 bits a channel: a literal (a = 255) or the moment's theme (a = 0, r its theme_colour).
struct Rgba {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 255;
    friend constexpr bool operator==(const Rgba&, const Rgba&) = default;
    [[nodiscard]] constexpr std::uint32_t packed() const noexcept {
        return std::uint32_t{r} | (std::uint32_t{g} << 8U) | (std::uint32_t{b} << 16U) | (std::uint32_t{a} << 24U);
    }
};

/// The theme's colours the ground reads, resolved per frame (passes/Ground.cpp): th['ground'] (the plate), th['road']
/// (a road without a mapped surface; at night five times darker again, as every road), th['water'] (the water without
/// weather, and its tint).
enum class ThemeColour : std::uint8_t { ground = 0, road = 1, water = 2 };

/// A theme colour as an Rgba.
[[nodiscard]] constexpr Rgba theme_colour(ThemeColour c) noexcept {
    return {.r = static_cast<std::uint8_t>(c), .g = 0, .b = 0, .a = 0};
}

/// A colour of the style (0xRRGGBB), opaque.
[[nodiscard]] constexpr Rgba rgba(tiles::StyleRgb c) noexcept {
    return {.r = static_cast<std::uint8_t>(c >> 16U),
            .g = static_cast<std::uint8_t>(c >> 8U),
            .b = static_cast<std::uint8_t>(c),
            .a = 255};
}

/// city.py's tohex(mulc(hx(c), k)): each channel times k, rounded as Python rounds (ties to even), clamped to 0-255.
[[nodiscard]] Rgba darken(Rgba c, double k) noexcept;

/// An element's paint by day and at night (the renders' night rule already applied where it is a fixed one).
struct Paint {
    Rgba day;
    Rgba night;
};

// ---------------------------------------------------------------- the elements

/// What a fill is, for the frame's decisions and the twin.
enum class FillKind : std::uint8_t {
    land,    ///< draw_under: gpoly(cam, poly, 0.01), margin 600, area over 0.3; grouped by kind
    canopy,  ///< draw_under's canopy: gpoly(cam, poly, 0.02) of forest, wood and scrub
    area,    ///< S['areas']: gp(poly, colour, 0.02), margin 900, area over 0.2
    road,    ///< S['roads']: gp(ribbon(pts, w / 2), colour, 0.05, 0.45 on a bridge)
    rail,    ///< draw_over: a rail's ballast, gpoly(ribbon(pts, 1.6), 0.04) (crane rails: tested, not drawn)
    big,     ///< draw_over: a big road's asphalt, gpoly(ribbon(pts, w / 2), 0.06 + 0.5 · layer)
    marine,  ///< draw_over: a breakwater, groyne, pier or quay, gpoly(closed ? pts : ribbon(pts, wdt / 2), 0.3)
    water,   ///< a water ring's piece in this tile (S['water'] or an island of S['water_holes'])
    runway,  ///< draw_over: a runway's pavement, gpoly(ribbon(pts, w / 2), 0.07)
    taxiway, ///< draw_over: a taxiway's, a taxilane's or a stopway's pavement, gpoly(ribbon(pts, w / 2), 0.065)
    bars,    ///< draw_over's runway_ends: one of a runway's threshold bars, gpoly(q, 0.09, margin=200), with its
             ///< pavement; an end's drawn bars are one path
};

/// Which of the two maps draws a fill or a stroke: both, the renders' likeness alone (engine mode and the twin: the
/// renders' copy of a line the app's map draws mitred), or the app's map alone (FrameState::grounded: a line's mitred
/// copy, a way's cap where it meets another of its family and level).
enum class Shown : std::uint8_t {
    both,
    renders,
    app,
};

/// An element's place in the renders' ground order across scenes (ENGINE.md step 3: the ground's order across windows):
/// in its group, its list's own sort where the renders sort the list (the land's draw order, then its area, largest
/// first; a big road's layer; a road's marks by its class), then its OpenStreetMap element (type << 62 | id << 18 |
/// the ring's place among the element's), compared in that order. A tile that does not carry its elements (a pack of
/// one scene) has them 0 where its columns lack them: the frame takes its scene's order there.
struct OrderKey {
    std::uint64_t sort = 0;
    std::uint64_t sort2 = 0;
    std::uint64_t element = 0;
    friend constexpr auto operator<=>(const OrderKey&, const OrderKey&) = default;
};

/// One filled element of a tile.
struct Fill {
    FillKind kind = FillKind::area;
    std::uint16_t group = 0;
    std::uint8_t sub = 0;
    /// The tile cell its feature's reference point lies in (the cover draws a tile's visible cells).
    std::uint8_t cell = 0;
    std::uint32_t order = 0;
    /// Its ring for the frame's tests and the twin, [first, first + count) of the tile's points, at height y.
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    double y = 0;
    /// The renders' cull: the margin (CSS px) and the least area (CSS px², strictly more is drawn; under 0 for a way's
    /// cap, whose ring crosses itself at its node and has none: drawn where its way is, `with`).
    double margin = 900;
    double min_area = 0.2;
    /// Its ring's box on the ground (metres), for the frame's quick tests.
    double x0 = 0;
    double x1 = 0;
    double z0 = 0;
    double z1 = 0;
    /// The line it stands for (a ribbon's centreline, a region line's points), [line, line + line_count) of the
    /// tile's points, for draw_over's radius cut (near_radius); empty for the others.
    std::uint32_t line = 0;
    std::uint32_t line_count = 0;
    std::array<double, 4> near{0, -1, 0, 0}; ///< near_box of the line (empty while near[1] < near[0])
    /// Its paint (not drawn: crane rails, whose ballast is tested only).
    Paint paint;
    bool drawn = true;
    /// Drawn only where the fill it belongs to is (a runway's threshold bars: their pavement's index in the tile's
    /// fills; a way's cap: its way's).
    std::optional<std::uint32_t> with;
    /// The maps that draw it.
    Shown shown = Shown::both;
    /// The water: its ring's place in S['water'] (or S['water_holes']), whether an island, its level (WATER_Y when the
    /// tile names none).
    std::uint32_t ring = 0;
    bool hole = false;
    /// Whether its ring's box lies in its cell's core (GroundTile::cores): no wider than core_side either way.
    bool core = false;
    double level = 0;
    /// Its index in the tile's GPU feature table (its visibility bit).
    std::uint32_t gpu = 0;
    /// Its place in the ground's order across scenes.
    OrderKey key;
};

/// A stroked element's width rule: a fixed width (CSS px), or regions.py's px(w) at the line's middle point.
struct Width {
    double css = 0;    ///< the fixed width; 0 for px
    double metres = 0; ///< px's w: max(0.25, w · focal / max(depth, 1)) at `at`
    P2 at;
};

/// What a stroke is, for the frame's decisions and the twin.
enum class StrokeKind : std::uint8_t {
    rail,   ///< draw_over: a rail's two rails (offset_line ±0.72 at 0.08), stroke .7
    edges,  ///< draw_over: a big road's edge lines (offset_line ±(w / 2 − 0.5) at y + 0.01), px(0.18) when over 0.3
    lanes,  ///< draw_over: a big road's lane lines (dashes 3 on 9 off), px(0.18), with more than one lane
    tram,   ///< groundMarks: a tram line's rails (ribbon(rl, 0.72)'s sides at 0.08), stroke .9
    bridge, ///< the road loop: a bridge's lines (ribbon(pts, w / 2 + 0.3)'s sides at 1.1), stroke 1.2, by day without
            ///< weather
    setts,  ///< the road loop: a sett road's courses across it every 0.6 m at y + 0.01, stroke .4 at opacity .6, by day
            ///< not at eye level, its first point within 500 m
    centre, ///< draw_over: a runway's centre line (dashes 30 on 20 off at 0.09), px(0.9), with its pavement
    taxi,   ///< draw_over: a taxiway's line (line_d at 0.08), px(0.3)
    lead_in, ///< draw_over: a stand's lead-in line (line_d at 0.08), px(0.25) at its first point
    park,    ///< draw_over: a national park's edge (line_d(ring, 0.15)), 2.2 dashed 7 on 5 off at .85, no radius cut
};

/// A tile cell's box over its fills (metres, at their heights) and the widest and the narrowest of their margins: the
/// frame tests a whole cell before its fills (passes/Ground.cpp).
struct CellBox {
    double x0 = 0;
    double x1 = -1; ///< empty while x1 < x0
    double z0 = 0;
    double z1 = 0;
    double y0 = 0;
    double y1 = 0;
    double margin = 0;
    double least = 0;
    [[nodiscard]] bool empty() const noexcept { return x1 < x0; }
};

/// The cells a tile has at most (scene/Cells.hpp: 8 × 8).
inline constexpr std::size_t max_cells = 64;

/// The widest a fill's box is in its cell's core (GroundTile::cores), metres either way: a few large rings (a polder's,
/// a lake's shore, a long road) stretch a cell's box kilometres past its own, the core's the rest of its fills'.
inline constexpr double core_side = 500;

/// One stroked element (one SVG path) of a tile: its polylines, painted alike.
struct Stroke {
    StrokeKind kind = StrokeKind::rail;
    std::uint16_t group = 0;
    std::uint8_t sub = 0;
    std::uint8_t cell = 0;
    std::uint32_t order = 0;
    /// Its polylines, [first, first + count) of the tile's polylines.
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    Width width;
    Paint paint;
    /// Drawn only where the fill it belongs to is (a big road's lines: their asphalt's index in the tile's fills; a
    /// runway's centre line: its pavement's).
    std::optional<std::uint32_t> fill;
    /// The path's opacity (a sett road's courses', a park's edge's), and its dashes and gaps along the screen (CSS
    /// px; none: 0), restarting at each of its runs as the SVG's stroke-dasharray does.
    double opacity = 1.0;
    std::array<double, 2> dash{};
    /// For draw_over's radius cut: its feature's line, as Fill::line.
    std::uint32_t line = 0;
    std::uint32_t line_count = 0;
    std::array<double, 4> near{0, -1, 0, 0};
    /// A sett road's first point: its courses are drawn while its depth at the ground is under setts_depth.
    P2 from;
    /// Its place in the ground's order across scenes (its feature's).
    OrderKey key;
    /// A bridge's line: its other line's polyline, so many polylines on (1 or -1), whose points are its points' mirrors
    /// about the street's centreline (the line stage's run neither dashed nor in metres holds its words on from
    /// LINE_DASH_SHIFT); 0 for every other stroke.
    std::int32_t mirror = 0;
    /// The maps that draw it.
    Shown shown = Shown::both;
};

/// A street lamp the night's streaks on the water start from (S['nodes']'s highway=street_lamp): its place in
/// S['nodes'] and where it stands.
struct Lamp {
    std::uint32_t index = 0;
    P2 at;
};

/// A place of S['pois'] with its opening hours mapped (the shopfronts' OpenPlace, as the night's light on the ground
/// reads it: passes/LightMap.hpp): where it is, and its opening_hours' place in its tile's open_hours.
struct OpenSpot {
    P2 at;
    std::uint32_t hours = 0;
};

/// A lit road (S['roads']'s lit=yes, two points or more): its place in S['roads']; the night's streaks' points along
/// it, their first and count in the tile's lit_points, along each of its segments as the streaks' loop walks it (from
/// 4 m, then 13 m and (k · 7.3) mod 6 more each time); and the glow's: its centreline whole, its points' first and
/// count in the tile's lit_lines, and its width (r['w']).
struct LitRoad {
    std::uint32_t index = 0;
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::uint32_t line = 0;
    std::uint32_t line_count = 0;
    double w = 0;
};

/// A water edge that carries a quay wall (the tile's quay layer, a row each: water_edges(S), each edge in the tile of
/// its midpoint): its ends, its normal into the water (the wall's), its water's level and its place in water_edges; a
/// row without two vertices has none (`drawn` false).
struct QuayEdge {
    P2 a;
    P2 b;
    double nx = 0;
    double nz = 0;
    double wy = 0;
    std::uint32_t index = 0;
    bool drawn = false;
};

/// A building or part the water mirrors (the casters' mirror `mirror`), as the reflections read it whatever the camera
/// (passes::prepare_reflections, as its tile is built): its footprint's centroid (the radius cut's) and box, its walls'
/// base and top as Amsterdam.reflections takes them (a houseboat's from the water's level), the mirrored heights its
/// depth, its walls' middles, faces and gable apexes take ((2 WY) - y), and its walls of 0.3 m or more, [first, first
/// + count) of the tile's mirror walls.
struct MirrorHead {
    std::uint32_t mirror = 0;
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    P2 centre;
    double x0 = 0; ///< the footprint's box
    double x1 = 0;
    double z0 = 0;
    double z1 = 0;
    double y0 = 0;
    double top = 0;
    double depth_y = 0; ///< (2 WY) - ((y0 + h) / 2): its mirrored middle, whose depth sorts it
    double mid_y = 0;   ///< (2 WY) - ((y0 + top) / 2): its walls' mirrored middles
    double base_y = 0;  ///< (2 WY) - y0
    double top_y = 0;   ///< (2 WY) - top
    double apex_y = 0;  ///< (2 WY) - h: a gable's apex
};

/// One wall of a mirror: its footprint's side from point `from` to the next, its unit normal (y 0), its reflection
/// sample's place among its mirror's walls, whether a gable mirrors on it (a gabled roof's wall across its ridge) and
/// whether it is long enough for window rows (over 2.2 m).
struct MirrorWall {
    std::uint32_t from = 0;
    std::uint32_t sample = 0;
    double nx = 0;
    double nz = 0;
    bool gable = false;
    bool rows = false;
};

/// A runway the frame lays designators on: its pavement (its index in the tile's fills: the runway's line is the
/// pavement's), its ref (draw_over's `t.get('ref') or ''`) and its marks' paint.
struct RunwayRef {
    std::uint32_t pavement = 0;
    std::string ref;
    Paint marks;
};

/// One polyline of a stroke: [first, first + count) of the tile's points at height y; a dash is a polyline of two.
/// A sett road's courses are one polyline of pairs, a line each (its two ends), with each line's reaches back: how many
/// lines before it lie within each of setts_tolerances of it (six bits a level), the lines the line stage looks back
/// at (shaders/ground/setts.slangh), [reach, reach + count / 2) of the tile's reaches, after its points in the lines
/// heap.
struct Polyline {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    double y = 0;
    bool pairs = false;
    std::uint32_t reach = 0;
    /// A coaster track's shadow's: each point's height, [height, height + count) of the tile's heights, which the
    /// line stage moves it by along the sun's offset; its points lie in the lines heap as (x, z, height) triples.
    bool heights = false;
    std::uint32_t height = 0;
};

/// The words a polyline takes in the lines heap: its points' two each (three with their heights), then a pair
/// polyline's reaches.
[[nodiscard]] constexpr std::uint32_t polyline_words_of(const Polyline& p) noexcept {
    return ((p.heights ? 3 : 2) * p.count) + (p.pairs ? p.count / 2 : 0);
}

/// A theme park's coaster track whose shadow the frame draws on the ground (draw_over's: coasters.draw's shadows): its
/// subdivided points (coasters.py's subdivide, every 3 m) with their heights, a polyline of the tile's
/// (Polyline::heights); whether it is a wooden coaster's (its posts every 2.6 m), the points its radius cut tests
/// (`tr['pts'][::4] + [tr['pts'][-1]]`) and its place in S['coasters'].
struct ShadowTrack {
    std::uint32_t polyline = 0;
    bool wooden = false;
    std::vector<std::array<double, 2>> cut;
    std::uint32_t index = 0;
};

/// A park's or a zoo's planted tree whose shadow the frame draws (draw_over's: woods.draw's): where it stands, its
/// height and its crown's radius, and its place in S['woods']; its shadow (a 12-gon moved by the shadow of 0.72 of
/// its height) is the tile's shadow woods_first() + its place in the tile's woods.
struct ShadowTree {
    double x = 0;
    double z = 0;
    double h = 0;
    double r = 0;
    std::uint32_t index = 0;
};

/// A sett road's courses (amsterdam.py's road loop): every setts_step metres along each segment, from its start.
inline constexpr double setts_step = 0.6;

/// The most lines a line looks back at (its reaches' six bits), and the world distances of its reaches (metres).
inline constexpr std::uint32_t setts_back = 63;
inline constexpr std::array<double, 5> setts_tolerances{0.5, 1.0, 2.0, 4.0, 8.0};

/// The most a tile takes of the things stage T makes a step at a time along the ground's lines, whose lengths only the
/// tile's coordinates bound (railcap.md's survey): a sett road's lines across it, the dashes of a big road's lane lines
/// and a runway's centre line, a lit road's streaks' points. Each feature's are counted before any is made
/// (turns_upto); a feature whose would pass the bound, and every such feature after it in the tile, is left out whole,
/// as a bridge's railings past most_tile_railing_pieces are (GroundTile::cut; the pass warns once a tile). Each is
/// eight times the most a tile holds in the eleven regions (their windows as the phone builds them, the L13 and L12
/// tiles the windows make, and each region's own cut; 1 Dec 2026), rounded up to a power of two: 38,724 sett lines
/// (bergen's L12 tile 12/2108/1180), 13,762 lit points (paris's L13 tile 13/4149/2818). The dashes' most is 3,699
/// (schiphol's L12 tile 12/2102/1346), but their bound is more than a frame draws runs of (passes/Lines.cpp's 2^18),
/// so that one dense tile can still fill them (line_runs_vk_test's 345,000 lane dashes): some 64 MB a tile at most.
inline constexpr std::uint32_t most_tile_sett_lines = 1U << 19U;
inline constexpr std::uint32_t most_tile_dashes = 1U << 19U;
inline constexpr std::uint32_t most_tile_lit_points = 1U << 17U;

/// What a tile left out past those bounds, in features: sett roads' lines, big roads' lane lines and runways' centre
/// lines, lit roads' streaks (the road itself and its centreline stay). The app's map's mitred copies of lane lines
/// count in none: they take only the dashes' room left beside the renders' (Ground.cpp's app_dashes_take), so the
/// renders' are cut as without them and a tile holds at most twice most_tile_dashes.
struct GroundCut {
    std::uint32_t setts = 0;
    std::uint32_t dashed = 0;
    std::uint32_t streaks = 0;
    [[nodiscard]] bool any() const noexcept { return setts + dashed + streaks > 0; }
};

/// The depth of a sett road's first point under which its courses are drawn: min(500, cfg.get('sett_d', 500)), which no
/// view sets.
inline constexpr double setts_depth = 500.0;

/// How the sun moves a ground shadow's polygon by its offset −L.xz / L.y · h (render/amsterdam.py:742–771).
enum class ShadowMove : std::uint8_t {
    /// A prism's footprint hull (city.py's hull2, turned positive), swept along the offset: the hull of it and its
    /// moved copy, which the renders draw (hull2 of the footprint and its offset top).
    sweep = 0,
    /// A raised part's top outline, or a tree's crown disc (16 points), moved by the offset.
    moved = 1,
};

/// One caster's ground shadow before the sun (D8): its polygon, how the sun moves it and by which height's shadow,
/// the height it is drawn at, and where the renders' radius cut measures it from.
struct Shadow {
    ShadowMove move = ShadowMove::sweep;
    bool tree = false;
    /// Its points, [first, first + count) of the tile's shadow points.
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    double h = 0;            ///< the height whose shadow moves it: the solid's top, 0.7 of a tree's height
    double y = 0.1;          ///< the height it is drawn at: 0.1, a tree's ground + 0.1
    P2 at;                   ///< the solid's centroid (render/real.py:92), the tree's trunk
    std::uint32_t owner = 0; ///< its solid's place in the tile's casters' solids, or its tree's in their trees
};

// ---------------------------------------------------------------- the GPU's words

/// One fill's record for the GPU (shaders/ground/ground.slang's FillRecord), five words.
struct FillGpu {
    float y = 0;                 ///< its height; a water piece's level
    std::uint32_t group_sub = 0; ///< group | sub << 16
    std::uint32_t order = 0;
    std::uint32_t day = 0; ///< Rgba::packed
    std::uint32_t night = 0;
};
static_assert(sizeof(FillGpu) == 20);

/// One polyline's record for the GPU (ground.slang's LineRecord), four words: its first point's word in the lines
/// heap's range, its point count, its height.
struct LineGpu {
    std::uint32_t first = 0; ///< words from the range's start: points are two f32, x then z, from the tile's origin
    std::uint32_t count = 0;
    float y = 0;
    std::uint32_t pad = 0;
};
static_assert(sizeof(LineGpu) == 16);

/// The words of a thin edge's GPU record (GroundGpu::thin, ground.slang's thin_of): its ends (x, z as f32 from the
/// tile's origin), its widths at them (each in thin_units a metre, 16 bits, the first's low), its piece's fill and its
/// other bank's.
inline constexpr std::uint32_t thin_words = 7;
/// A metre of a thin edge's widths.
inline constexpr double thin_units = 1024.0;
/// How many of a tile's thin edges in their order the frame keeps or leaves out together (ThinChunk), and the most
/// pairs of pieces a chunk names.
inline constexpr std::uint32_t thin_chunk = 64;
inline constexpr std::size_t thin_pairs = 4;

/// thin_chunk of a tile's thin edges (the last fewer), whose bounds let the frame leave them out on the CPU where the
/// vertex stage would fold every one of them (passes/Water.cpp's cull_thin): their first and count; the box over their
/// ends and the points across the water from them, metres from the tile's origin, as thin_of places them; their pieces'
/// least and most water level; the least of their widths, as thin_of reads them; and the pairs of their piece and the
/// other bank's (`pairs` of them, or thin_pairs + 1 where there are more, naming none).
struct ThinChunk {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    double x0 = 0;
    double z0 = 0;
    double x1 = 0;
    double z1 = 0;
    double y0 = 0;
    double y1 = 0;
    double least = 0;
    std::uint32_t pairs = 0;
    std::array<std::array<std::uint32_t, 2>, thin_pairs> pair{};
};

/// A word range of a heap range: [first, first + count) words, or of records.
struct Words {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
};

/// A cap's steps round its node at most (geometry/Ground.cpp's Builder::cap, the app's map's alone, where ways meet and
/// their square ends leave ground uncovered): 30°, so that a bend of 40° is two steps.
inline constexpr double cap_most_step = std::numbers::pi / 6;

/// How much further round a cap reaches past a wider way's end, half a degree: over that way's end, whose own corners
/// lie further out on the same line, so that no sample falls between the two where their corners land on the screen's
/// grid (a 256th of a pixel) apart; as much as covers it from a pixel from the node on. At an end as wide as the cap
/// the two share their corners, and it reaches none.
inline constexpr double cap_past = std::numbers::pi / 360;

/// Half a pixel at the nearest view the app's map allows, in metres of ground at latitude `lat` (degrees): zoom 20.5
/// (mapview's CameraOps.MAX_ZOOM), 4 px a dp (the densest screens), at the near edge of a view pitched 72° (MapCamera's
/// MAX_PITCH, its field of view 36°: half the metres a pixel of its target), so 156,543.03 m cos(lat) / 2^20.5 / 4 / 2
/// / 2, 4.0 mm at the canal ring (52.37° N). A cap's notch narrower than this, or a mitre's move shorter, is not seen
/// (geometry/Ground.cpp's Builder::node_cap, pack's vertex_mitre).
[[nodiscard]] double nearest_half_pixel(double lat) noexcept;

/// A vertex's third word in the ground heap: its fill's index (vertex_fill, 30 bits), with vertex_first on each fill's
/// first vertex (a ribbon's left side's first point), so that the app's map's shader, which mitres a widened ribbon's
/// bends from a vertex's neighbours along it, reads none before the fill's own (ground.slang's VERTEX_FIRST and
/// VERTEX_FILL, fill_of; its last left vertex it knows by its mirror, the vertex after it), and vertex_mitre where it
/// mitres the vertex at all.
inline constexpr std::uint32_t vertex_first = 0x8000'0000U;
inline constexpr std::uint32_t vertex_fill = 0x3FFF'FFFFU;

/// vertex_mitre on a vertex of a ribbon the app's map draws as wide as its way (wide_group) where its bend's mitre
/// (mitre.slangh's mitre_of) moves it from its chord place by more than half a pixel at the nearest view: only there
/// does fill_of read its place's first word and the places beside it (ground.slang's VERTEX_MITRE, mitres), every
/// other vertex its own words and its mirror's alone, as before roadjoins. Bit 30, which no fill's index reaches: a
/// fill's record is 5 words of a heap whose words a uint counts, so a tile holds fewer than 2^30 fills.
inline constexpr std::uint32_t vertex_mitre = 0x4000'0000U;

/// Whether a fill of painter group `group` and sub-element `sub` is a ribbon the app's map draws as wide as its way:
/// S['roads'] (group::road up to group::over), draw_over's big roads' asphalt (over + 1) and its runways' and
/// taxiways' pavements (over + 2, sub 0): ground.slang's wide_group.
[[nodiscard]] constexpr bool wide_group(std::uint16_t group, std::uint8_t sub) noexcept {
    return (group >= group::road && group < group::over) || group == group::over + 1 ||
           (group == group::over + 2 && sub == 0);
}

/// A tile's ground as the GPU reads it: the ground heap's words (vertices: x, z as f32 from the tile's origin and the
/// fill's index, vertex_first on each fill's first; triangles by draw, top first; the fills' records) and the lines
/// heap's (points, polylines).
struct GroundGpu {
    std::vector<std::uint32_t> ground;
    std::vector<std::uint32_t> lines;
    Words vertices; ///< three words each
    Words above;    ///< the opaque fills above the water (draw_over's, the roads, the areas), top first: indices
    /// The roads' triangles in `above` (S['roads'], their groups below draw_over's and above the areas'), which the
    /// app's map draws by themselves after the land, `above` without them (passes/Ground.cpp's record_streets).
    Words streets;
    /// The big roads' asphalt's triangles in `above` (draw_over's, over the roads), which the app's map draws after its
    /// streets, their edges by their coverage as the streets' are; empty where they are not one run.
    Words bigs;
    Words below;    ///< the land below the water, top first: indices
    Words canopy;   ///< the canopy's triangles
    Words fans;     ///< the water's pieces' fans
    Words thin;     ///< the water's thin edges (thin_edges), thin_words words each
    Words fills;    ///< FillGpu records
    Words points;   ///< two words each
    Words lines_at; ///< LineGpu records (the polylines, in the tile's order)
    /// The thin edges by thin_chunk, for the frame's cull on the CPU (no words of the heaps).
    std::vector<ThinChunk> thin_chunks;
    /// The shadows (ground heap): their points (x, z as f32 from the tile's origin), their records (the first point,
    /// the count, h as f32, the flags, y as f32: five words) and their triangles over their corners, (shadow << 16) |
    /// corner (a swept hull's count + 2 corners: its points, its two turning points twice).
    Words shadow_points;
    Words shadows;
    Words shadow_draw;
    /// The woods' shadows' triangles (their records after the casters'), a union of their own (draw_over's).
    Words woods_draw;
};

/// The flags of a shadow's GPU record.
namespace shadow_flag {
inline constexpr std::uint32_t moved = 1; ///< ShadowMove::moved
inline constexpr std::uint32_t tree = 2;
} // namespace shadow_flag

/// Where a tile's ground lies in its heap ranges (GroundGpu's words without the words).
struct GroundLayout {
    Words vertices;
    Words above;
    Words streets;
    Words bigs;
    Words below;
    Words canopy;
    Words fans;
    Words thin;
    Words fills;
    Words points;
    Words lines_at;
    Words shadow_points;
    Words shadows;
    Words shadow_draw;
    Words woods_draw;
};

/// The ground of one tile.
struct GroundTile {
    /// Every ring's and line's points, metres in the pack's frame.
    std::vector<P2> points;
    std::vector<Fill> fills;
    std::vector<Stroke> strokes;
    std::vector<Polyline> polylines;
    /// The tile's south-west corner at street level in the pack's frame (its GPU positions are relative to it).
    P2 origin;
    /// Its north-east corner: with `origin` its box, along whose sides the water's pieces are cut (thin_edges).
    P2 far_corner;
    /// Half a pixel at the nearest view the app's map allows, at its poleward edge (nearest_half_pixel), in metres:
    /// the least notch its caps fill and the least move of a vertex by the shader's mitre that pack marks
    /// (vertex_mitre); 0 for a tile build_ground did not make (every vertex the mitre moves at all marked).
    double half_pixel = 0;
    /// Where its words lie in its heap ranges (the pass's, once packed).
    GroundLayout layout;
    /// Its thin edges by thin_chunk (GroundGpu::thin_chunks), which the frame culls on the CPU.
    std::vector<ThinChunk> thin_chunks;
    /// Each polyline's first point's word in the lines range (pack's layout: the polylines' points in order).
    std::vector<std::uint32_t> polyline_words;
    /// The pair polylines' lines' reaches (Polyline::reach).
    std::vector<std::uint32_t> reaches;
    /// The ground shadows' casters (sun::solids_of: the solids the sun's march reads, then the trees), for the twin's
    /// shadows (sun::shadows_of: the port's own hulls for the frame's sun), and the region's no_shadows.
    std::shared_ptr<const sun::TileCasters> casters;
    std::size_t casters_bytes = 0;
    bool no_shadows = false;
    /// Each caster's place in the renders' shadow loops ((loop << 40) | its source order: S['buildings'] 0,
    /// S['parts'] 1, S['trees'] 2), by its place in the casters' solids and trees: the twin's order over every tile.
    std::vector<std::uint64_t> solid_order;
    std::vector<std::uint64_t> tree_order;
    /// The shadows before the sun: the solids' in the casters' order, then the trees'; their points (emptied once
    /// packed: the GPU and the twin draw them from their own); the box of their radius cut's points.
    std::vector<Shadow> shadows;
    std::vector<P2> shadow_points;
    std::array<double, 4> shadow_at{0, -1, 0, 0}; ///< x0, x1, z0, z1 of every Shadow::at (empty while x1 < x0)
    /// The runways whose designators the frame lays on the ground (draw_over's runway_ends: passes/Ground.cpp).
    std::vector<RunwayRef> runways;
    /// Its quay layer's edges, row by row (the sun's quay pieces name them by row: sun::QuayPiece::record), and their
    /// look in its pack's style: the region's QUAY_COL, TONE, the waterline's band and the coping.
    std::vector<QuayEdge> quays;
    /// WATER_Y, the region's water level below the street: the plane the reflections mirror in; their look in its
    /// pack's style.
    double water_y = -1.5;
    tiles::ReflectionsStyle reflection_style;
    /// The reflections' mirrors whatever the camera (passes::prepare_reflections, as the tile is built): each mirrored
    /// building's and part's head, in the casters' mirrors' order, and their walls.
    std::vector<MirrorHead> mirror_heads;
    std::vector<MirrorWall> mirror_walls;
    tiles::DrizzleStyle drizzle_style;
    /// The night's light: the tile's street lamps, its lit roads, their streaks' points on the water and their
    /// centrelines (the lit streets' glow).
    std::vector<Lamp> lamps;
    /// The places whose light falls on the ground while they are open, in the tile's order, and the tile's distinct
    /// opening hours (the light map's lights beside the lamps).
    std::vector<OpenSpot> open_spots;
    std::vector<std::string> open_hours;
    std::vector<LitRoad> lit_roads;
    std::vector<P2> lit_points;
    std::vector<P2> lit_lines;
    /// What the tile left out past the ground's bounds (most_tile_sett_lines, most_tile_dashes, most_tile_lit_points).
    GroundCut cut;
    tiles::StyleRgb quay_colour = 0;
    tiles::StyleRgb quay_coping = 0;
    tiles::DayNight quay_waterline;
    /// The quay walls' course (the style's QUAY_COURSE: a brick's with its mortar, a cut stone's from 0.3 m; none for
    /// concrete), metres: its joints show at eye level (passes/Quays.cpp).
    std::optional<double> quay_course;
    bool tone = false;
    /// draw_over's park shadows: the coaster tracks' (their polylines' points' heights in `heights`), and the woods'
    /// trees', whose shadows are the last of `shadows`, after the casters'.
    std::vector<ShadowTrack> tracks;
    std::vector<double> heights;
    std::vector<ShadowTree> woods;
    /// The first of the woods' shadows (the casters' count).
    [[nodiscard]] std::uint32_t woods_first() const noexcept {
        return static_cast<std::uint32_t>(shadows.size() - woods.size());
    }
    /// Each cell's box over its fills (the water's pieces aside, which every frame decides whole), and its core: the
    /// same over those of them no wider than core_side (Fill::core), for the frame to test where the whole cell's box
    /// reaches past the frame's margin.
    std::array<CellBox, max_cells> cells{};
    std::array<CellBox, max_cells> cores{};
    /// Bytes it holds (the tile's native bytes).
    [[nodiscard]] std::size_t bytes() const noexcept;
};

/// The ground shadows of a tile's casters, before the sun: a prism's footprint hull (hull2, turned positive; two
/// points at least: a flat footprint's shadow is the hull of its offset), a raised part's top outline, a tree's crown
/// 16-gon around its trunk (render/amsterdam.py:742–771).
void build_shadows(const sun::TileCasters& casters, GroundTile& out);

/// Packs a tile's ground for the GPU: each fill's ring points as vertices, its triangles (a ribbon's quads, a ring's
/// earcut, a water piece's fan), its record; each polyline's points and record; each shadow's points, record and
/// triangles (a swept hull's fan over its points twice, a moved outline's earcut, a crown's fan).
[[nodiscard]] GroundGpu pack(const GroundTile& ground);

// ---------------------------------------------------------------- the ground's check on the phones' Bionic

/// The ground's check over the bundled Westerkerk (the app's tiles/amsterdam.atlas), for the emulator's and the phone's
/// Bionic (D16's L0 c, stage T compared by hash): every tile of its finest level built and packed at ladder level 0
/// (the living map's), its GPU words (the ground heap's, then the lines heap's) in the tiles' order, hashed with
/// SHA-256 (its first 8 bytes). The host build computes the same (tests/ground/geometry_test.cpp), and
/// `ground_check_expected` is its hash.
[[nodiscard]] tiles::Result<std::uint64_t> ground_check(const tiles::Pack& pack);

/// The host build's hash of the ground's check.
inline constexpr std::uint64_t ground_check_expected = 0x4F96'C793'603A'609AULL;

/// `ground <hash> ok`, or `ground <hash> FAIL expected <hash>`, or `ground unavailable: <why>`, for the bundled pack in
/// `pack`.
[[nodiscard]] std::string ground_line(const tiles::Pack& pack);

/// ground_line for the pack in `length` bytes of the open file `fd` from `offset` (an APK asset's descriptor).
[[nodiscard]] std::string ground_line(int fd, std::uint64_t offset, std::uint64_t length);

/// The ground of `tile` at ladder `level` (its areas simplified there; land, water and lines whole), in `head`'s frame,
/// in its pack's `style`, and its shadows' casters at that level (sun::solids_of). `origin` is the tile's south-west
/// corner at street level (the residency's).
[[nodiscard]] GroundTile build_ground(const tiles::Tile& tile, const tiles::RenderHead& head, const tiles::Style& style,
                                      std::uint8_t level, P2 origin);

/// A colour of a style the ground paints that a slot of the user's palette moves (style/Palette.hpp's codes), and the
/// slot's own colour in the style, which the palette's colour of it is a move from.
struct GroundSlot {
    std::size_t code = 0;
    std::uint32_t own = 0;
    tiles::StyleRgb colour = 0;
    /// Whether the fills darken it at night (the big roads' asphalt has a night colour of its own).
    bool darkens = true;
};

/// The colours of `style` the ground paints that slots of the palette move, by day or at night, in the order of the
/// fills' palette (passes::ground_palette): the areas' by kind, the squares' other, the mapped surfaces', the land
/// kinds', then the big roads' asphalt. Where two share a colour, the first moves it.
[[nodiscard]] std::vector<GroundSlot> ground_slots(const tiles::Style& style, bool night);

} // namespace atlas::geometry
