// The ground (plan-vector D10 "Ground" and "Water", D5.12's passes 3 and 4, D6, D8's A1 shadows; K9): one registered
// pass, "ground", drawing everything the renders draw on the ground before the objects: the sky's band, the ground
// plate, the land cover and its canopy, the water (its two clips, its gradient and its tint), the areas, the roads,
// the region's rails, big roads and marine works, the tram tracks and the bridges' lines, and the sun's shadows on the
// ground as a stencil union. Its parts live in files of their own (Ground.cpp: the pass, the fills, the plate, the
// decisions and the painter order; Roads.cpp: the roads' and the fills' twin; Lines.cpp: the lines; Water.cpp: the
// water; Shadows.cpp: the shadows; Sky.cpp: the sky), and share one painter order, so every element of the ground takes
// the slot the renders' order gives it (render/amsterdam.py:615 render; geometry/Ground.hpp's groups).
//
// Each frame, on the render thread:
//   - select: the renders' per-camera decisions over the fills of the cover's visible cells (stage F, in double, the
//     port's arithmetic): a fill is drawn where cam.poly keeps it (its near-clipped projection reaches within the
//     margin of the frame) and its area exceeds the least (0.2 or 0.3 CSS px²); the land kinds take the order of their
//     first drawn ring; the water's rings are decided whole, over their pieces; the lines by draw_over's and the
//     marks' rules; the shadows by the radius cut. Exact when the camera rests (every fill projected, as the port does,
//     after a box test that only drops what surely lies beyond the margin), once for a camera: the decisions are kept
//     per tile while the camera stays (DecisionKey), so a frame at rest decides only a tile that lands, and keeps
//     everything when nothing changed. While it moves the box test alone, so a fill it keeps is drawn even under the
//     least area (a fifth of a CSS pixel). The ground's painter slots are laid out from the decisions (ground_slots);
//   - update: the frame's words (the tile table, the slot table, the theme's colours, each tile's visibility bits, the
//     lines' runs and segments), written into this frame slot's buffer;
//   - record: the opaque ground top first (above the water, the water, the land, the plate, the sky), then the
//     translucent elements in the renders' order (the canopy, the water's tint and the end of its clip, the lines, the
//     shadows), each phase at its order among every pass's (ground_order below). Where the moment blurs the shadows,
//     an offscreen phase first draws them into a mask on the port's filter grid and blurs it (Shadows.cpp).
//
// The twin (emit) writes the same elements as the port's SVG elements, at the frame's painter slots.
#pragma once

#include "frame/FrameBlock.hpp"
#include "frame/Pass.hpp"
#include "frame/RenderThreads.hpp"
#include "fx/Clouds.hpp"
#include "geometry/Ground.hpp"
#include "gpu/Descriptors.hpp"
#include "gpu/Memory.hpp"
#include "passes/LightMap.hpp"
#include "passes/LinePieces.hpp"
#include "scene/Pick.hpp"
#include "style/Palette.hpp"
#include "style/Theme.hpp"
#include "sun/BitTiles.hpp"
#include "twin/Emit.hpp"
#include "twin/Twin.hpp"
#include "view/Camera.hpp"
#include "view/Ladder.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace atlas::scene {
struct ResidentTile;
struct PassTile;
} // namespace atlas::scene

namespace atlas::passes {

/// The orders of the ground's translucent phases among every pass's (frame::Phase::order in the translucent slot,
/// the renders' order): other packages' ground elements take theirs between (K16 the water's reflections, glitter and
/// rings, K17 its glints, K15 the setts, K13 the canal names, K16 the quays, K18 the night's pools); the objects'
/// translucent elements come after `objects`.
namespace ground_order {
inline constexpr std::int32_t canopy = 100;
inline constexpr std::int32_t water_reflections = 210; ///< K16
inline constexpr std::int32_t water_tint = 220;
inline constexpr std::int32_t water_glints = 230;  ///< K17
inline constexpr std::int32_t water_glitter = 240; ///< K16
inline constexpr std::int32_t water_rings = 250;   ///< K16
inline constexpr std::int32_t water_end = 290;
inline constexpr std::int32_t over = 500;
inline constexpr std::int32_t designators = 510; ///< the runways' designators (passes/GroundText.cpp)
inline constexpr std::int32_t marks_road = 600;
inline constexpr std::int32_t marks_setts = 610; ///< K15
inline constexpr std::int32_t marks_tram = 620;
inline constexpr std::int32_t canal_names = 650; ///< K13
inline constexpr std::int32_t shadows = 700;
inline constexpr std::int32_t quays = 800; ///< K16
inline constexpr std::int32_t pools = 900; ///< K18
inline constexpr std::int32_t objects = 1000;
} // namespace ground_order

/// The stencil bits the ground uses (painter.slang's GROUND_STENCIL_BITS): the water's winding count (three bits,
/// wrapping) and its w0 clip, the shadows' union, the canopy's union.
namespace ground_stencil {
inline constexpr std::uint32_t water_count = 0x07;
inline constexpr std::uint32_t shadows = 0x08;
inline constexpr std::uint32_t canopy = 0x10;
inline constexpr std::uint32_t water_w0 = 0x40;
/// The app's map's thin water (passes/Water.cpp): where its pieces lie narrower than 1.5 px, their count cleared for
/// the band (the shadows' bit, from the opaque ground to the water's end: their union comes after it), and the band's
/// samples drawn (the walls' material lines' bit, building/windows.slangh's BUILDING_MATERIAL_STENCIL, from the band
/// to the water's end: the lines take it in their phase at order 999, after it), both cleared with the clip.
inline constexpr std::uint32_t water_thin = shadows;
inline constexpr std::uint32_t water_band = 0x20;
/// The app's map's settled streets' marks (Ground::record_streets, in a frame where a tile fades in): every pixel a
/// settled tile's street, bridge or big road inks, which the fading tiles' fills keep off (record_fading_fills), so
/// that a street both tiles hold is drawn once; the canopy's bit, which nothing else holds through the opaque phase,
/// cleared after the fading fills (marks_end) before the canopy's union takes it.
inline constexpr std::uint32_t marks = canopy;
} // namespace ground_stencil

/// How many vertices the record of a quay wall's or a reflection's face draws (ground.slang's FACE_VERTICES: its
/// polygon grown by its stroke and a pixel, a fan of up to three triangles; a circle's or a streak's box, two).
inline constexpr std::uint32_t face_vertices = 9;

/// A draw's flags (shaders/ground/ground.slang's GROUND_ flags).
namespace ground_flag {
inline constexpr std::uint32_t night = 1;       ///< the night colours
inline constexpr std::uint32_t water_level = 2; ///< water_vs: the pieces at their level (wclip)
inline constexpr std::uint32_t visible_all = 4; ///< every fill drawn
inline constexpr std::uint32_t layer = 8;       ///< into the reflections' layer (Ripple.cpp): upright, own colours
inline constexpr std::uint32_t wide = 16;       ///< fill_vs: a ribbon's pavement as wide as its way (the app's map)
inline constexpr std::uint32_t near_clip = 32;  ///< stroke_vs: fixed widths from the near plane on (the app's map)
/// fill_vs: the streets' own draw (the app's map): each off a bridge as wide as its way, the stencil keeping it off the
/// water; without it, under `wide`, such a street is left to that draw
inline constexpr std::uint32_t streets = 64;
/// street_vs and fill_fading_vs: a street narrower on the screen than the draw's least width (push_run's) drawn that
/// wide at the share of it its width covers (ground.slang's least_point; the app's map, with `wide`)
inline constexpr std::uint32_t least = 128;
/// street_vs: a street's or a big road's edges by their coverage where it is narrower on the screen than 8 device px
/// (ground.slang's soft_point; the app's map's streets' own draws, with `wide`)
inline constexpr std::uint32_t soft = 256;
/// stroke_vs: the runs' points are the quay walls' courses', three f32 a point (x, y, z in the tile's metres) in the
/// frame's words (Quays.cpp)
inline constexpr std::uint32_t courses = 512;
} // namespace ground_flag

/// A water piece seen from the frame's camera at one height: at rest Camera.poly's point count, shoelace sum and box
/// (no points where its box surely lies beyond the margin); while the camera moves, whether its box may reach the
/// frame.
struct PieceView {
    std::uint32_t points = 0;
    bool maybe = false;
    double sum = 0;
    double min_x = 0;
    double max_x = 0;
    double min_y = 0;
    double max_y = 0;
};

/// One water piece of a tile, at the street (w0, or the plain water) and at its level (wclip).
struct WaterPiece {
    std::uint32_t fill = 0;
    PieceView street;
    PieceView level;
};

/// One tile's decisions at one camera: its fills' decision bytes (the water's come from every tile's pieces together),
/// its water pieces' views, its strokes' and their widths. While the camera rests the pass keeps them, each with the
/// tile's ground (held, so that its address names that build while it is kept) and the cells they were made for, and
/// decides only the tiles that land.
struct TileDecisions {
    std::shared_ptr<const void> ground;
    std::uint64_t cells = 0;
    std::vector<std::uint8_t> drawn;
    std::vector<WaterPiece> water;
    std::vector<std::uint8_t> stroke_drawn;
    std::vector<double> stroke_width;
    std::vector<std::uint8_t> shadow_drawn; ///< per shadow: within the radius cut (empty: no shadows this frame)
    bool used = false;
};

/// A drawn tile's fill as the frame's loops over every fill read it, a few bytes where a geometry::Fill takes some two
/// hundred: its order, the fill it goes with (no_fill: none), its group, kind and cell, whether it has points, whether
/// it stands for a line (draw_over's radius cut samples it) and whether it lies in its cell's core (Fill::core).
struct HotFill {
    std::uint32_t order = 0;
    std::uint32_t with = 0;
    std::uint16_t group = 0;
    geometry::FillKind kind = geometry::FillKind::area;
    std::uint8_t cell = 0;
    bool points = false;
    bool line = false;
    bool core = false;
};
inline constexpr std::uint32_t no_fill = 0xFFFF'FFFFU;

/// A drawn tile's stroke as lay_out reads it: its order and group.
struct HotStroke {
    std::uint32_t order = 0;
    std::uint16_t group = 0;
};

/// A drawn tile's fills and strokes as the frame's loops read them (HotFill, HotStroke), made once while its ground
/// lives (`held`, so that `ground` names that build); the last frame that drew it.
struct TileHot {
    const geometry::GroundTile* ground = nullptr;
    std::weak_ptr<const void> held;
    std::vector<HotFill> fills;
    std::vector<HotStroke> strokes;
    std::uint64_t drawn = 0;
};

/// One tile the frame draws the ground of: its resident tile, its ground (stage T's, PassTile::cpu) and heap ranges,
/// its visible cells, its place relative to the eye, its decisions and where they lie in the frame's.
struct DrawnTile {
    const scene::ResidentTile* tile = nullptr;
    const scene::PassTile* pass = nullptr;
    const geometry::GroundTile* ground = nullptr;
    const TileHot* hot = nullptr; ///< its fills and strokes as the loops read them
    std::uint64_t cells = 0;
    shaders::TilePlace place{};
    const TileDecisions* decided = nullptr;
    std::uint32_t decisions = 0; ///< the first of its fills' bytes in GroundFrame::drawn
    std::uint32_t strokes = 0;   ///< the first of its strokes' in GroundFrame::stroke_drawn
    std::uint32_t shadows = 0;   ///< the first of its shadows' in GroundFrame::shadow_drawn
    /// Its sun bits this frame (the cover's: K8's, on the CPU, with its quay walls' pieces), and where its texels begin
    /// in set 1's sun_bits with their fade's weight (scene::no_sun: none yet).
    std::optional<sun::TileView> sun;
    std::uint32_t sun_base = 0xFFFF'FFFFU;
    float sun_weight = 1.0F;
    /// Its fade in (the cover's, 0 to 1; its place's scale.w): below 1 its fills are drawn over what lies under it
    /// (Ground::record_fading_fills), its lines at that alpha.
    float fade = 1.0F;
    /// The camera in its own frame, whose metres its points are (GroundFrame::cams): the frame drawn's camera, or for a
    /// tile of another frame (a neighbouring frame cell's, whose origin lies kilometres off) the same camera about its
    /// target taken into that frame. Every decision on its points is made with it.
    const view::Camera* cam = nullptr;
    /// Kept under a tile fading in and nothing else (scene::CoverTile::under): its fills and lines are drawn, its
    /// reflections not (the fading tile's are drawn whole at once, as a tile landing without a fade draws them).
    bool under = false;
};

/// One element of the quay walls (water_layer's quay walls, in water_edges' order, a piece's in turn), each its own
/// path: a piece's wall (its own .3 stroke edging it), a tall wall's lit or unlit bands (TONE: each band of each of its
/// columns its sample lights or not, one path of them), the dark band at its waterline, its coping; its drawn tile, its
/// edge there, its piece and samples (the sun's), its colour as drawn now.
struct QuayFace {
    enum class Kind : std::uint8_t { wall, lit_bands, dark_bands, waterline, coping, courses };
    Kind kind = Kind::wall;
    std::uint32_t tile = 0;
    std::uint32_t edge = 0;
    double ax = 0;
    double az = 0;
    double bx = 0;
    double bz = 0;
    std::uint32_t bands = 0; ///< a bands' path's first sample, `columns` × 3 of them
    std::uint32_t columns = 0;
    std::uint32_t colour = 0; ///< 0xRRGGBB, as the twin draws it (its sample's bit now)
    /// Its light lit and unlit (0xRRGGBB; a waterline's alike), and its sample's place where its light follows one (a
    /// wall's, a coping's), for the GPU's fade between a tile's bits.
    std::uint32_t lit = 0;
    std::uint32_t unlit = 0;
    std::uint32_t sample = 0;
    bool sampled = false;
    /// A courses' path (closeup.py's coursing, at eye level by day): chunk `chunk` of the `chunks` its piece (a to b)
    /// is walked in, its course (metres; a cut stone's from 0.3), and its stroke's width and the path's opacity as the
    /// SVG prints them ('%.2f'); `colour` is its joints'.
    std::uint32_t chunk = 0;
    std::uint32_t chunks = 0;
    double course = 0;
    double width = 0;
    double opacity = 0;
};

/// A line of a quay wall's courses that coursing keeps: its ends in its tile's metres, and on the screen as the port's
/// _seg gives them (CSS px, unprinted): each clipped at the near plane.
struct CourseLine {
    view::Vec3 a;
    view::Vec3 b;
    view::Vec2 pa;
    view::Vec2 pb;
};

/// The courses' paths of the wall piece `wall` (its tile, edge and ends) whose water lies at `wy`, with the region's
/// `course` (metres), as closeup.py's coursing decides them under `cam` (its tile's): the piece in chunks of 5 m at
/// most, a path for each whose course is 1.6 px high or more at its middle's depth, its stroke's width and the path's
/// opacity as printed. Appended to `out` (none for a piece 0.2 m long or less, or a wall under 0.3 m of courses).
void course_paths(const view::Camera& cam, const QuayFace& wall, double wy, double course, std::vector<QuayFace>& out);

/// The lines of the courses' path `f` (QuayFace::Kind::courses) of a wall whose water lies at `wy`, facing (nx, nz),
/// as closeup.py's coursing walks them under `cam` (its tile's): the bed joints, a course apart from the wall's foot
/// up, each kept where its ends lie within 5 px of the frame; then a cut stone's head joints, staggered a course to
/// the next (only where a bed joint was kept). Appended to `out`.
void course_lines(const view::Camera& cam, const QuayFace& f, double wy, double nx, double nz,
                  std::vector<CourseLine>& out);

/// One element of the water's reflections (Amsterdam.reflections, drawn far to near in `<g filter="url(#ripple)"
/// opacity=".92">`, .95 at night), each its own path: a building's mirrored wall (its own .3 stroke edging it), a
/// gable's mirrored triangle, a building's window rows (one path at .55), or a tree's five circles (`<g
/// filter="url(#leaf)">`); then at night the streaks, each an ellipse of the streak gradient; its drawn tile, its
/// faces, circles or streak (GroundFrame::reflection_faces, reflection_circles and reflection_streaks: a wall's or a
/// gable's one face, the rows' several), its colour as drawn now, and where its light follows a sample (a wall's, a
/// gable's), its lit and unlit colours and that sample.
struct Reflection {
    enum class Kind : std::uint8_t { wall, gable, windows, tree, streak };
    Kind kind = Kind::wall;
    std::uint32_t tile = 0;
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::uint32_t colour = 0; ///< 0xRRGGBB, as the twin draws it (its sample's bit now)
    std::uint32_t lit = 0;
    std::uint32_t unlit = 0;
    std::uint32_t sample = 0;
    bool sampled = false;
    /// A tree's leaf filter region in whole device px (x0, y0 in it; x1, y1 past it): `leaf`'s -15% and 130% of its
    /// five circles' box, as SvgFilterRaster takes a region.
    std::array<std::int32_t, 4> region{};
    /// A tree's place in the leaves' field (x | y << 16, each under 4096: leaf_anchor), which its region's centre
    /// reads, so its leaves move with it.
    std::uint32_t anchor = 0;
};

/// Where a reflected tree reads the leaves' field: a hash of its id (x | y << 16, each under 4096). The renders read it
/// at the screen's own pixels, which a moving map slides under the trees; the frame reads each tree's from its own
/// place (the user, 27 October: "The leafs and water streaks should be drawn with the object like buildings are").
[[nodiscard]] std::uint32_t leaf_anchor(std::int64_t id) noexcept;

/// The glints' octaves (the far flicker, 12 November). The water's map lays the glints' field on the water at the
/// home's scale, so a view from 10 km puts 16 to 66 of the field's pixels along each of the screen's and from 15 km
/// 24 to 99: each pixel took one read of a field far finer than itself, a pan of half a pixel moved that read a dozen
/// field pixels on, and the water twinkled, where the renders' glints are one band over the frame at the screen's own
/// pixels at any distance. So a pixel reads the field by its footprint, the field's pixels a device px along the
/// longer of the map's two derivatives there: as it lies while that is at most `as_it_lies` (squared here, as the
/// shader compares it), and beyond it at octave L = log2(footprint / as_it_lies), the field's point halved floor(L)
/// times and once more, each read through the table and the two blended by L's fraction, so the coarser read takes
/// at most `as_it_lies` of its octave's pixels a device px and the finer at most twice that (its share of the blend
/// going to nothing as it nears twice), and a pan, which leaves each pixel's footprint as it was, slides the same
/// glints under it. as_it_lies is 4 over the footprint at the frame's middle, within 1 and 4: 4 at the home (its
/// own frame's most is 3.0, at the top corners, so the home's pixels are the same to the bit), 1 from where the
/// middle takes 4 (1.7 km at the home's pitch, and wherever the middle lies at the horizon or above), so that from
/// there on every pixel's glints are the renders' size or up to twice it. An octave's point is halved about the
/// map's own origin on the water, not about the point the rows were reduced to: `periods` are the whole mirror
/// periods the rows left out on each axis, of which octave n puts back those within 2^n (its own period is 2^n of
/// them), so the glints of every octave keep their places on the water as the frame's middle crosses a period.
struct WaterOctaves {
    float as_it_lies = 16.0F;
    std::array<std::int32_t, 2> periods{};
};

/// The water's streaks' map: where the glints and the ripple read their fields, fixed to the water as a building is
/// fixed to its place (the user, 27 October: "The leafs and water streaks should be drawn with the object like
/// buildings are"). The renders read them at the screen's own pixels, which a moving map slides under the water; the
/// frame lays them on the water's plane (height `water_y`) as the Westerkerk home sees them at its target
/// (amsterdam.py's main camera: yaw 52, pitch 38, dist 430, fov 36, H 915: 3.27 CSS px a metre across its view and
/// that times sin 38 down it, a field's device px per CSS px), so panning, turning and zooming carry them with the
/// water and the home shows them at the renders' scale. For an upright device point (x, y) of camera `cam`'s frame at
/// `density` the fields' point is (r0 · (x, y, 1), r1 · (x, y, 1)) / (r2 · (x, y, 1)), the rows' nine floats returned
/// (r2's negative below the horizon, where alone the plane lies), reduced by whole mirror periods of the fields (twice
/// their `width` and `height`, device px: fx_wrap) about the frame's middle so that the floats keep their precision.
/// `octaves`, where given, takes what the glints' read by a pixel's footprint needs beside the rows (WaterOctaves).
[[nodiscard]] std::array<float, 9> water_map(const view::Camera& cam, double water_y, double density,
                                             std::uint32_t width, std::uint32_t height,
                                             WaterOctaves* octaves = nullptr);

/// A national park's edge's dashes on the ground (G2: the user asked why they moved in their line as the map moved):
/// its dash and its pattern's period in metres, the style's dash and gap (`dash`, CSS px) at the zoom's step, the
/// metres a CSS px takes at the camera's target (`metres_per_px`: its distance over the focal) rounded to a power of
/// two. So at the target's depth a dash is about 1/√2 to √2 of its px, and the dashes change only at a step, where
/// each period is two of the step before's (the dashes counted from the line's first point keep every second start).
/// Within a twelfth of an octave of a step's threshold (the mantissa 1/√2) it is the finer of the two steps about it,
/// the doubled pattern drawn with it by dash_twice's share, so a zoom resting there shows no flip between them: a dash
/// is then 2^(-7/12) to 2^(5/12) of its px.
[[nodiscard]] std::array<double, 2> ground_dash(double metres_per_px, const std::array<double, 2>& dash) noexcept;

/// How much of the doubled pattern (twice ground_dash's dash in twice its period, counted from the same first point)
/// is drawn with it at `metres_per_px`, the rest the pattern itself: 0 outside a twelfth of an octave of a step's
/// threshold, rising linearly in log2 to 1 across it (where ground_dash takes the next step, the doubled pattern's
/// own). A pure function of the zoom, with no memory of the frame before.
[[nodiscard]] double dash_twice(double metres_per_px) noexcept;

/// The words of a dashed run's table before its points' places (passes/Lines.cpp's dash_table): the dash, the period,
/// the doubled pattern's share.
inline constexpr std::uint32_t dash_head = 3;

/// The fields' point (device px) of the water under upright device point (x, y) by map `m` (water_map's), in float as
/// the shaders work it out (fx_water_point), and whether the water's plane lies there (below the horizon).
struct WaterPoint {
    float x = 0.0F;
    float y = 0.0F;
    bool on = false;
};
[[nodiscard]] WaterPoint water_point(const std::array<float, 9>& m, float x, float y) noexcept;

/// The glints' read at upright device point (x, y) by map `m` and its octaves `o`, the fields `width` by `height`
/// device px, in float as glints_fs works it out: the field's point of the first read and, where the pixel's
/// footprint passes o.as_it_lies, the octave of the first, the next octave's point and its share of the blend.
struct GlintsRead {
    WaterPoint first;
    WaterPoint second;
    std::uint32_t octave = 0;
    float blend = 0.0F;     ///< the second read's share; 0 where the field is read as it lies (no second read)
    float footprint = 0.0F; ///< the field's pixels a device px at the point, along the longer derivative
};
[[nodiscard]] GlintsRead glints_read(const std::array<float, 9>& m, const WaterOctaves& o, std::uint32_t width,
                                     std::uint32_t height, float x, float y) noexcept;

struct GroundFrame;
/// The water's height where frame `f` draws it (its first tile's water level; 0 without a tile), the streaks' map's
/// plane.
[[nodiscard]] double water_level(const GroundFrame& f) noexcept;

/// A face of a reflection: its corners in the frame's metres (a gable's three, else four), and the box of its
/// Camera.poly's points (CSS px: min x, min y, max x, max y), which the ripple's layer covers.
struct ReflectionFace {
    std::array<view::Vec3, 4> q{};
    std::uint32_t n = 4;
    std::array<double, 4> box{};
};

/// Amsterdam.reflections' mirrors of a ground tile whatever the camera, as the tile is built (into its mirror heads and
/// walls: each mirrored building's and part's centroid and box, its walls' heights mirrored in the water's plane, its
/// walls of 0.3 m or more with their normals, their samples' places, their gables and window rows), so a frame takes
/// only the radius cut, the depth, the mirror's box against the frame, the facing test and face() of each.
void prepare_reflections(geometry::GroundTile& g);

/// The reflections' work that does not move with the camera, kept from frame to frame (Reflections.cpp): for the drawn
/// tiles (their grounds in the frame's order) their mirrors, trees, street lamps and lit roads each in its scene's
/// order across them, the trees within 9 m of their quay edges and the lit roads' points within 12 m; for each drawn
/// tile its walls' colours in the moment's light, each made as the wall is first drawn in it, its reflected trees'
/// draws, and from its first night its water rings with their sides by bands.
struct ReflectionsKept {
    /// A mirror, tree, street lamp or lit road of a drawn tile: its place in the frame's tiles, its index there.
    struct Ref {
        std::uint32_t tile = 0;
        std::uint32_t index = 0;
    };
    /// A water ring of a drawn tile (a water fill that is no island) with its sides filed by bands of z, so the night
    /// streaks' test of a point on the water reads only the sides of the point's band: its fill, its bands (from z0,
    /// `step` metres each, [at, at + bands] of the tile's band_at, each band's first side there and the next band's
    /// after it), the sides by their place i in the ring (its other end the one before).
    struct WaterRing {
        std::uint32_t fill = 0;
        double z0 = 0;
        double step = 1;
        std::uint32_t bands = 1;
        std::uint32_t at = 0;
    };
    /// An element of a drawn tile by its scene's order: that order, and its index in the tile.
    struct Ordered {
        std::uint64_t order = 0;
        std::uint32_t index = 0;
    };
    /// A group of a drawn tile's mirror heads (those whose centres lie in one of its 16 × 16 squares): the box over
    /// theirs as mirror_box widens them, so that a frame tests the group before its heads.
    struct Group {
        double x0 = 0;
        double x1 = 0;
        double z0 = 0;
        double z1 = 0;
        double y0 = 0;
        double y1 = 0;
    };
    /// Which of a drawn tile's trees (lit roads' points) lie near one of a tile's quay edges (near_water reads every
    /// drawn tile's edges, each in its own tile's metres, so it reads another tile's too): that tile's serial, and the
    /// trees' (points') indices.
    struct Near {
        std::uint64_t serial = 0;
        std::vector<std::uint32_t> at;
    };
    /// A drawn tile's own: its ground (held while it is drawn, else watched while it is kept for a few lays, `laid`
    /// the last it was drawn in); its mirror heads, trees, street lamps and lit roads each by its scene's order, a tie
    /// in the tile's own (made with it, so the lists across the drawn tiles are merged as the tiles drawn change, not
    /// sorted again); each mirror head's place in `mirrors`, and its group; each wall's colour lit and unlit (0xRRGGBB,
    /// made in the moment's generation `made`, 0: not yet); whether each of its lit roads' points lies within 12 m of
    /// a quay edge; each tree's five circles' fifteen draws from random.Random(its id) (its first in `draws`, -1: not
    /// drawn yet); its water rings by bands (made the first night it is drawn). Its quay edges filed by near_water's
    /// cells (sorted keys, each one's first in `edge_list` and the next one's after it), their box and its trees' and
    /// lit points' boxes (x0, x1, z0, z1; empty while x1 < x0); which of its trees and points lie near each drawn
    /// tile's edges (its own among them), made as the two are first drawn together.
    struct Tile {
        std::shared_ptr<const void> ground;
        std::weak_ptr<const void> watched;
        const void* key = nullptr;
        std::uint64_t serial = 0;
        std::uint64_t laid = 0;
        std::vector<Ordered> mirrors_by_order;
        std::vector<Ordered> trees_by_order;
        std::vector<Ordered> lamps_by_order;
        std::vector<Ordered> roads_by_order;
        std::vector<std::uint32_t> places;
        std::vector<Group> groups;
        std::vector<std::uint16_t> group_of;
        std::vector<std::uint32_t> lit;
        std::vector<std::uint32_t> unlit;
        std::vector<std::uint32_t> made;
        std::vector<std::uint8_t> road_near;
        std::vector<std::int32_t> draws_at;
        std::vector<double> draws;
        bool banded = false;
        std::vector<WaterRing> rings;
        std::vector<std::uint32_t> band_at;
        std::vector<std::uint32_t> sides;
        std::vector<std::uint64_t> edge_keys;
        std::vector<std::uint32_t> edge_first;
        std::vector<std::uint32_t> edge_list;
        std::array<double, 4> edge_box{0, -1, 0, 0};
        std::array<double, 4> tree_box{0, -1, 0, 0};
        std::array<double, 4> road_box{0, -1, 0, 0};
        std::vector<Near> near_trees;
        std::vector<Near> near_roads;
        bool used = false;
    };
    /// A run of a frame's elements before the sort, all of one depth (a mirror's walls, its gables, its window rows, a
    /// tree): that depth, its first element's place in the renders' list (its mirror's place in `mirrors`, then its
    /// own among its mirror's elements), and its elements [first, first + count) of the frame's, in their places'
    /// order. No other element's place lies between two of a run's, so the runs sorted far to near, a tie by place,
    /// give the renders' order.
    struct Run {
        double depth = 0;
        std::uint64_t place = 0;
        std::uint32_t first = 0;
        std::uint32_t count = 0;
    };
    /// The drawn tiles' grounds the lists were laid for, in the frame's order, those kept under tiles fading in (which
    /// come last) left off and null for one before a tile drawn.
    std::vector<const void*> grounds;
    std::vector<Tile*> drawn; ///< each drawn tile's own, in the frame's order (`none` for one kept under)
    std::vector<std::unique_ptr<Tile>> tiles;
    Tile none; ///< a tile kept under one fading in (DrawnTile::under): no mirrors, trees, lamps, roads or water rings
    std::vector<Ref> mirrors; ///< S['buildings'] + S['parts'], each in its source order (a tile's mirror heads)
    std::vector<Ref> trees;   ///< S['trees'] in its source order, those within 9 m of a quay edge
    std::vector<Ref> lamps;   ///< S['nodes']'s street lamps in their order
    std::vector<Ref> roads;   ///< S['roads']'s lit roads in their order
    bool roads_near = false;  ///< the drawn tiles' road_near made for this lay (the first night frame after it)
    std::uint64_t lays = 0;
    std::uint64_t serials = 0;
    /// The moment the walls' colours are made in (its theme block, its sun, night and overcast, as bytes), and its
    /// generation.
    std::vector<std::uint8_t> moment;
    std::uint32_t generation = 0;
    /// A thread's scratch for the tiles' mirrors it takes (decide_reflections, on the ground's team): a mirror's
    /// gables and its window rows' faces, each footprint point's screen points (made_for: the mirror they were made
    /// for, counted in `mirror_count`), the clipped points of a face, each group's place against the frame.
    struct Taker {
        std::vector<Reflection> gables;
        std::vector<ReflectionFace> rows_faces;
        std::vector<view::Vec2> base_at;
        std::vector<view::Vec2> top_at;
        std::vector<std::uint64_t> made_for;
        std::uint64_t mirror_count = 0;
        std::vector<view::Vec3> cs;
        std::vector<std::uint8_t> group_box;
    };
    /// A drawn tile's mirrors' elements at the frame, their runs and their faces, each first in its own tile's lists
    /// (merged in the frame's order).
    struct Mirrored {
        std::vector<Reflection> elements;
        std::vector<Run> runs;
        std::vector<ReflectionFace> faces;
    };
    /// A frame's scratch, kept for its room: its elements and their runs before the sort, each drawn tile's mirrors'
    /// (in the frame's order) and the order the team takes the tiles in, each taker's own.
    std::vector<Reflection> elements;
    std::vector<Run> runs;
    std::vector<Mirrored> mirrored;
    std::vector<std::uint32_t> order;
    std::vector<Taker> takers;
    std::vector<std::uint8_t> flags;
    std::vector<Ordered> near_by_order;
    std::vector<std::vector<Ordered>> near_lists;
};

/// A circle of a tree's reflection, CSS px (as the SVG prints them at rest).
struct ReflectionCircle {
    double cx = 0;
    double cy = 0;
    double r = 0;
};

/// A night streak on the water: its ellipse (CSS px) and opacity, as the SVG prints them at rest.
struct ReflectionStreak {
    double cx = 0;
    double cy = 0;
    double rx = 0;
    double ry = 0;
    double opacity = 0;
};

/// A glint of the sun's glitter on the water (water_layer's, in `<g fill="#FFF7E2" style="mix-blend-mode:screen">`):
/// its ellipse (CSS px) and opacity, as the SVG prints them at rest.
struct Glint {
    double cx = 0;
    double cy = 0;
    double rx = 0;
    double ry = 0;
    double opacity = 0;
};

/// A street lamp's pool at night (amsterdam.py:847: `<ellipse fill="url(#pool)">` of 10 m about its foot): its centre
/// and radii in CSS px, as the SVG prints them at rest.
struct LampPool {
    double cx = 0;
    double cy = 0;
    double rx = 0;
    double ry = 0;
};

/// A lit street's run at night (render's night light, amsterdam.py:821: a lit road's points ahead of the near plane
/// within the radius cut, `<path d="M…" stroke-width="%.1f"/>` in the glow's group): its points in
/// GroundFrame::lit_run_points, [first, first + count) (CSS px, as the SVG prints them at rest), its width (CSS px,
/// '%.1f' at rest), and its wet core's ('%.1f' of that width times 0.3).
struct LitRun {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    double width = 0;
    double core = 0;
};

/// A band of the drizzle's rings (water_layer's `<rect fill="url(#rings)">`, one per glint band at eye level): its rows
/// (CSS px, as the SVG prints the rect at rest) and the pattern's transform there, translate(tx 0) scale(kx ky).
struct RingBand {
    double y0 = 0;
    double y1 = 0;
    double tx = 0;
    double kx = 1;
    double ky = 1;
    std::int32_t index = -1; ///< its glint band's place (the pattern `rings%d`); -1: the whole frame's `rings`
};

/// A fill's decision byte: drawn (at the street's height for the water), drawn at its water level.
namespace drawn_bit {
inline constexpr std::uint8_t street = 1;
inline constexpr std::uint8_t level = 2;
} // namespace drawn_bit

/// The frame's camera as Ground::cull_thin tests the app's map's thin edges with it (passes/Water.cpp), in
/// eye-relative metres: the planes through the eye of the view's sides 2 CSS px out (css_of's x within [-2, width + 2],
/// y within [-2, height + 2], for the snap at rest and the vertex stage's float), its forward axis and the near plane,
/// and the device px a unit of tangent spans.
struct ThinView {
    std::array<std::array<double, 3>, 4> sides{};
    std::array<double, 3> forward{};
    double near = 0;
    double px = 0;

    explicit ThinView(const shaders::FrameCamera& c);
};

/// Whether thin_of folds every thin edge of chunk `k` at tile place `p`, drawn at heights y0 to y1 (its pieces'
/// levels, or the street), or draws it wholly off the screen: its box before the near plane, where thin_px is
/// LEAST_PX at both ends of each edge; or, where the box lies within 60 degrees of the view's axis (its least depth at
/// least half its farthest point's distance, so that the vertex stage's float keeps thin_px within 5 % and the snap at
/// rest moves no corner across a side), its water at least LEAST_PX wide on the screen at both ends of each edge, or
/// the box, with the bands' reach beyond their water, wholly in front of the eye and off the screen. thin_px's width at
/// an end w with the point wm across the water from it is at least px · W · H · min(1, sx) / D² device px for the
/// water's width W, the eye's height H over it, the tile's x scale sx and the farther D of w and wm from the eye: the
/// eye and the line along the edge through their middle (thin_px's direction on the screen) span a plane from which
/// the rays to w and wm lie at angles whose sines are at least W · H · min(1, sx) / (2 · D²), and on the screen a
/// point lies at least focal times that sine from the line in which the plane cuts it, w and wm on either side. A band
/// drawn wider than its water reaches LEAST_PX / 2 over its width's share of a px beyond its middle: at most
/// 0.75 · max(1, sx) metres over that bound a metre.
[[nodiscard]] bool thin_folded(const geometry::ThinChunk& k, const shaders::TilePlace& p, const ThinView& v, double y0,
                               double y1);

/// One element of the coaster tracks' shadows (draw_over's, in coasters.draw's order), each its own path: a post's,
/// from its foot along the ground (its track's point `first`), or a run of its track's points' shadows ahead of the
/// near plane ([first, first + count)); its drawn tile and its track there, its width (CSS px, as printed at rest). In
/// the app's map (GroundFrame::grounded) the run is all its track's points, from the near plane on, and the width its
/// metres on the ground, each point px at its own depth (LINE_METRES).
struct TrackShadow {
    std::uint32_t tile = 0;
    std::uint32_t track = 0;
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    double width = 0;
    bool post = false;
};

/// What the decisions of a frame at rest depend on besides the tiles: the double camera (its eye, axes, focal,
/// principal point, size and near plane), the radius cut (its radius and target), the plate's half side, and the
/// moment's switches; bit for bit.
struct DecisionKey {
    std::array<std::uint64_t, 24> bits{};
    [[nodiscard]] bool operator==(const DecisionKey&) const noexcept = default;
};

/// What the ground decided for a frame (select), shared by its parts and by the twin.
/// Where the world draws (beyond 18 km, ENGINE.md step 5), the plate under one drawn tile's cell or tile: its entry in
/// the tile table, and its west, north, east and south in the tile's metres (about its south-west corner).
struct TilePlate {
    std::uint32_t tile = 0;
    float x0 = 0.0F;
    float z0 = 0.0F;
    float x1 = 0.0F;
    float z1 = 0.0F;
};

struct GroundFrame {
    /// The parts the map leaves out this frame (the camera state's, style::camera_part): the ground decides none of
    /// its own of them, so none is laid or drawn.
    std::uint64_t left_out = 0;
    [[nodiscard]] bool out(std::uint64_t part) const noexcept { return (left_out & part) != 0U; }
    bool valid = false;
    bool exact = false; ///< the decisions are the port's (the camera rests)
    bool weather = false;
    bool night = false;
    bool engine = false; ///< the renders' radius cut applies
    /// The world draws this frame (FrameState::world): no plate but under each tile drawn. A frame at rest decides
    /// again when it comes or goes (the world's packs landing, the camera's world_under flag), as the plate does.
    bool world = false;
    /// The app's map (FrameState::grounded): a line px wide and a coaster track's shadow take their width at each of
    /// their points (LINE_METRES) rather than at their one point, a line of a fixed width is drawn from the near plane
    /// on (ground_flag::near_clip), and a street, a big road's asphalt and a runway's or a taxiway's pavement are as
    /// wide as their way (ground_flag::wide), a street off a bridge kept off the water (ground_flag::streets) and a
    /// bridge's lines at its street's edges (each run its mirror's words on, from LINE_DASH_SHIFT), where the renders'
    /// frames leave out a line's segment with an end behind the near plane and lay those pavements half as wide.
    bool grounded = false;
    /// In the app's map, a tile fades in (Ground::record_fading_fills draws one): the settled tiles' streets, bridges
    /// and big roads mark the pixels they ink in the stencil (ground_stencil::marks), and the fading tiles' fills keep
    /// off them, so that a street both hold is the settled one's through the fade (Ground::draw_marks).
    bool marks = false;
    double radius = 0;
    double target_x = 0;
    double target_z = 0;
    double ground_r = 1500;
    bool plate = false; ///< the plate is drawn
    std::vector<DrawnTile> tiles;
    /// Where the world draws, the plate under the drawn tiles' drawn cells alone (no whole plate then): the world shows
    /// beyond the countries' tiles and never inside one.
    std::vector<TilePlate> tile_plates;
    /// The cameras of the drawn tiles' other frames (DrawnTile::cam), this frame's: the frames are plate carrée about
    /// their origins, so the camera keeps its bearing and pitch and only its target moves (view::convert's degrees);
    /// across a frame cell the frames' x scales differ by under 1 %, which no decision tells.
    std::vector<std::pair<view::GroundFrame, std::shared_ptr<const view::Camera>>> cams;
    std::vector<std::uint8_t> drawn;        ///< per fill of the drawn tiles (DrawnTile::decisions): drawn_bit
    std::vector<std::uint8_t> stroke_drawn; ///< per stroke of the drawn tiles (DrawnTile::strokes)
    std::vector<double> stroke_width;       ///< per stroke: its width this frame, CSS px (as printed at rest)
    std::vector<std::uint8_t> shadow_drawn; ///< per shadow of the drawn tiles (DrawnTile::shadows): drawn
    /// The app's map's thin edges the vertex stage may draw this frame (Ground::cull_thin), by drawn tile in `tiles`'
    /// order: runs of a tile's edges (its place in `tiles`, the first edge among its own and their count).
    struct ThinRun {
        std::uint32_t tile = 0;
        std::uint32_t first = 0;
        std::uint32_t count = 0;
    };
    std::vector<ThinRun> thin_runs;
    /// Whether the drawn tiles come from more than one scene with a window among them (a window beside another pack's
    /// tiles, or two windows: a frame cell's pack holds a scene a window): the ground is then ordered by its elements
    /// across them (geometry::OrderKey), each drawn fill and stroke at its rank among its group's, as one scene holding
    /// them all would order them; else each at its own scene's order.
    bool mixed = false;
    std::vector<std::uint32_t> fill_rank;   ///< per fill of the drawn tiles, where mixed: its rank in its group
    std::vector<std::uint32_t> stroke_rank; ///< per stroke of the drawn tiles, where mixed: its rank in its group
    /// The land kinds' ranks (-1: none drawn), by the kind's place in the pack's `land` table.
    std::array<std::int32_t, geometry::group::land_kinds> kind_rank{};
    /// Each group's slot base relative to the pass's first ground slot, or its first tail slot for a group of the
    /// tail (slot = base + order · stride + sub), and stride.
    std::array<std::int64_t, geometry::group::count> base{};
    std::array<std::uint32_t, geometry::group::count> stride{};
    std::array<bool, geometry::group::count> used{};
    std::array<bool, geometry::group::count> tail{}; ///< laid out in the tail: over the canal names (the shadows)
    std::uint32_t slots = 0;                         ///< the ground's painter slots this frame
    std::uint32_t tail_slots = 0;                    ///< and its tail's (frame::Pass::ground_tail_slots)
    bool water = false;                              ///< any water drawn (at the street's height)
    bool canopy = false;
    /// The ground shadows: the moment casts them (by day, the sun up, the region's), the sun toward which (the moment's
    /// bucket, sun::bucket_of), and whether any is drawn.
    bool casting = false;
    double sun_x = 0;
    double sun_y = -1;
    double sun_z = 0;
    bool shadows = false;
    /// draw_over's park shadows: by day with the moment's own sun (th['_L'], `light`) over 0.05; the woods' drawn
    /// (their trees' bits among each tile's shadows'), a union of its own; the coaster tracks', element by element.
    bool park_sun = false;
    bool planted = true; ///< the woods' planted trees drawn, and so their shadows (the palette's guesses on)
    /// A guessed roof's shape drawn as the plain box in its place (the palette's guesses off: FRAME_PLAIN_ROOFS), so
    /// mirrored so in the water.
    bool plain_roofs = false;
    std::array<double, 3> light{};
    bool woods = false;
    std::vector<TrackShadow> track_shadows;
    /// The quay walls' elements this frame (with weather alone).
    std::vector<QuayFace> quays;
    /// The water's reflections this frame (with weather, where the water is drawn), far to near, and their faces and
    /// circles.
    std::vector<Reflection> reflections;
    std::vector<ReflectionFace> reflection_faces;
    std::vector<ReflectionCircle> reflection_circles;
    std::vector<ReflectionStreak> reflection_streaks;
    /// The sun's glitter on the water this frame (by day under a clear sky, with weather, where the water is drawn).
    std::vector<Glint> glints;
    /// The drizzle's rings on the water this frame (th['wet']): its bands.
    std::vector<RingBand> ring_bands;
    /// The street lamps' pools at night (S['nodes']'s order across the drawn tiles): each ellipse (CSS px).
    std::vector<LampPool> lamp_pools;
    /// The lit streets at night (S['roads']'s order across the drawn tiles): their runs and the runs' points; the
    /// glow's opacity (.3 with weather, .4 without); and whether their wet cores are drawn (th['wet']).
    std::vector<LitRun> lit_runs;
    std::vector<view::Vec2> lit_run_points;
    double lit_opacity = 0;
    /// The night's light by the maps (passes/LightMap.hpp), where the camera's flag asks for it at night: the tiles of
    /// `tiles` whose maps this frame draws, each with its map as the pass keeps it, and for every tile whether its
    /// lamps' light is its map's (their ellipses left out).
    struct LightDrawn {
        std::uint32_t tile = 0;
        LightEntry* entry = nullptr;
    };
    std::vector<LightDrawn> light_tiles;
    std::vector<std::uint8_t> light_mapped;
    bool wet = false;
    /// The glints' rect this frame (with weather, where the water is drawn, at a map pitch, in full mode), and its
    /// opacity.
    bool wind_glints = false;
    double wind_glints_opacity = 0;
    /// Whether this frame's decisions are the last frame's, kept: the camera rests as it did, over the same tiles.
    bool kept = false;
    /// render's #sky and #wgrad rows (y1 and y2 as the SVG prints them), the horizon's row.
    double horizon = 0;
    double sky_y1 = 0;
    double sky_y2 = 0;
    /// sky_layer's sun (away from eye level, with weather and the horizon on the frame, by day, its point within the
    /// margins): its point ('%.1f'), its glow's radius (170, 230 when overcast) and whether it is overcast (the grey
    /// glow's opacities, and no disc).
    bool glow = false;
    double glow_x = 0;
    double glow_y = 0;
    double glow_r = 0;
    bool overcast = false;
    /// sky_layer's clouds and their shadows (with weather and the horizon on the frame, in full mode: their rects
    /// are all filter, as the glints'): the two filters' matrices as the render prints them, cloudsh2's offset at the
    /// frame's density, and the rows of the filters' region (fx/Clouds.hpp).
    bool clouds = false;
    fx::CloudMatrix cloud_matrix;
    fx::CloudMatrix cloud_shadow_matrix;
    fx::CloudOffset cloud_offset;
    std::uint32_t cloud_rows = 0;
    /// sky_layer's city glow at night: its gradient's rows (y1 and y2, '%.0f') and its rect's height (`hb`, '%.1f').
    bool city_glow = false;
    double city_y1 = 0;
    double city_y2 = 0;
    double sky_bottom = 0;
    double wgrad_y1 = 0;
    double wgrad_y2 = 0;
};

/// render/city.py:41 Camera.poly and :72 area in double, the port's arithmetic: the near-clipped polygon's point count,
/// whether its box reaches within the margin of the frame, its box, and its shoelace sum (area: |sum| / 2).
struct ProjectedPoly {
    std::size_t points = 0;
    bool inside = false;
    double sum = 0;
    double min_x = 0;
    double max_x = 0;
    double min_y = 0;
    double max_y = 0;
    /// One edge of Camera.poly's near clip: a, if ahead, and the crossing to b.
    static void clip_edge(const view::Vec3& a, const view::Vec3& b, double near, std::vector<view::Vec3>& out);
};

/// Camera.poly of `pts` at height y with margin `margin`; `cs` and `sp` are scratch (the clipped polygon's camera
/// coordinates and screen points stay in them).
[[nodiscard]] ProjectedPoly project_poly(const view::Camera& cam, std::span<const geometry::P2> pts, double y,
                                         double margin, std::vector<view::Vec3>& cs, std::vector<view::Vec2>& sp);

/// project_poly's scratch, one for each thread that decides tiles (Ground::decide_tile).
struct PolyScratch {
    std::vector<view::Vec3> cs;
    std::vector<view::Vec2> sp;
};

/// The twin's Camera.poly: a tile-local ring at height y as the vertex stage projects it (twin::Projector: the float
/// camera, snapped at rest), clipped at the near plane in its camera coordinates as Camera.poly clips. Appends its CSS
/// points to `out`; returns how many.
std::size_t twin_ring(const twin::Projector& projector, const shaders::TilePlace& place,
                      std::span<const geometry::P2> ring, geometry::P2 origin, double y, std::vector<twin::Point>& out);

/// The twin's line_d: a polyline's runs of points ahead of the near plane, each a subpath of two points or more.
/// Appends the points to `points` and each run's end (one past its last point) to `ends`.
void twin_runs(const twin::Projector& projector, const shaders::TilePlace& place, std::span<const geometry::P2> line,
               geometry::P2 origin, double y, std::vector<twin::Point>& points, std::vector<std::uint32_t>& ends);

/// Where the twin puts a tile's points (L1 holds them to the port's prints): for a tile in the frame drawn, the port's
/// own arithmetic, the frame's double camera (view::Camera) with Camera.poly's near clip and line_d's runs, each point
/// as the SVG prints it ('%.1f') when the camera rests, as the vertex stage snaps it; for a tile still in another frame
/// while the frames blend, the vertex stage's float maths (twin::Projector over the tile's place).
class TwinPlacer {
public:
    /// The placer of a frame whose view is `cam` (state.view's camera).
    TwinPlacer(const frame::FrameState& state, const view::Camera& cam);
    /// Camera.poly of tile `t`'s ring at height y (no margin test): appends its CSS points, returns how many (0 below
    /// 3).
    std::size_t ring(const DrawnTile& t, std::span<const geometry::P2> ring, double y, std::vector<twin::Point>& out);
    /// A ring in the frame's own metres (the plate's).
    std::size_t frame_ring(std::span<const geometry::P2> ring, double y, std::vector<twin::Point>& out);
    /// line_d of tile `t`'s polyline at height y: its runs of points ahead of the near plane, each of two points or
    /// more; appends the points and each run's end.
    void runs(const DrawnTile& t, std::span<const geometry::P2> line, double y, std::vector<twin::Point>& points,
              std::vector<std::uint32_t>& ends);
    /// The tram tracks' and the bridges' loops: every point ahead of the near plane, joined (`[p for p in pts if p]`),
    /// one subpath of two points or more.
    void joined(const DrawnTile& t, std::span<const geometry::P2> line, double y, std::vector<twin::Point>& points,
                std::vector<std::uint32_t>& ends);
    /// Tile `t`'s point p at height y, as the vertex stage places it (none behind the near plane).
    [[nodiscard]] std::optional<twin::Point> at(const DrawnTile& t, geometry::P2 p, double y) const;
    /// Camera.poly of tile `t`'s face of corners `q` (no margin test): appends its CSS points, returns how many (0
    /// below 3).
    std::size_t poly(const DrawnTile& t, std::span<const view::Vec3> q, std::vector<twin::Point>& out);

private:
    [[nodiscard]] bool exact(const DrawnTile& t) const noexcept;
    std::size_t exact_ring(std::span<const geometry::P2> ring, double y, std::vector<twin::Point>& out);
    /// A point of the port's arithmetic, printed at rest.
    [[nodiscard]] twin::Point point(view::Vec2 s) const;

    const frame::FrameState& state_;
    const view::Camera& cam_;
    twin::Projector projector_;
    std::vector<view::Vec3> cs_;
};

/// render's `far` in engine mode: math.hypot(x - TX, z - TZ) > RAD, the squares deciding where they tell.
[[nodiscard]] bool beyond_radius(double x, double z, double tx, double tz, double radius) noexcept;

/// face()'s test (amsterdam.py:610) of a face's corners: Camera.poly (camera coordinates clipped at the near plane,
/// each edge as the port clips it) keeps three points or more, their box within `margin` of the frame, their shoelace
/// area over `least` (`strictly` over it, else at least it). `cs` is scratch (the clipped camera coordinates stay in
/// it); `box`, where given, takes the points' box (CSS px: min x, min y, max x, max y) of a face it keeps.
[[nodiscard]] bool face_kept(const view::Camera& cam, std::span<const view::Vec3> q, double margin, double least,
                             bool strictly, std::vector<view::Vec3>& cs, std::array<double, 4>* box = nullptr);

/// Whether sample `i` of a drawn tile's bits is lit now (none before its bits come).
[[nodiscard]] bool sun_bit(const DrawnTile& t, std::uint32_t i) noexcept;

/// How lit sample `i` of a drawn tile draws now (K8's lit_amount: its bits before and now, the tile's fade).
[[nodiscard]] double sun_amount(const DrawnTile& t, std::uint32_t i) noexcept;

/// A quay's colours before the light (0xRRGGBB): its wall's, its waterline's for the frame's day or night and its
/// coping's, the tile's own moved with the user's palette's quay walls (style::paint; null: today's, the tile's own).
struct QuayColours {
    tiles::StyleRgb wall = 0;
    tiles::StyleRgb waterline = 0;
    tiles::StyleRgb coping = 0;
};
[[nodiscard]] QuayColours quay_colours(const geometry::GroundTile& g, const style::PaletteBlock* palette,
                                       bool night) noexcept;

/// A colour between unlit and lit (0xRRGGBB) by `k`, as building_colour mixes them, packed RGBA8 opaque (r in the low
/// byte).
[[nodiscard]] std::uint32_t lit_mix(std::uint32_t lit, std::uint32_t unlit, double k) noexcept;

/// A fill's or stroke's colour this frame as the SVG prints it (ARGB): its literal, or the theme's (a road's at night
/// five times darker again).
[[nodiscard]] std::uint32_t paint_argb(const geometry::Paint& paint, bool night, const style::ThemeBlock& th) noexcept;

/// Python's '%.<decimals>f' of v read back as the SVG's reader reads it (the exact binary value rounded to nearest,
/// ties to even): what the renders print.
[[nodiscard]] double printed(double v, int decimals);

/// What a box says of Camera.poly's margin test: it surely drops what lies in it, it cannot tell, or (a cell's) what
/// lies in it surely projects into the frame, or within the narrowest margin of its fills (so it drops none).
enum class Box : std::uint8_t { outside, unknown, inside, within };
[[nodiscard]] Box box_test(const view::Camera& cam, const geometry::Fill& f, double y, double margin);
/// draw_over's near(pts) in engine mode: the line's samples' box (`near`, geometry::near_box) wholly within the radius
/// or wholly beyond it, else near_radius over its samples.
[[nodiscard]] bool near_line(const GroundFrame& f, std::span<const geometry::P2> line,
                             const std::array<double, 4>& near);

/// A tile cell's box (its fills' boxes at their heights): outside the frame by the widest of their margins, wholly
/// inside the frame, or neither.
[[nodiscard]] Box cell_test(const view::Camera& cam, const geometry::CellBox& c);

/// A rectangle of the upright view's device px, [x0, x1) × [y0, y1).
struct PixelBox {
    std::int32_t x0 = 0;
    std::int32_t y0 = 0;
    std::int32_t x1 = 0;
    std::int32_t y1 = 0;

    [[nodiscard]] bool empty() const noexcept { return x0 >= x1 || y0 >= y1; }
    [[nodiscard]] bool contains(std::int32_t x, std::int32_t y) const noexcept {
        return x >= x0 && x < x1 && y >= y0 && y < y1;
    }
    friend bool operator==(const PixelBox&, const PixelBox&) = default;
};

/// One of the ripple's blur passes this frame: vImage's square box of `side`, or one of WebKit's separable boxes along
/// `axis` (0 x, 1 y), over `region`.
struct RipplePass {
    bool square = false;
    std::uint32_t side = 0;
    std::uint32_t axis = 0;
    std::uint32_t left = 0;
    std::uint32_t right = 0;
    PixelBox region;
};

/// What the ripple's stages cover this frame (Ripple.cpp): the layer's content (its draw's render area), the
/// displacement's region, each blur pass's, and the result's (the composite's). Beyond the result's region the filter's
/// result is transparent: the layer's content moved by the displacement's reach and spread by the boxes' reaches.
struct RipplePlan {
    PixelBox layer;
    PixelBox displace;
    std::vector<RipplePass> passes;
    PixelBox out;
    std::int32_t rx = 0; ///< the blur passes' reaches summed along x
    std::int32_t ry = 0; ///< and along y: the fused stages take them where neither passes ripple.slang's RIPPLE_REACH
    /// The fused stages' tiles over `out` (ripple.slang's RIPPLE_TILE result pixels a side), and how many of them some
    /// element of the layer reaches (its box spread as `out` is): the others' result is nothing, and they are not
    /// computed.
    std::uint32_t tiles = 0;
    std::uint32_t tiles_reached = 0;
};

/// What the lit streets' layers and the glow's filter cover this frame (LitGlow.cpp), in the layers' px (the view's
/// upright device px and the margin about them): whether the glow is drawn (none where its group's box has no width or
/// height, or its filter's output misses the frame); whether its filter runs (in full mode with the byte tables bound:
/// else its layer is screened as it is, as the port draws the group with the filters off); its layer's drawn box (the
/// render pass's area); the filter's input (whose edge texels repeat past it) and its three passes' regions, each what
/// the next reads; the composite's region (the filter's output within the frame: beyond it the result is
/// transparent); and the cores' layer's box (the frame, on a wet night; empty otherwise).
struct GlowPlan {
    bool glow = false;
    bool filtered = false;
    PixelBox layer;
    PixelBox input;
    std::array<PixelBox, 3> passes{};
    PixelBox out;
    PixelBox cores;
    std::uint32_t side = 0; ///< vImage's square box
    friend bool operator==(const GlowPlan&, const GlowPlan&) = default;
};

struct SoftShadows; // below

/// The soft shadows' mask pass (passes/Shadows.cpp): the shadows' union drawn into 4x R8 samples cleared at its start
/// and resolved into an R8 mask, which it leaves in the colour layout; `clear_resolve`: the mask cleared at the start
/// too, VK facts' blur check's other way (passes/BlurCheck.hpp).
[[nodiscard]] gpu::Result<vk::raii::RenderPass> soft_mask_pass(const vk::raii::Device& d, bool clear_resolve);
/// The blur's set (shaders/ground/shadow_blur.slang): the grid, the mask, the last pass's texels and this pass's.
[[nodiscard]] std::array<gpu::Binding, 4> soft_blur_bindings() noexcept;
struct RippleLayer; // below
struct GlowLayer;   // below
/// Each lets go of its targets (Ground::release_targets): what is of the view's size, and the result it held.
void release_soft_targets(SoftShadows& s) noexcept;
void release_ripple_targets(RippleLayer& s) noexcept;
void release_glow_targets(GlowLayer& s) noexcept;
/// A part whose targets the device refused (at a prepare, or for a new output): what of them was made goes (`release`)
/// and the part is set aside whole, `part` into `aside`, its objects kept, so the frame draws without it until the next
/// Ground::prepare_targets makes them. Nothing where its objects were refused (`part` is null).
template <typename Part>
void set_aside(std::unique_ptr<Part>& part, std::unique_ptr<Part>& aside, void (*release)(Part&) noexcept) noexcept {
    if (!part) return;
    release(*part);
    aside = std::move(part);
}

/// The user's palette's table for the fills (ground.slang's repainted): `palette_pairs` pairs of a fill's colour word
/// today and the user's, each at its colour's hash (palette_hash) or the first free pair after it, for the frame's day
/// or night: each land kind's, area kind's and mapped surface's colour of `style` whose slot `palette` changes (with
/// the big roads' asphalt, the asphalt's), moved with its slot (style::paint), and at night the same five and a half
/// and five times darker, as the fills' night colours are. Empty where `palette` (null: today's) changes none.
inline constexpr std::uint32_t palette_pairs = 256;
[[nodiscard]] std::vector<std::uint32_t> ground_palette(const tiles::Style& style, const style::PaletteBlock* palette,
                                                        bool night);
/// The same for the fills of every style of `styles` (the packs a frame draws: the active one's, the coarser one's
/// around it and its neighbours'), each style's colours after those of the styles before it; a colour two styles move
/// alike takes the first's move.
[[nodiscard]] std::vector<std::uint32_t> ground_palette(std::span<const tiles::Style* const> styles,
                                                        const style::PaletteBlock* palette, bool night);
/// The pair a colour word's search starts at (ground.slang's repainted).
[[nodiscard]] constexpr std::uint32_t palette_hash(std::uint32_t c) noexcept { return (c * 2654435761U) >> 24U; }

/// The slot of `palette` (null: today's) that paints a fill of `paint` by day or at `night` as the frame draws it: a
/// theme colour's as the theme carries it (mapview's PaletteTheme: the bare ground the paper's by day, the lawns' with
/// `grass` on, the night ground's at night; a road without a mapped surface the street's; the flat water the water's,
/// the night water's at night), and a colour of `style` (null: none) by its day colour, as ground_palette moves it: of
/// the slots it goes with (geometry::ground_slots, in their order) the first the palette changes, else the first; 0
/// where it goes with none.
[[nodiscard]] std::size_t ground_slot_of(const geometry::Paint& paint, const tiles::Style* style,
                                         const style::PaletteBlock* palette, bool night, bool grass);

class Team;

class Ground final : public frame::Pass {
public:
    Ground();
    ~Ground() override;
    Ground(const Ground&) = delete;
    Ground& operator=(const Ground&) = delete;
    Ground(Ground&&) = delete;
    Ground& operator=(Ground&&) = delete;

    [[nodiscard]] std::string_view name() const noexcept override { return "ground"; }
    [[nodiscard]] std::span<const frame::Phase> phases() const noexcept override { return phase_list; }
    [[nodiscard]] gpu::Result<void> prepare(const frame::PassContext& context) override;
    void release() noexcept override;
    /// Its targets: the soft shadows' mask, grid and blur's buffers, the ripple's layer and buffers, the lit streets'
    /// layers and buffers (each of the view's size), their framebuffers and the sets' writes to them; and the results
    /// the frames keep in them (the last mask, ripple and glow), which the next frames make again.
    void release_targets() noexcept override;
    /// Made again for the new output, and the soft shadows', ripple's or glow's that a refusal set aside (set_aside)
    /// with them; where the device refuses one of the three, it is set aside, and the frame draws without it until the
    /// next prepare_targets (a resize, a window given again) makes it: once each, no more.
    [[nodiscard]] gpu::Result<void> prepare_targets(const frame::PassContext& context) override;
    void select(const frame::FrameState& state, frame::Selectors& selectors) override;
    [[nodiscard]] std::uint32_t ground_slots(const frame::FrameState& state) const override;
    [[nodiscard]] std::uint32_t ground_tail_slots(const frame::FrameState& state) const override;
    void update(const frame::FrameState& state) override;
    void record(const frame::Recording& recording, std::uint32_t phase) override;
    [[nodiscard]] gpu::Result<void> build(scene::TileBuild& build) const override;
    void emit(const frame::FrameState& state, twin::Stream& out, std::uint32_t phase) const override;

    /// The last frame's decisions (tests, and the twin).
    [[nodiscard]] const GroundFrame& decided() const noexcept { return frame_; }
#if defined(ATLAS_TESTS)
    /// The tests' look at the lines: the runs the last frame's words hold (at most 2^18, a segment's instance word's
    /// bits of its run), 0 before the first frame.
    [[nodiscard]] std::uint32_t line_runs() const noexcept;
    /// The pair polylines (a sett road's courses) the last frame's lines left out, of more lines than a run holds:
    /// they are never cut into pieces (passes/Lines.cpp's write_lines), as the other polylines are.
    [[nodiscard]] std::uint32_t lines_left_out() const noexcept;
#endif
    /// Whether this frame draws the canopy through its filter (canopy_fs): it is drawn, and the fields are bound in
    /// full mode; else its union is black at .55, as a frame without filters draws it.
    [[nodiscard]] bool canopy_filtered(const frame::FrameState& state) const noexcept;
    /// What the last select cost, milliseconds of CPU time: the render thread's and the team's helpers' over the
    /// tiles they took (what it costs on one core).
    [[nodiscard]] double select_ms() const noexcept { return select_ms_; }
#if defined(ATLAS_TESTS)
    /// The last frame's words for the GPU and its ripple's layer, hashed (FNV-1a), the tiles' heap offsets left out
    /// (they lie where each build's tiles landed): the pinch audit's ATLAS_PINCH_HASH holds two builds' frames to the
    /// same words by it. 0 before a frame's words.
    [[nodiscard]] std::uint64_t words_hash() const noexcept;
#endif
    /// The absolute painter slot of a group's element this frame (from update on).
    [[nodiscard]] std::uint32_t slot(std::uint16_t group, std::uint32_t order, std::uint32_t sub) const noexcept;
    /// The order a drawn tile's fill `i` (stroke `i`) takes in its group this frame: its scene's, or where the frame
    /// draws tiles of more than one scene, its rank across them (GroundFrame::mixed).
    [[nodiscard]] std::uint32_t fill_order(const DrawnTile& t, std::uint32_t i) const noexcept;
    [[nodiscard]] std::uint32_t stroke_order(const DrawnTile& t, std::uint32_t i) const noexcept;

    /// What a tap at the view's device point (`x`, `y`, device px) meets on the ground as the last frame drew it, from
    /// that frame's decisions (passes/GroundPick.cpp), along the ray from the eye (scene::ray_of): a quay's face it
    /// meets, drawn after the rest, else what the frame drew last (the painter's slot) of the plate, the water and the
    /// drawn fills (the canopy's among them) whose rings hold the ray's point at their heights, each tile's in its own
    /// frame; the app's map's streets as wide as their ways, off the water but on a bridge. The lines, the shadows and
    /// the night's light are not met: each lies on a fill. The water with weather is named by its gradient's end nearer
    /// the tap's row (Water, sky above its middle, Water, deep below), whose colours its surface is drawn in, the
    /// water's own only its tint. None where the ray does not fall to the ground or meets nothing drawn. `state` is
    /// that frame's.
    [[nodiscard]] std::optional<scene::PickedGround> pick(const frame::FrameState& state, double x, double y) const;

#if defined(ATLAS_TESTS)
    /// The tests' look at the soft shadows: from the next prepare on, their grid and blurred mask lie in memory the
    /// CPU reads, and each frame copies the resolved mask there too (SoftShadows::mask_copy).
    void keep_soft_shadows(bool keep) noexcept { keep_soft_ = keep; }
    /// The tests' switch: while on, the soft shadows', ripple's and glow's targets are refused as a device out of
    /// memory refuses them (each part set aside, set_aside, until a prepare_targets with the switch off makes them).
    void refuse_part_targets(bool refuse) noexcept { refuse_targets_ = refuse; }
#endif
    /// The soft shadows' objects (null where prepare made none, or while they are set aside: set_aside).
    [[nodiscard]] const SoftShadows* soft_shadows() const noexcept;
    /// Whether the last frame drew its shadows soft (the moment blurs them).
    [[nodiscard]] bool drew_soft() const noexcept { return drew_soft_; }
#if defined(ATLAS_TESTS)
    /// The tests' switch: the soft shadows' mask made again every frame, its last result never standing (as before its
    /// key took what it reads alone: the base its kept results are held to, tests/ground/shadows_vk_test.cpp).
    void make_mask_always(bool always) noexcept { mask_always_ = always; }
    /// The tests' look at the soft shadows' kept result: how many results the mask has made (its box, grid, union and
    /// blur run) since the pass was made; a frame whose mask is the last one's makes none, and dispatches nothing.
    [[nodiscard]] std::uint64_t mask_makes() const noexcept { return mask_made_; }
    /// The tests' switch: from the next frame on, the lines (but a pair polyline) drawn in runs of at most `most`
    /// segments (2 to run_segments_most, passes/LinePieces.hpp), as a polyline longer than an instance word's segments
    /// is cut, so a test holds a line in pieces to the line whole.
    void cut_lines_at(std::uint32_t most) noexcept { lines_most_ = most; }
    /// The tests' look at a sett road's courses: from the next frame on, the pass draws them alone over the frame's
    /// clear colour (no sky, plate, fills, other lines, water or shadows), each road's lines one layer.
    void draw_only_setts(bool only) noexcept { only_setts_ = only; }
    /// The tests' look without the fills of some kinds (bit k: geometry::FillKind k): from the next frame on their
    /// fills are not drawn, every other decision as it was (a kind's share of a picture,
    /// tests/frame/pinch_audit_vk_test.cpp's ATLAS_PINCH_FILLS_OFF).
    void leave_out_fills(std::uint32_t kinds) noexcept { left_out_fills_ = kinds; }
    /// The tests' look at the shadows: from the next frame on, no quay walls (their light changes with the sun's, as
    /// the shadows do).
    void draw_quays(bool draw) noexcept { no_quays_ = !draw; }
    /// The tests' look at the quay walls: from the next frame on, no courses (coursing's paths at eye level).
    void draw_courses(bool draw) noexcept { no_courses_ = !draw; }
    /// The tests' look at the water: from the next frame on, no reflections (or their light, which changes with the
    /// sun's).
    void draw_reflections(bool draw) noexcept { no_reflections_ = !draw; }
    /// The tests' look at the sun's glitter and the drizzle's rings: from the next frame on, none.
    void draw_glitter(bool draw) noexcept { no_glitter_ = !draw; }
    void draw_rings(bool draw) noexcept { no_rings_ = !draw; }
    void draw_pools(bool draw) noexcept { no_pools_ = !draw; }
    /// The tests' look at the lit streets: from the next frame on, neither their glow nor their wet cores.
    void draw_lit(bool draw) noexcept { no_lit_ = !draw; }
    /// The tests' look at the night's light by the maps: from the next frame on, none drawn (the lamps' ellipses as
    /// without the camera's flag).
    void draw_light(bool draw) noexcept { no_light_ = !draw; }
    /// What the maps took (LightStats), and a wait until every bake asked for is done (a test's: the next frame takes
    /// them).
    [[nodiscard]] LightStats light_stats() const;
    void wait_for_light() const;
#endif
    /// A bake of the night's light is under way: frames are due until its map is drawn.
    [[nodiscard]] bool fading() const noexcept override;
#if defined(ATLAS_TESTS)
    /// Whether the reflected trees take their leaf filter (where the ripple draws their layer).
    void draw_leaves(bool draw) noexcept { no_leaves_ = !draw; }
    /// The tests' look at the reflections' ripple: from the next frame on, the reflections drawn without it (as where
    /// the fields are not bound).
    void draw_ripple(bool draw) noexcept { no_ripple_ = !draw; }
    /// The tests' look at the water: from the next frame on, no glints (K17's rect after the tint).
    void draw_wind_glints(bool draw) noexcept { no_wind_glints_ = !draw; }
    /// The tests' look at the sky: from the next frame on, no clouds (the sky layer's two filtered rects).
    void draw_clouds(bool draw) noexcept { no_clouds_ = !draw; }
    /// The tests' look at the team: from the next frame on, the tiles and their mirrors decided on `helpers` threads
    /// beside the caller's (0: the caller's alone), so that a test holds the team's decisions to one thread's; the
    /// platform is told of the new team's threads at its first use, as of the first team's.
    void decide_on(unsigned helpers);
    /// The tests' look at the ripple: from the next prepare on, its buffers lie in memory the CPU reads, and each
    /// frame copies its resolved layer there too (RippleLayer::layer_copy).
    void keep_ripple(bool keep) noexcept { keep_ripple_ = keep; }
    /// The tests' switch: the ripple's stages apart, even where the fused stages could take them (on by default).
    void fuse_ripple(bool fuse) noexcept { fuse_ripple_ = fuse; }
    /// The tests' switch: the ripple made again every frame, its last result never standing (as before its key took
    /// what it reads alone: the base a measure holds the kept results to, tests/frame/pinch_audit_vk_test.cpp's
    /// ATLAS_PINCH_RIPPLE).
    void make_ripple_always(bool always) noexcept { ripple_always_ = always; }
    /// The tests' switch: the app's map's streets and big roads narrower on the screen than 8 device px drawn with
    /// their edges by their coverage (ground.slang's soft_point), else as they lie (on by default; the far flicker's
    /// measure, tests/frame/pinch_audit_vk_test.cpp's ATLAS_PINCH_LEAST). A tile fading in keeps the least width
    /// on the samples for its fade (least_point: a street under least_width_px's drawn that wide at its share).
    void draw_least_width(bool draw) noexcept { least_width_ = draw; }
    /// The tests' and the measure's: the least width a street or a big road is drawn at, device px (2 by default).
    void least_width_px(float px) noexcept { least_px_ = px; }
    /// The tests' switch: every tile drawn as one fading in at `fade` (0 to 1), over what lies under it, whatever the
    /// cover says (which fades a tile in only over one the frame before drew: Cover::lay_upright); with `over_itself`,
    /// over its own copy kept under it, settled, as a level's tile fades in over the tile of the level before that
    /// holds the same streets.
    void fade_every(std::optional<float> fade, bool over_itself = false) noexcept {
        fade_every_ = fade;
        fade_over_itself_ = over_itself;
    }
    /// The tests' switch beside fade_every's `over_itself`: the kinds of fill (bit k: geometry::FillKind k) the copy
    /// kept under leaves out, and those the copy fading in over it leaves out, so that a street lies in one of them
    /// alone (beside leave_out_fills', which every tile leaves out).
    void leave_out_of_copies(std::uint32_t under, std::uint32_t fading) noexcept {
        left_out_under_ = under;
        left_out_fading_ = fading;
    }
    /// The tests' and the measure's switch: in a frame where a tile fades in, the settled tiles' streets, bridges and
    /// big roads mark the pixels they ink in the stencil, and the fading tiles' fills keep off them (on by default;
    /// off: the fading tiles drawn over them whole, as before 13 November: the stacking's base,
    /// tests/frame/pinch_audit_vk_test.cpp's ATLAS_PINCH_MARKS).
    void draw_marks(bool draw) noexcept { marks_ = draw; }
    /// The tests' switch: the app's map's water narrower on the screen than 1.5 device px drawn as a band 1.5 px wide
    /// along its middle at its share of them (passes/Water.cpp's thin water), else as it lies (on by default; the far
    /// flicker's measure, tests/frame/pinch_audit_vk_test.cpp's ATLAS_PINCH_THIN).
    void draw_thin_water(bool draw) noexcept { thin_water_ = draw; }
#endif
    /// The ripple's objects (null where prepare made none, or while it is set aside: set_aside).
    [[nodiscard]] const RippleLayer* ripple_layer() const noexcept;
    /// Whether the last frame drew its reflections rippled.
    [[nodiscard]] bool drew_ripple() const noexcept { return drew_ripple_; }
#if defined(ATLAS_TESTS)
    /// The tests' look at the ripple's kept result: how many results it has made (its layer drawn and its stages run)
    /// since the pass was made; a frame whose ripple is the last one's makes none.
    [[nodiscard]] std::uint64_t ripple_makes() const noexcept { return ripple_made_; }
    /// The tests' look at the ripple's plan this frame: its regions, and its tiles reached of all.
    [[nodiscard]] const RipplePlan& ripple_plan() const noexcept { return ripple_plan_; }
    /// And how many frames' keys took the reflections' records (the camera held still or at rest; a moving frame's key
    /// is its view's alone).
    [[nodiscard]] std::uint64_t ripple_keyed() const noexcept { return ripple_keyed_; }
    /// The tests' look at the lit streets' glow: from the next prepare on, its buffers lie in memory the CPU reads, and
    /// each frame copies its layers there too (GlowLayer::glow_copy, core_copy).
    void keep_glow(bool keep) noexcept { keep_glow_ = keep; }
#endif
    /// The glow's objects (null where prepare made none, or while it is set aside: set_aside), and whether the last
    /// frame drew its layers.
    [[nodiscard]] const GlowLayer* glow_layer() const noexcept;
    [[nodiscard]] bool drew_glow() const noexcept { return drew_glow_; }

    /// The phases' ids.
    enum PhaseId : std::uint8_t {
        phase_opaque = 0,
        phase_canopy = 1,
        phase_water_tint = 2,
        phase_water_end = 3,
        phase_over = 4,
        phase_marks = 5,
        phase_shadows = 6,
        phase_shadow_mask = 7,
        phase_water_reflections = 8,
        phase_water_glitter = 9,
        phase_water_rings = 10,
        phase_ripple = 11,
        phase_water_glints = 12,
        phase_pools = 13,
        phase_lit = 14,
    };

    /// The pipelines, their layout and the pass's descriptor sets (Ground.cpp).
    struct Pipelines;
    /// The frame's words and the buffers they go to (Ground.cpp).
    struct Words;

private:
    /// The shadows' mask, the ripple's layer and the lit streets' layers go after every pass's decide phase (order 0):
    /// each hands a render pass's colour to compute stages, and that barrier holds every later compute stage until all
    /// earlier colour output is done, the last frame's main pass among it. A decide phase after them would carry that
    /// wait into the main pass's vertex stage (its records' barrier), so the frame's binning would wait for the last
    /// frame's shading.
    static constexpr std::array<frame::Phase, 15> phase_list{{
        {.slot = frame::Slot::offscreen, .order = 1, .id = phase_shadow_mask},
        {.slot = frame::Slot::offscreen, .order = 2, .id = phase_ripple},
        {.slot = frame::Slot::offscreen, .order = 3, .id = phase_lit},
        {.slot = frame::Slot::ground, .order = 0, .id = phase_opaque},
        {.slot = frame::Slot::translucent, .order = ground_order::canopy, .id = phase_canopy},
        {.slot = frame::Slot::translucent, .order = ground_order::water_reflections, .id = phase_water_reflections},
        {.slot = frame::Slot::translucent, .order = ground_order::water_tint, .id = phase_water_tint},
        {.slot = frame::Slot::translucent, .order = ground_order::water_glints, .id = phase_water_glints},
        {.slot = frame::Slot::translucent, .order = ground_order::water_glitter, .id = phase_water_glitter},
        {.slot = frame::Slot::translucent, .order = ground_order::water_rings, .id = phase_water_rings},
        {.slot = frame::Slot::translucent, .order = ground_order::water_end, .id = phase_water_end},
        {.slot = frame::Slot::translucent, .order = ground_order::over, .id = phase_over},
        {.slot = frame::Slot::translucent, .order = ground_order::marks_road, .id = phase_marks},
        {.slot = frame::Slot::translucent, .order = ground_order::shadows, .id = phase_shadows},
        {.slot = frame::Slot::translucent, .order = ground_order::pools, .id = phase_pools},
    }};

    // Ground.cpp
    /// draw_over's runway_ends' designations at the drawn runways' ends, laid on the ground for the ground's text pass
    /// (FrameState::ground_runs) at their slots.
    void lay_designators(const frame::FrameState& state) const;
    /// The frame's decisions; false when they are the last frame's (kept at rest) and the quays' faces as many, so the
    /// slots stay as laid out.
    [[nodiscard]] bool decide(const frame::FrameState& state);
    /// Tile `t`'s decisions at its camera into `d`, with taker `s`'s scratch: each tile's its own, so the tiles of a
    /// frame are decided on the team's threads at once (decide_tiles).
    void decide_tile(const view::Camera& cam, const DrawnTile& t, TileDecisions& d, PolyScratch& s) const;
    /// The tiles of `tiles` decided on the team's threads and the caller's, the largest first, each into its own
    /// decisions (the second of its pair).
    void decide_tiles(std::span<const std::pair<const DrawnTile*, TileDecisions*>> tiles);
    /// The threads the tiles' work is shared with (team_), made as the render thread first needs them; the platform
    /// told of them at their first use (FrameState::render_threads), once a team.
    [[nodiscard]] Team& team();
    void lay_out();
    /// Where the drawn tiles come from more than one scene, a window among them (GroundFrame::mixed), every fill and
    /// stroke of them ranked in its group by its element across them (geometry::OrderKey, then its pack, then its
    /// scene's order), kept while the same tiles are drawn; each pack's ordinal among the drawn ones
    /// (`pack_ordinals_`). Each tile's elements are put in their order once (TileRanks::places), and the drawn tiles'
    /// orders merged whenever the tiles drawn change.
    void rank_across_scenes();
    [[nodiscard]] gpu::Result<void> make_pipelines(const frame::PassContext& context);
    [[nodiscard]] gpu::Result<void> make_fill_pipelines(const frame::PassContext& context, Pipelines& p) const;
    [[nodiscard]] gpu::Result<void> make_water_pipelines(const frame::PassContext& context, Pipelines& p) const;
    [[nodiscard]] gpu::Result<void> make_sky_pipelines(const frame::PassContext& context, Pipelines& p) const;
    [[nodiscard]] gpu::Result<void> make_line_pipelines(const frame::PassContext& context, Pipelines& p) const;
    [[nodiscard]] gpu::Result<void> make_shadow_pipelines(const frame::PassContext& context, Pipelines& p) const;
    void write_words(const frame::FrameState& state);
    void push(const frame::Recording& r, std::uint32_t flags, std::uint32_t slot) const;
    /// push's for a draw that names its run of a tile's fills to the vertex stage (street_vs): its first word, as the
    /// draw's firstVertex counts them, and how many.
    void push_run(const frame::Recording& r, std::uint32_t flags, std::uint32_t first, std::uint32_t count) const;
    /// The fills above the water (`above`: in the app's map but its streets) or the land, top first at their painter
    /// depth, of the tiles not fading in.
    void record_fills(const frame::Recording& r, bool above);
    /// The app's map's streets, after the land and the water: each over what lies under it at its coverage
    /// (ground.slang's colour_over_fs, 1 but where the least width draws a street narrower than 1.5 device px), so
    /// first those off a bridge where the stencil holds no water at the street, then those on a bridge over the water.
    void record_streets(const frame::Recording& r);
    /// The fills of the tiles fading in (ENGINE.md's fades), coarse to fine, after the opaque phase's: each sample
    /// takes its tile's topmost fill alone at the tile's fade over what lies under it, written at that fill's depth.
    void record_fading_fills(const frame::Recording& r);
    void record_plate(const frame::Recording& r);
    /// The filter's 256 results (fx::canopy_table, in the user's woods where the palette changes them) into the
    /// frame's words, then in the app's map (FrameState::grounded) the ground's map its field is read by.
    void write_canopy(std::vector<std::uint32_t>& words, const frame::FrameState& state);
    /// The user's palette's table for the fills (ground_palette, kept while the palette, the style and the night
    /// stay) into the frame's words, its first word the theme colours' fourth (0: none).
    void write_palette(std::vector<std::uint32_t>& words, const frame::FrameState& state);
    void record_canopy(const frame::Recording& r);
    // Roads.cpp: the fills' and the plate's twin
    void emit_fills(const frame::FrameState& state, twin::Stream& out, std::int32_t mat, std::int32_t above) const;
    // Water.cpp
    [[nodiscard]] WaterPiece view_water(const view::Camera& cam, const geometry::GroundTile& g, std::uint32_t i,
                                        PolyScratch& s) const;
    void decide_water(const view::Camera& cam);
    /// The drawn water pieces' fans at the water's slot with `flags`, counted by the bound pipeline.
    void water_fans(const frame::Recording& r, std::uint32_t flags) const;
    /// One triangle over the frame at the water's slot with `pipeline`, its rows and colours.
    void water_screen(const frame::Recording& r, const vk::raii::Pipeline& pipeline, std::array<float, 4> rows,
                      std::array<std::uint32_t, 4> colour) const;
    /// The water's rings at the street counted in the stencil (with weather, w0's bit set where the count is not zero),
    /// before the fills above the water, so that the app's map's streets keep off it (record_streets).
    void record_water_count(const frame::Recording& r);
    /// The water's surface: with weather wgrad where its rings at their level count, without th['water'] where the
    /// count is not zero, the count kept for the app's map's streets (record_streets); in the app's map, where its thin
    /// edges lie narrower than 1.5 px, the count left to their band first (record_water_thin).
    void record_water_opaque(const frame::Recording& r);
    /// The app's map's thin edges (under its switch, draw_thin_water) that the vertex stage may draw this frame
    /// (GroundFrame::thin_runs), by thin_chunk: a chunk left out where thin_of surely folds every edge of it, wider
    /// than 1.5 px at both ends, off the screen with its bands, before the near plane, or on pieces the frame does not
    /// draw; runs of the rest, two runs fewer than 128 edges apart joined and at most 4 a tile (the nearest joined).
    void cull_thin(const frame::FrameState& state);
    /// Whether the frame draws any of the water's thin edges (cull_thin's runs).
    [[nodiscard]] bool thin_water() const noexcept;
    /// The drawn tiles' thin edges by the bound pipeline (thin_vs, thin_band_vs), a draw a run of a tile's
    /// (cull_thin), with the draw's flags, rows and colours (each tile's first record's word in mode's third).
    void thin_draws(const frame::Recording& r, std::uint32_t flags, std::array<float, 4> rows,
                    std::array<std::uint32_t, 4> colour) const;
    /// Where the water's thin edges lie narrower than 1.5 px, on water counted once: the thin bit set and the count
    /// cleared, so the surface leaves it to their band (record_water_band); `flags` the count's (its level's or the
    /// street's).
    void record_water_thin(const frame::Recording& r, std::uint32_t flags);
    /// The water's thin edges' band, after the land and the plate, before the app's map's streets: along the water's
    /// middle at least 1.5 px wide at the share of them it covers, in the surface's colour with its tint, at the
    /// water's depth, each sample once by its stencil bit, which record_water_end clears with the clip.
    void record_water_band(const frame::Recording& r);
    void record_water_tint(const frame::Recording& r);
    /// The water's clip cleared from the stencil: with weather (`weather`) after the water's elements, without after
    /// the app's map's streets, for which the water's plain draw keeps its count.
    void record_water_end(const frame::Recording& r, bool weather);
    void emit_water(const frame::FrameState& state, twin::Stream& out) const;
    // Sky.cpp
    void decide_sky(const view::Camera& cam, const frame::FrameState& state);
    void record_sky(const frame::Recording& r);
    void record_sky_layer(const frame::Recording& r);
    void emit_sky(const frame::FrameState& state, twin::Stream& out) const;
    /// Whether this frame draws the clouds through their filters: the frame decided them (frame_.clouds, in full
    /// mode) and the fields are bound, the sky's among them (FRAME_FIELDS, FRAME_SKY_FIELD).
    [[nodiscard]] bool clouds_filtered(const frame::FrameState& state) const noexcept;
    /// The clouds' two tables into the frame's words (Words::clouds): cloudsh2's 256 results, then cloudf's.
    void write_clouds(std::vector<std::uint32_t>& words, const frame::FrameState& state);
    // Lines.cpp
    void decide_strokes(const view::Camera& cam, const DrawnTile& t, TileDecisions& d) const;
    void write_lines(const frame::FrameState& state, std::vector<std::uint32_t>& words, std::uint32_t& runs,
                     std::array<std::uint32_t, 2>& instances);
    void record_lines(const frame::Recording& r, std::uint32_t phase);
    void emit_lines(const frame::FrameState& state, twin::Stream& out, std::int32_t above) const;
    // Shadows.cpp
    void decide_shadows(const DrawnTile& t, TileDecisions& d) const;
    /// woods.draw's trees whose shadows are drawn: by the radius cut, from 4 m, their crowns' centres within 30 px of
    /// the picture (their bits after the casters').
    void decide_woods(const view::Camera& cam, const DrawnTile& t, TileDecisions& d) const;
    /// coasters.draw's shadows: each track's walk (passes/CoasterWalk.hpp) for its posts', and its points' shadows by
    /// runs, in S['coasters']'s order (frame_.track_shadows).
    void decide_tracks();
    /// The woods' shadows' union at their slot, composited at shadow_op, within the over lines' draw.
    void record_woods(const frame::Recording& r);
    void emit_park_shadows(const frame::FrameState& state, twin::Stream& out, std::int32_t above) const;
    // Quays.cpp
    /// water_layer's quay walls at the frame: each piece facing the camera within the radius cut, its wall lit by its
    /// sample, its bands, its waterline and its coping, as face() keeps them (frame_.quays).
    void decide_quays(const frame::FrameState& state);
    /// What the quays' faces' colours are made of at the frame: the moment's light (its theme block and the sun's
    /// direction) and the palette's quay walls.
    using QuaysMoment = std::array<std::uint8_t, sizeof(shaders::Theme) + (3 * sizeof(double)) + sizeof(std::uint32_t)>;
    [[nodiscard]] QuaysMoment quays_moment(const frame::FrameState& state) const;
    void emit_quays(const frame::FrameState& state, twin::Stream& out) const;
    /// The quay walls' faces' records into the frame's words (each band of a bands' path its own), their colours lit
    /// and unlit mixed by their samples' bits and the tiles' fades.
    void write_quays(std::vector<std::uint32_t>& words);
    void record_quays(const frame::Recording& r);
    /// The quay walls' courses (QuayFace::Kind::courses): their lines' ends into the words (three f32 a point, before
    /// the lines' runs); `paths` gets each drawn path's face, its points' first word and its lines.
    struct CoursePath {
        std::uint32_t face = 0;
        std::uint32_t first = 0;
        std::uint32_t lines = 0;
    };
    void write_course_points(std::vector<std::uint32_t>& words, std::vector<CoursePath>& paths) const;
    /// Their draw, after the walls' faces: the line stage's, each line at its path's slot, width and opacity.
    void record_courses(const frame::Recording& r);
    // Reflections.cpp
    /// Amsterdam.reflections at the frame: each mirrored building's walls facing the camera, their gables and window
    /// rows, and the trees beside the water, as face() keeps them, far to near; then at night the streaks of the street
    /// lamps and the lit roads (frame_.reflections).
    void decide_reflections(const frame::FrameState& state);
    /// The reflections' lists for the drawn tiles (reflections_kept_), laid again where the tiles are not those they
    /// were laid for; each tile's own kept while it is drawn.
    void lay_reflections();
    /// The reflections' night streaks, after the sorted elements: the street lamps' and the lit roads' points within
    /// 12 m of a quay edge, where the eye sees their reflection through the water and on the picture.
    void decide_streaks();
    /// The reflections' records into the frame's words (each face its own, a tree's circles each), their colours lit
    /// and unlit mixed by their samples' bits and the tiles' fades.
    void write_reflections(std::vector<std::uint32_t>& words);
    void record_reflections(const frame::Recording& r);
    /// The reflections' group (`<g filter="url(#ripple)" opacity=".92">`) in the water's clip group `water`.
    void emit_reflections(const frame::FrameState& state, twin::Stream& out, std::int32_t water) const;
    // Ripple.cpp
    /// The ripple's objects (p.ripple), then its targets (make_ripple_targets: the layer, the buffers, the sets'
    /// writes).
    [[nodiscard]] gpu::Result<void> make_ripple(const frame::PassContext& context, Pipelines& p) const;
    [[nodiscard]] gpu::Result<void> make_ripple_targets(const frame::PassContext& context, Pipelines& p) const;
    /// Whether this frame draws the reflections rippled: some are drawn, the fields are bound in full mode
    /// (FRAME_FIELDS), the ripple is wanted, and prepare made its objects.
    [[nodiscard]] bool rippled(const frame::FrameState& state) const noexcept;
    /// The displacement's 256 offsets at the frame (fx::ripple_displacement through an exact fma) into its words, and
    /// the leaf filter's, the water's map and the stages' plan; then whether the last result stands (key_ripple).
    void write_ripple(std::vector<std::uint32_t>& words, const frame::FrameState& state);
    /// What the stages cover (ripple_plan_), the result's region spread by `moved` (the displacement's reach), into
    /// the words: the plan, their last, with the fused stages' tiles that an element of the layer reaches (a reflected
    /// tree's circles through its leaf filter's reach, `leaf`).
    void plan_ripple(std::vector<std::uint32_t>& words, const frame::FrameState& state, std::int32_t moved,
                     std::int32_t leaf);
    /// Whether this frame's ripple is made again (ripple_stale_): what the result is made of, in the words written,
    /// against the last frame's (ripple_key_).
    void key_ripple(const std::vector<std::uint32_t>& words, const frame::FrameState& state);
    /// Before the main pass: the reflections into the layer, then the filter's stages over it.
    void record_ripple_layer(const frame::Recording& r);
    /// Whether this frame's soft shadows' mask is the last one's (mask_kept_): what the mask is made of, in the words
    /// written, against the last result's (mask_key_); the entry the frame's mask lies in (mask_entry_), which its
    /// frame slot's set 3 is made to name.
    void key_shadow_mask(const std::vector<std::uint32_t>& words, const frame::FrameState& state);
    /// The rippled reflections composited inside the water's clip at the group's opacity.
    void record_ripple(const frame::Recording& r);
    // Glints.cpp
    /// water_layer's wind glints at the frame: with weather where the water is drawn, at a map pitch, in full mode,
    /// one rect over the frame at the wind's opacity (frame_.wind_glints).
    void decide_wind_glints(const view::Camera& cam, const frame::FrameState& state);
    /// Whether this frame draws the glints' filter: they are drawn, and the fields are bound in full mode.
    [[nodiscard]] bool glints_filtered(const frame::FrameState& state) const noexcept;
    /// The filter's 256 results at the moment (fx::glint_table) into the frame's words.
    void write_wind_glints(std::vector<std::uint32_t>& words, const frame::FrameState& state);
    void record_wind_glints(const frame::Recording& r);
    /// The glints' rect (`<rect filter="url(#glint0)" opacity=rip/>`) in the water's clip group `water`.
    void emit_wind_glints(const frame::FrameState& state, twin::Stream& out, std::int32_t water) const;
    // Glitter.cpp
    /// water_layer's sun glitter at the frame: by day under a clear sky, 260 glints about the point of the water that
    /// mirrors the sun to the eye, where it projects within reach of the picture (frame_.glints).
    void decide_glitter(const view::Camera& cam, const frame::FrameState& state);
    /// The glints' records into the frame's words, and each one's list of the glints whose boxes meet its.
    void write_glitter(std::vector<std::uint32_t>& words);
    void record_glitter(const frame::Recording& r);
    /// The glitter's group (`<g fill="#FFF7E2" style="mix-blend-mode:screen">`) in the water's clip group `water`.
    void emit_glitter(const frame::FrameState& state, twin::Stream& out, std::int32_t water) const;
    // Rings.cpp
    /// water_layer's drizzle on the canals at the frame: with th['wet'], the rings' pattern over the frame, or at eye
    /// level a band of it per glint band, scaled by the band's distance (frame_.ring_bands).
    void decide_rings(const view::Camera& cam, const frame::FrameState& state);
    /// The rings' tile (its rings and their grid) and the bands into the frame's words.
    void write_rings(std::vector<std::uint32_t>& words);
    // LitGlow.cpp
    /// render's lit streets at night (not at eye level): each lit road's runs of points ahead of the near plane within
    /// the radius cut, their widths from the road's own at the runs' mean depth (frame_.lit_runs).
    void decide_lit(const view::Camera& cam);
    /// The lit streets' objects (p.glow), then their targets (make_glow_targets: the layers, the buffers, the sets'
    /// writes).
    [[nodiscard]] gpu::Result<void> make_glow(const frame::PassContext& context, Pipelines& p) const;
    [[nodiscard]] gpu::Result<void> make_glow_targets(const frame::PassContext& context, Pipelines& p) const;
    /// Whether this frame blurs the glow: the frame is in full mode with the byte tables bound (FRAME_FIELDS), and
    /// prepare made the glow's objects.
    [[nodiscard]] bool glow_filtered(const frame::FrameState& state) const noexcept;
    /// The runs' points, records and segments into the frame's words, and what the layers and the filter cover.
    void write_lit(std::vector<std::uint32_t>& words, const frame::FrameState& state);
    /// Before the main pass: the runs into the glow's layer, the filter's passes over it, the cores into theirs.
    void record_lit_layer(const frame::Recording& r);
    /// The glow and the cores screened over the ground at their slots.
    void record_lit(const frame::Recording& r);
    void emit_lit(twin::Stream& out) const;
    // Pools.cpp
    void decide_pools();
    void write_pools(std::vector<std::uint32_t>& words);
    void record_pools(const frame::Recording& r);
    void emit_pools(twin::Stream& out) const;
    [[nodiscard]] gpu::Result<void> make_pool_pipelines(const frame::PassContext& context, Pipelines& p) const;
    /// The night's light by the maps (LightMap.cpp): which tiles' maps the frame draws, asking the baker for those it
    /// lacks; their words (each map's grid in camera coordinates, a word a lit block) with their blocks into the
    /// buffer; their draw at the lamps' pools' slot, a quad a lit block.
    void decide_light(const frame::FrameState& state);
    /// Whether the frame asks for the maps (the camera's flag at night, a kind of light drawn), and whether a frame
    /// that would keep the last one's decisions must decide the light again: the answer changed, a bake is done, a map
    /// waits for room, or the moment the open places' hours were read at has passed.
    [[nodiscard]] bool light_asked(const frame::FrameState& state) const noexcept;
    [[nodiscard]] bool light_due(const frame::FrameState& state) const;
    void write_light(std::vector<std::uint32_t>& words, const frame::FrameState& state);
    void record_light(const frame::Recording& r);
    [[nodiscard]] gpu::Result<void> make_light_pipelines(const frame::PassContext& context, Pipelines& p) const;
    void record_rings(const frame::Recording& r);
    /// The rings' rects (`<rect fill="url(#rings)" opacity=".55">`) in the water's clip group `water`.
    void emit_rings(const frame::FrameState& state, twin::Stream& out, std::int32_t water) const;
    /// The soft shadows' objects (p.soft), then their targets (make_soft_targets: the samples, each entry's mask,
    /// grid and blur's buffers, the sets' writes).
    [[nodiscard]] gpu::Result<void> make_soft_shadows(const frame::PassContext& context, Pipelines& p) const;
    [[nodiscard]] gpu::Result<void> make_soft_targets(const frame::PassContext& context, Pipelines& p) const;
    /// Whether this frame draws its shadows soft: some are drawn, the frame is in full mode, the moment blurs them,
    /// and prepare made the soft shadows' objects.
    [[nodiscard]] bool soft(const frame::FrameState& state) const noexcept;
    void record_shadow_mask(const frame::Recording& r);
    void record_shadows(const frame::Recording& r);
    void emit_shadows(const frame::FrameState& state, twin::Stream& out) const;

    GroundFrame frame_;
    /// One element's place among the drawn tiles' (rank_across_scenes), its tile's pack aside: its group, its
    /// element's order key and its scene's order, and which of its tile's fills or strokes it is.
    struct RankPlace {
        geometry::OrderKey key;
        std::uint32_t order = 0;
        std::uint16_t group = 0;
        bool stroke = false;
        std::uint32_t index = 0;
    };
    /// The ranks across scenes of a drawn tile's fills and strokes, by its handle (rank_across_scenes), and its
    /// elements' places in their order (by group, then key, then order), made once while its ground lives; its pack's
    /// ordinal in the last ranking, and whether its elements lie in `rank_order_`.
    struct TileRanks {
        std::uint32_t handle = 0;
        const geometry::GroundTile* ground = nullptr;
        std::weak_ptr<const void> held; ///< its ground, so that `ground` names that build while it lives
        std::vector<RankPlace> places;
        std::vector<std::uint32_t> fills;
        std::vector<std::uint32_t> strokes;
        std::uint64_t ranked = 0; ///< the last ranking it took part in (`rankings_`)
        std::uint32_t pack = 0;
        bool ordered = false;
    };
    /// An element in the last ranking's order: its tile's ranks, and its place among their places.
    struct RankAt {
        TileRanks* ranks = nullptr;
        std::uint32_t at = 0;
    };
    std::vector<std::unique_ptr<TileRanks>> ranks_;
    /// The drawn tiles' fills and strokes as the frame's loops read them, each made as its tile lands and kept a few
    /// frames after it was last drawn (a pinch draws a tile again within a few), and the frames decided.
    std::vector<std::unique_ptr<TileHot>> hots_;
    std::uint64_t hot_frames_ = 0;
    /// The last ranking's elements in their order across the drawn tiles (by group, key, pack and order), each tile's
    /// once: a ranking keeps it for the tiles still drawn and merges the new ones' into it, and its ranks follow from
    /// it, whatever the order among elements that compare alike (they take one rank).
    std::vector<RankAt> rank_order_;
    std::uint64_t rankings_ = 0;
    std::vector<std::uint32_t> ranked_handles_; ///< the drawn tiles ranks_ was made for, sorted
    std::vector<std::uint32_t> pack_ordinals_;  ///< per drawn tile: its pack's place among the drawn ones' ids, sorted
    bool drew_soft_ = false;
#if defined(ATLAS_TESTS)
    bool keep_soft_ = false;      // keep_soft_shadows
    bool refuse_targets_ = false; // refuse_part_targets
    bool mask_always_ = false;    // make_mask_always
    std::uint64_t mask_made_ = 0; // mask_makes
    /// cut_lines_at's
    std::uint32_t lines_most_ = run_segments_most;
#endif
    /// What the soft shadows' last result was made of (key_shadow_mask), whether this frame's is that one, and the
    /// entry this frame's lies in (SoftShadows::slots).
    std::vector<std::uint32_t> mask_key_;
    bool mask_kept_ = false;
    std::uint32_t mask_entry_ = 0;
    /// The least width a street or a big road is drawn at, device px (the tests' least_width_px changes it).
    static constexpr float least_px = 2.0F;
#if defined(ATLAS_TESTS)
    // the tests' looks and switches (their setters')
    bool only_setts_ = false;
    std::uint32_t left_out_fills_ = 0;
    bool least_width_ = true;
    float least_px_ = least_px;
    std::optional<float> fade_every_;
    bool fade_over_itself_ = false;
    std::uint32_t left_out_under_ = 0;
    std::uint32_t left_out_fading_ = 0;
    bool marks_ = true;
    bool thin_water_ = true;
    bool no_quays_ = false;
    bool no_courses_ = false;
    bool no_reflections_ = false;
    bool no_glitter_ = false;
    bool no_rings_ = false;
    bool no_pools_ = false;
    bool no_lit_ = false;
    bool no_leaves_ = false;
    bool no_ripple_ = false;
    bool no_wind_glints_ = false;
    bool no_clouds_ = false;
    bool no_light_ = false;
    bool keep_ripple_ = false;
    bool fuse_ripple_ = true;
    bool ripple_always_ = false;
    bool keep_glow_ = false;
#endif
    bool light_was_asked_ = false;     ///< the last decision's light_asked
    std::unique_ptr<LightMaps> light_; ///< the night's light's maps, from the first frame that asks for them
    bool drew_ripple_ = false;
    bool drew_glow_ = false;
    /// What the last glow's layers and filter were made of (write_lit), and whether this frame's differ; what they
    /// cover this frame. A frame's key counts once its layers recorded (record_lit_layer takes glow_next_), not when it
    /// was decided: a frame that decides and does not record (its descriptors did not begin: the clear alone) leaves
    /// the last recorded key, so the next frame makes the layers again where they would have changed.
    std::vector<std::uint32_t> glow_key_;
    std::optional<std::vector<std::uint32_t>> glow_next_; ///< none where no frame decided since the last record
    bool glow_stale_ = true;
    GlowPlan glow_plan_;
    /// What the last ripple's result was made of (key_ripple: the view's alone while the camera moves), and whether
    /// this frame's differs; what its stages cover this frame; the results made, and the keys that took the records.
    /// As the glow's: a frame's key counts once its layer recorded (record_ripple_layer takes ripple_next_).
    std::vector<std::uint32_t> ripple_key_;
    std::optional<std::vector<std::uint32_t>> ripple_next_;
    bool ripple_stale_ = true;
    RipplePlan ripple_plan_;
    std::vector<PixelBox> ripple_boxes_; ///< each element's box in the layer this frame (plan_ripple's scratch)
#if defined(ATLAS_TESTS)
    std::uint64_t ripple_made_ = 0;  // ripple_makes
    std::uint64_t ripple_keyed_ = 0; // ripple_keyed
#endif
    double select_ms_ = 0;
    double helped_ms_ = 0; ///< the team's helpers' CPU time over the select under way
    /// The tiles' decisions, kept while the camera rests (their grounds held), reused as scratch while it moves.
    std::vector<std::unique_ptr<TileDecisions>> decisions_;
    DecisionKey key_;
    bool keep_ = false; ///< decisions_ hold the decisions at rest for key_
    /// The last frame's tiles, in order: their grounds and cells, and their sun bits (the quay walls' pieces and light
    /// come with them).
    std::vector<std::pair<const void*, std::uint64_t>> last_tiles_;
    std::vector<const void*> last_suns_;
    /// The moment the quays' faces were decided in (decide_quays): a frame at rest decides them again where it moved,
    /// so that the user's quay walls, or the moment's next step, show without the camera moving.
    QuaysMoment quays_made_{};
    /// The reflections' work that does not move with the camera (Reflections.cpp).
    ReflectionsKept reflections_kept_;
    std::unique_ptr<Pipelines> pipelines_;
    std::unique_ptr<Words> words_;
    /// The last palette table (write_palette) and what it was made of.
    std::vector<std::uint32_t> palette_table_;
    style::PaletteBlock palette_of_{};
    std::vector<const tiles::Style*> palette_styles_;
    bool palette_night_ = false;
    // scratch, reused frame to frame
    std::vector<view::Vec3> cam_;
    std::vector<view::Vec2> sp_;
    /// The threads the tiles are decided on beside the render thread, made from it as it first decides, and each
    /// taker's scratch.
    std::unique_ptr<Team> team_;
    std::vector<PolyScratch> poly_;
    frame::RenderThreads* render_threads_ = nullptr; ///< the frame's (FrameState::render_threads), as it selects
    bool told_ = false;                              ///< the platform was told of team_'s threads
};

/// The ground's GPU objects: its module, its pipeline layout (the frame's sets, then its own), its descriptor sets and
/// the frame slots' buffers of words, and every pipeline its parts draw with.
struct Ground::Pipelines {
    const gpu::Device* device = nullptr;
    vk::raii::ShaderModule module{nullptr};
    vk::raii::DescriptorSetLayout set_layout{nullptr};
    vk::raii::DescriptorPool pool{nullptr};
    std::array<vk::raii::DescriptorSet, 2> sets{vk::raii::DescriptorSet{nullptr}, vk::raii::DescriptorSet{nullptr}};
    std::array<gpu::Buffer, 2> buffers;
    /// Set 3, the soft shadows' (Shadows.cpp): the grid, the blurred mask, and the grid as words for the compute
    /// stages, a set a frame slot (each naming the entry its frame's mask lies in: SoftShadows::bound); the ripple's
    /// buffers, the same in both. Before the layouts made with it, so that it goes after them.
    vk::raii::DescriptorSetLayout soft_set_layout{nullptr};
    vk::raii::DescriptorPool soft_pool{nullptr};
    std::array<vk::raii::DescriptorSet, 2> soft_sets{vk::raii::DescriptorSet{nullptr},
                                                     vk::raii::DescriptorSet{nullptr}};
    vk::raii::PipelineLayout layout{nullptr};
    // Ground.cpp
    vk::raii::Pipeline fill{nullptr};
    /// The app's map's streets over what lies under them (record_streets): off a bridge where the stencil holds no
    /// water, and on a bridge over it (the big roads with these); and their depth after them, each alike.
    vk::raii::Pipeline fill_streets{nullptr};
    vk::raii::Pipeline fill_bridges{nullptr};
    vk::raii::Pipeline fill_streets_depth{nullptr};
    vk::raii::Pipeline fill_bridges_depth{nullptr};
    /// The colour draws of the two above, each also marking the pixels it inks (ground_stencil::marks), in a frame
    /// where a tile fades in; and the marks cleared over the frame after the fading tiles' fills.
    vk::raii::Pipeline fill_streets_marking{nullptr};
    vk::raii::Pipeline fill_bridges_marking{nullptr};
    vk::raii::Pipeline marks_end{nullptr};
    /// A tile's fills while it fades in, and its streets off a bridge, kept off the settled streets' marks.
    vk::raii::Pipeline fill_fading{nullptr};
    vk::raii::Pipeline fill_fading_streets{nullptr};
    vk::raii::Pipeline plate{nullptr};
    vk::raii::Pipeline tile_plate{nullptr};
    vk::raii::Pipeline canopy_union{nullptr};
    vk::raii::Pipeline canopy_composite{nullptr};
    vk::raii::Pipeline canopy_filtered{nullptr};
    // Water.cpp
    vk::raii::Pipeline water_count{nullptr};
    vk::raii::Pipeline water_convert{nullptr};
    vk::raii::Pipeline water_count_level{nullptr};
    vk::raii::Pipeline water_surface{nullptr};
    vk::raii::Pipeline water_flat{nullptr};
    vk::raii::Pipeline water_tint{nullptr};
    vk::raii::Pipeline water_end{nullptr};
    /// The app's map's thin water (record_water_thin, record_water_band).
    vk::raii::Pipeline water_thin{nullptr};
    vk::raii::Pipeline water_band{nullptr};
    // Sky.cpp
    vk::raii::Pipeline sky{nullptr};
    vk::raii::Pipeline sun_glow{nullptr};
    vk::raii::Pipeline sun_disc{nullptr};
    vk::raii::Pipeline city_glow{nullptr};
    vk::raii::Pipeline clouds{nullptr};
    // Lines.cpp
    vk::raii::Pipeline line{nullptr};
    // Quays.cpp
    vk::raii::Pipeline quay{nullptr};
    // Reflections.cpp
    vk::raii::Pipeline reflection{nullptr};
    // Glitter.cpp: per sample where the device can (sample_shading)
    vk::raii::Pipeline glitter{nullptr};
    bool glitter_per_sample = false;
    // Rings.cpp
    vk::raii::Pipeline rings{nullptr};
    // Pools.cpp
    vk::raii::Pipeline lamp_pool{nullptr};
    // Ripple.cpp: the composite of the rippled reflections; the layer, its buffers and stages (null where the pass
    // draws none: the owner mode, or where the device could not make them)
    vk::raii::Pipeline ripple_composite{nullptr};
    std::unique_ptr<RippleLayer> ripple;
    /// A part whose targets the device refused, set aside whole with its objects until the next prepare_targets makes
    /// them (set_aside); null otherwise. Likewise the glow's and the soft shadows' below.
    std::unique_ptr<RippleLayer> ripple_aside;
    // LitGlow.cpp: the lit streets' layers, the glow's buffers and filter, their composite (null where the pass draws
    // none: the owner mode, or where the device could not make them)
    std::unique_ptr<GlowLayer> glow;
    std::unique_ptr<GlowLayer> glow_aside;
    // Glints.cpp
    vk::raii::Pipeline wind_glints{nullptr};
    // LightMap.cpp: the maps' draw, the buffer of their blocks' slots (made the first time a frame draws a map) and
    // whether each frame slot's set 3 holds it
    vk::raii::Pipeline light{nullptr};
    gpu::Buffer light_blocks;
    std::array<bool, 2> light_bound{};
    // Shadows.cpp
    vk::raii::Pipeline shadow_union{nullptr};
    vk::raii::Pipeline shadow_composite{nullptr};
    /// The soft shadows: the compute stages' layout; the measuring, the grid, the mask and the composite; the images,
    /// buffers and blur (null where the pass draws none: the owner mode).
    vk::raii::PipelineLayout compute_layout{nullptr};
    vk::raii::Pipeline shadow_box{nullptr};
    vk::raii::Pipeline shadow_grid{nullptr};
    vk::raii::Pipeline shadow_mask{nullptr};
    vk::raii::Pipeline shadow_soft{nullptr};
    std::unique_ptr<SoftShadows> soft;
    std::unique_ptr<SoftShadows> soft_aside;
};

/// One of the soft shadows' two entries (ENGINE.md's gain 17): what a frame's mask, grid and blur write and the main
/// passes that draw that result read. A new result goes to the entry the last frame did not read (a kept one stands in
/// its entry, read by each frame after it), and only frames that have finished read that one (gpu::Frames::begin: two
/// frames in flight). So the frame's barriers order its own work alone: its box, grid and binning need not wait for the
/// last frame's shading.
struct SoftShadowSlot {
    gpu::Image mask; ///< the union's resolve (R8), the blur's first source
    vk::raii::ImageView mask_view{nullptr};
    vk::raii::Framebuffer framebuffer{nullptr}; ///< the samples, resolved into this mask
    gpu::Buffer grid;                           ///< one ShadowGrid (shared/shadow_grid.slang)
    std::array<gpu::Buffer, 2> blurred;         ///< the blur's passes, back and forth; the last writes the first
#if defined(ATLAS_TESTS)
    gpu::Buffer mask_copy; ///< the kept mask, a row of extent.width bytes after another
#endif
    /// The blur's passes' sets (from SoftShadows::blur_pool): the grid, the mask, a pass's two buffers.
    std::array<vk::raii::DescriptorSet, 3> blur_sets{vk::raii::DescriptorSet{nullptr}, vk::raii::DescriptorSet{nullptr},
                                                     vk::raii::DescriptorSet{nullptr}};
};

/// The soft shadows' images and buffers, made for an output, and their blur (Shadows.cpp; shaders/ground/
/// shadow_blur.slang). The mask's texels are filter px from the grid's input corner: as many as the view's device px
/// and a reach around them, the most the grid's input can cover.
struct SoftShadows {
    vk::Extent2D extent{};    ///< the mask's texels
    std::uint32_t stride = 0; ///< the blurred mask's words a row (four texels a word)
#if defined(ATLAS_TESTS)
    bool kept = false; ///< the tests' look: the grid and the blurred mask readable, the mask copied each frame
#endif
    /// The union's 4x samples (R8, transient), one for both slots: the mask's pass clears them and leaves them
    /// undefined, and its colour output waits for all earlier colour output anyway (its dependency on what came before
    /// it), so a copy a slot would let nothing start sooner.
    gpu::Image samples;
    vk::raii::ImageView samples_view{nullptr};
    vk::raii::RenderPass pass{nullptr};
    vk::raii::DescriptorSetLayout blur_set_layout{nullptr};
    vk::raii::DescriptorPool blur_pool{nullptr};
    std::array<SoftShadowSlot, 2> slots; ///< the two entries (not the frame slots': a kept result stands in its own)
    /// The entry whose result the last frame that drew them soft read: made then, or kept from a frame before it
    /// (the tests' look); and whether it holds one (none before the first is made).
    std::uint32_t last = 0;
    bool result = false;
    /// The entry each frame slot's set 3 names (its bindings 0 to 2: the grid, the blurred mask, the grid as words).
    std::array<std::uint32_t, 2> bound{0U, 1U};
    vk::raii::PipelineLayout blur_layout{nullptr};
    vk::raii::ShaderModule blur_module{nullptr};
    vk::raii::Pipeline blur{nullptr};
};

/// The ripple's images, buffers and stages, made for an output (Ripple.cpp; shaders/ground/ripple.slang): the
/// reflections drawn into 4x samples (their slots' depths beside them), resolved into the layer, the view's upright
/// device px; the filter's two buffers, a word a pixel, which its stages write back and forth.
struct RippleLayer {
    vk::Extent2D extent{}; ///< the view's upright device px
#if defined(ATLAS_TESTS)
    bool kept = false; ///< the tests' look: the buffers readable, the layer copied each frame
#endif
    gpu::Image samples; ///< the reflections' 4x samples (RGBA8, transient)
    gpu::Image depth;   ///< their slots' depths (the main pass's depth format, transient)
    gpu::Image layer;   ///< their resolve (RGBA8): the group's layer, premultiplied sRGB
    vk::raii::ImageView samples_view{nullptr};
    vk::raii::ImageView depth_view{nullptr};
    vk::raii::ImageView layer_view{nullptr};
    vk::raii::RenderPass pass{nullptr};
    vk::raii::Framebuffer framebuffer{nullptr};
    std::array<gpu::Buffer, 2> buffers; ///< a and b: premultiplied linear RGB, a r g b
#if defined(ATLAS_TESTS)
    gpu::Buffer layer_copy; ///< the kept layer, a row of extent.width texels after another (RGBA8)
#endif
    vk::raii::DescriptorSetLayout set_layout{nullptr};
    vk::raii::DescriptorPool pool{nullptr};
    /// [0] reads a and writes b, [1] reads b and writes a (both read the layer)
    std::array<vk::raii::DescriptorSet, 2> sets{vk::raii::DescriptorSet{nullptr}, vk::raii::DescriptorSet{nullptr}};
    vk::raii::PipelineLayout compute_layout{nullptr};
    vk::raii::ShaderModule module{nullptr};
    vk::raii::Pipeline displace{nullptr};
    vk::raii::Pipeline square{nullptr};
    vk::raii::Pipeline line{nullptr};
    vk::raii::Pipeline fused{nullptr}; ///< the displacement and the boxes in one dispatch (ripple_fused_cs)
    /// The module on the water (ripple_water.slang: the app's map, FrameState::grounded), its displacement apart and
    /// fused; the boxes are the exact module's.
    vk::raii::ShaderModule water_module{nullptr};
    vk::raii::Pipeline water_displace{nullptr};
    vk::raii::Pipeline water_fused{nullptr};
    vk::raii::Pipeline draw{nullptr}; ///< the reflections into the samples
    std::uint32_t result = 0;         ///< the buffer the last frame's blur left its result in (0 a, 1 b)
    bool ran_fused = false;           ///< the last frame's stages ran fused (ripple_fused_cs)
    PixelBox out;                     ///< and the result's region (the buffers hold nothing of the frame beyond it)
    PixelBox drawn;                   ///< and the layer's (its render area: the layer holds nothing beyond it)
};

/// The lit streets' images, buffers and stages, made for an output (LitGlow.cpp; shaders/ground/litglow.slang): the
/// runs drawn into 4x samples, resolved into the glow's layer and, on a wet night, the cores' (the view's upright
/// device px and `margin` about them); the glow's filter's two buffers, a word a texel, which its passes write back
/// and forth (the third leaves its result in the first); the composite that screens them over the ground.
struct GlowLayer {
    vk::Extent2D view{};     ///< the view's upright device px
    vk::Extent2D extent{};   ///< the layers': the view and the margin either side
    std::int32_t margin = 0; ///< device px
#if defined(ATLAS_TESTS)
    bool kept = false; ///< the tests' look: the buffers readable, the layers copied each frame
#endif
    gpu::Image samples; ///< the runs' 4x samples (RGBA8, transient)
    gpu::Image glow;    ///< the glow's layer (RGBA8): premultiplied sRGB
    gpu::Image cores;   ///< the cores' layer
    vk::raii::ImageView samples_view{nullptr};
    vk::raii::ImageView glow_view{nullptr};
    vk::raii::ImageView cores_view{nullptr};
    vk::raii::RenderPass pass{nullptr};
    vk::raii::Framebuffer glow_framebuffer{nullptr};
    vk::raii::Framebuffer cores_framebuffer{nullptr};
    std::array<gpu::Buffer, 2> buffers; ///< a and b: premultiplied linear RGB, a r g b
#if defined(ATLAS_TESTS)
    gpu::Buffer glow_copy; ///< the kept layers, a row of extent.width texels after another (RGBA8)
    gpu::Buffer core_copy;
#endif
    vk::raii::DescriptorSetLayout set_layout{nullptr};
    vk::raii::DescriptorPool pool{nullptr};
    /// [0] reads a and writes b, [1] reads b and writes a (both read the glow's layer)
    std::array<vk::raii::DescriptorSet, 2> sets{vk::raii::DescriptorSet{nullptr}, vk::raii::DescriptorSet{nullptr}};
    vk::raii::PipelineLayout compute_layout{nullptr};
    vk::raii::ShaderModule module{nullptr};
    vk::raii::Pipeline box{nullptr};       ///< one square box (glow_box_cs)
    vk::raii::Pipeline draw{nullptr};      ///< the runs into the samples
    vk::raii::Pipeline composite{nullptr}; ///< the groups screened over the ground (lit_composite_fs)
    GlowPlan drew;                         ///< what the last frame's layers and passes covered
    /// Each layer (the glow's, the cores') laid out to be read since it was made: the composite names both (its
    /// descriptors), drawn or not.
    std::array<bool, 2> laid_out{};
};

/// A pipeline of the ground's module named `name`, with its entry points, opaque on the scene's colour (Ground.cpp).
[[nodiscard]] gpu::GraphicsDesc ground_desc(const frame::PassContext& context, const Ground::Pipelines& p,
                                            std::string_view name, const char* vertex, const char* fragment);
/// No colour written (a stencil-only pipeline).
void colour_off(gpu::GraphicsDesc& d);
/// Source over, depth tested, not written: a translucent element at its painter depth.
void translucent(gpu::GraphicsDesc& d);
/// Depth tested and written: an opaque element at its painter depth.
void opaque_depth(gpu::GraphicsDesc& d);

/// The frame's words (shaders/ground/ground.slang's `words`) and where their tables lie.
struct Ground::Words {
    std::vector<std::uint32_t> w;
    std::uint32_t tiles = 0;                  ///< the tile table's first word (20 words a tile, the plate's place last)
    std::uint32_t plate_tile = 0;             ///< the plate's entry in it
    std::uint32_t tile_plates = 0;            ///< the tile plates' first word (5 words each: TilePlate)
    std::uint32_t slots = 0;                  ///< the slot table's
    std::uint32_t theme = 0;                  ///< the theme colours'
    std::uint32_t runs = 0;                   ///< the lines' runs'
    std::uint32_t run_count = 0;              ///< and how many (at most 2^18: write_lines)
    std::uint32_t lines_left_out = 0;         ///< the pair polylines of more lines than a run holds, left out
    std::array<std::uint32_t, 2> instances{}; ///< the over and marks phases' segments: first word and count, packed
    std::array<std::uint32_t, 2> instance_count{};
    std::uint32_t woods_split = 0;      ///< the over phase's segments before the woods' shadows' slot
    std::uint32_t course_instances = 0; ///< the quay walls' courses' lines (their runs among the lines'), and how many
    std::uint32_t course_count = 0;
    std::uint32_t quays = 0; ///< the quay walls' faces' records (QUAY_WORDS each), and how many
    std::uint32_t quay_count = 0;
    std::uint32_t reflections = 0; ///< the reflections' records (QUAY_WORDS each), and how many
    std::uint32_t reflection_count = 0;
    std::uint32_t glints = 0; ///< the glints' records (GLINT_WORDS each), how many, and their lists of neighbours
    std::uint32_t glint_count = 0;
    std::uint32_t glint_lists = 0;
    std::uint32_t lamp_pools = 0; ///< the lamps' pools' ellipses (four floats each), and how many
    std::uint32_t lamp_pool_count = 0;
    std::uint32_t light = 0; ///< the light maps' words (ground.slang's LIGHT_ layout), and how many lit blocks
    std::uint32_t light_count = 0;
    std::uint32_t lit_runs = 0;     ///< the lit streets' runs' records (ground.slang's LIT_RUN_WORDS each)
    std::uint32_t lit_segments = 0; ///< their segments' instance words (run << 14 | segment), and how many
    std::uint32_t lit_segment_count = 0;
    std::uint32_t rings = 0; ///< the drizzle's tile and bands (ground.slang's RINGS_ layout), and how many bands
    std::uint32_t ring_bands = 0;
    std::uint32_t ripple_offsets = 0; ///< the ripple's 256 displacement offsets (ripple.slang)
    std::uint32_t leaf_offsets = 0; ///< the leaf filter's 256 offsets, then its reach (reflection_fs), with the ripple
    std::uint32_t ripple_plan = 0;  ///< the ripple's plan as ripple_fused_cs reads it (Ripple.cpp's write_ripple)
    std::uint32_t ripple_map = 0;   ///< the water's map the ripple reads its field by (the app's map), 0: the screen's
    std::uint32_t wind_glints = 0;  ///< the glints' filter's 256 results, the water's map and its octaves (glints_fs)
    std::uint32_t clouds = 0;       ///< the clouds' filters' 256 results each: cloudsh2's, then cloudf's (clouds_fs)
    std::uint32_t canopy = 0;       ///< the canopy's filter's 256 results, then the ground's map (canopy_fs)
    std::uint32_t slot = 0;         ///< the frame slot whose buffer holds them
    bool ready = false;
};

} // namespace atlas::passes
