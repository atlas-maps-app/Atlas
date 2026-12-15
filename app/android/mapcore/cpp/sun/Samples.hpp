// The sun's sample points (plan-vector D8, K8): exactly the points at which the port's renderer asks Shadows.lit for
// sun or shade (render/amsterdam.py's draw_building, gable roofs, mansards, houseboats, reflections, quay walls and
// tree crowns), one answer per drawn face, from a render tile's records at one level of the ladder.
//
// The renders decide per camera which of these they draw (a wall's cells by its distance, windows within win_d, a
// face toward the camera, a flat top when the eye is above it, houseboats and quays only with weather); the samples
// here are every one any camera can draw, both cell variants among them, so a frame only picks. A sample is tested
// only where its face turns to the sun (the port's `vdot(n, L) > 0`, decided per bucket): a face turned away is unlit
// by definition and needs no march. Each point is computed with the port's operations in its order (pymath for sqrt,
// hypot, dist and Python's sum), so the point, and with it the answer, is the port's bit for bit.
//
// A tile's samples, in order: for each building, then each part, of the tile (records in the tile's order) its
// walls (per ring edge of 0.3 m or more: the one cell, the ncol × nrow cells when they are not one, the triangle up
// to a skillion slope, a kit's band), its roof (by shape), a houseboat's hull and cabin walls, its reflection's walls;
// then every tree's crown; then every quay wall's pieces. Windows come after all of those, in the same order of records
// and edges, as their own group: a bucket tests them only for tiles near the camera (within win_d · 1.35).
//
// A tradition's kit (drawn with weather) adds a wall's stucco ground floor's band after its cells (trad_wall's, where
// the building stands on the street), and its roof's gables' and slopes' samples (trad_roof's) after the plain roof's,
// which the same building draws without weather; its corner boards are lit as they face the sun, with no sample. Not
// covered yet: a kit's chimneys, the eye-level wall profile (shadow_height, drawn only below 10° of pitch and within
// 110 m), and terrain towns' own ground (`_gy`), which no render tile carries.
#pragma once

#include "sun/BitTiles.hpp"
#include "sun/Grid.hpp"
#include "sun/Shadows.hpp"
#include "tiles/Checksums.hpp"
#include "tiles/Container.hpp"
#include "tiles/Payload.hpp"
#include "tiles/Sections.hpp"
#include "tiles/Style.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace atlas::sun {

/// The region's values the samples read: the port's module state after the region's load (the pack's style: its
/// `state` and `scene` tables).
struct Region {
    double water_y = -1.5;           ///< WATER_Y: the water's level below the street, metres
    bool paris = false;              ///< WIN_STYLE == "paris": tall French windows in stone fronts
    bool tone = false;               ///< TONE: tall quay walls in sun are drawn in pieces
    bool no_shadows = false;         ///< S['no_shadows']: no ground shadows
    std::optional<double> kit_eaves; ///< the tradition's eaves, where the pack has a kit (its style's `tradition`)
    std::optional<double> kit_band;  ///< its stucco ground floor's height, where its kit has one
};

/// The region's values of a pack's style.
[[nodiscard]] Region region_of(const tiles::Style& style) noexcept;

/// What a sample is: one kind of answer the renderer asks for.
enum class Kind : std::uint8_t {
    wall = 0,          ///< a wall drawn as one cell (460 m away and beyond): its centre, 0.15 m out
    cell = 1,          ///< a cell of a wall drawn as ncol × nrow cells (nearer than 460 m)
    skillion_wall = 2, ///< the triangle of wall up to a skillion roof's slope
    window = 3,        ///< a window (drawn within win_d), its centre 0.2 m out
    pyramid = 4,       ///< a pyramidal roof's face, at its centroid
    hip = 5,           ///< a hipped roof's end triangle, at its centroid
    gable = 6,         ///< a gable's wall triangle, its centroid 0.2 m out
    slope = 7,         ///< a gabled or hipped roof's slope, at its centroid
    skillion = 8,      ///< a skillion roof, its centre 0.1 m above the slope's middle
    top = 9,           ///< a flat top seen from above (or a roof the renders draw flat), 0.05 m above it
    mansard = 10,      ///< a mansard's steep face, its centroid 0.25 m out
    dormer = 11,       ///< the dormer fronts on a mansard face
    mansard_top = 12,  ///< a mansard's top seen from above
    hull = 13,         ///< a houseboat's hull wall (drawn when the moment has weather)
    cabin = 14,        ///< a houseboat's cabin wall
    reflection = 15,   ///< a wall mirrored in the water: the real wall's middle, 0.2 m out
    quay = 16,         ///< a quay wall's piece, at half the water's depth, 0.3 m out
    quay_band = 17,    ///< a piece of a tall quay wall in sun (TONE, water deeper than 2 m)
    crown = 18,        ///< a tree's crown: 3/4 up the tree, moved toward the sun by the crown's radius
    band = 19,         ///< a kit's stucco ground floor on a wall: its middle, 0.2 m out, half its height up
    plain_top = 20,    ///< the plain box's flat top in a guessed roof's place, seen from above, 0.05 m above it
};

/// The kinds' names, for logs and tests.
[[nodiscard]] const char* name_of(Kind kind) noexcept;

/// The number of kinds.
inline constexpr std::size_t kinds = 21;

/// No face: a sample tested whatever the sun (flat tops, crowns).
inline constexpr std::uint32_t no_face = 0xFFFF'FFFFU;

/// No solid left out of a march, as a sample's skip.
inline constexpr std::uint32_t no_solid = 0xFFFF'FFFFU;

/// A sample whose record the scene takes from another tile (make_tile's `live`), as its skip: lit as its face turns to
/// the sun, with no march (its own solid is not in the grid, and another tile's of the same building may be).
inline constexpr std::uint32_t no_march = 0xFFFF'FFFEU;

/// Every cell of a tile, as make_tile's `live`.
inline constexpr std::uint64_t all_cells = ~std::uint64_t{0};

/// Which list a record of a tile is in.
enum class Source : std::uint8_t { building = 0, part = 1, tree = 2, quay = 3 };

/// A tile's sample points at one level, as structures of arrays (sample i at index i of each).
struct TileSamples {
    std::vector<double> x;           ///< the point (a crown: the trunk's x)
    std::vector<double> y;           ///< (a crown: 0.75 of the tree's height)
    std::vector<double> z;           ///< (a crown: the trunk's z)
    std::vector<std::uint32_t> face; ///< the face it is on (its normal in nx, ny, nz), or no_face
    std::vector<std::uint32_t> skip; ///< the solid its march leaves out, by its place in the tile's solids, or no_solid
    std::vector<Kind> kind;
    std::vector<Source> source;       ///< the list its record is in
    std::vector<std::uint32_t> owner; ///< its record's place in its layer of the tile (a tree's, a quay edge's)
    std::vector<std::uint16_t> edge;  ///< the record's ring edge (or face) it is on
    std::vector<std::uint16_t> part;  ///< its place on that edge: a cell's r · ncol + c, a window's, a piece's

    std::vector<double> nx; ///< per face: the face's unit normal, as the port computes it
    std::vector<double> ny;
    std::vector<double> nz;

    std::vector<double> crown_r; ///< per crown (samples crowns_first to crowns_end): the crown's radius

    std::uint32_t crowns_first = 0; ///< the crowns: samples [crowns_first, crowns_end)
    std::uint32_t crowns_end = 0;
    std::uint32_t windows_first = 0; ///< the window group: samples [windows_first, size())

    [[nodiscard]] std::uint32_t size() const noexcept { return static_cast<std::uint32_t>(x.size()); }

    /// Adds a face and returns its index.
    std::uint32_t add_face(double fx, double fy, double fz);
    /// Adds a sample.
    void add(Kind k, Source src, std::uint32_t own, std::uint32_t e, std::uint32_t p, double px, double py, double pz,
             std::uint32_t f, std::uint32_t s);
};

/// A tile's solids: the prisms it adds to the grid (buildings not hidden with a height, parts with a height, in the
/// tile's order), and which record each is.
struct TileSolids {
    std::vector<double> x; ///< every footprint's x, solid after solid
    std::vector<double> z;
    std::vector<std::uint32_t> first{0}; ///< where each solid's footprint begins (one more than solids)
    std::vector<double> h;
    std::vector<double> min;           ///< its walls' base (for the ground shadows)
    std::vector<Source> source;        ///< building or part
    std::vector<std::uint32_t> record; ///< its place in its layer of the tile

    [[nodiscard]] std::uint32_t size() const noexcept { return static_cast<std::uint32_t>(h.size()); }
    [[nodiscard]] std::span<const double> xs(std::uint32_t s) const noexcept {
        return std::span<const double>(x).subspan(first[s], first[s + 1] - first[s]);
    }
    [[nodiscard]] std::span<const double> zs(std::uint32_t s) const noexcept {
        return std::span<const double>(z).subspan(first[s], first[s + 1] - first[s]);
    }
};

/// A tile's trees: where each stands, its height and crown (for the crowns' samples and the ground's tree discs).
struct TileTrees {
    std::vector<double> x;
    std::vector<double> z;
    std::vector<double> h;
    std::vector<double> crown;    ///< the crown's diameter
    std::vector<double> gy;       ///< the ground under it (terrain towns; 0 elsewhere)
    std::vector<std::int64_t> id; ///< its OSM node id (its reflection's random.Random seed)
};

/// A building or part the water mirrors (Amsterdam.reflections: within 16 m of a quay edge, not hidden, with a
/// height), as the reflections read it at the level: its solid (whose footprint it mirrors), its values, its roof's
/// height where the reflections draw its roof's shape (else 0), and its footprint's longest edge (Python's max over
/// (length, k): the last of the longest).
struct Mirror {
    std::uint32_t solid = 0;
    Source source = Source::building;
    std::uint32_t record = 0;
    double h = 0.0;
    double min = 0.0;
    double rh = 0.0;
    std::int64_t levels = 0;
    std::uint32_t wall = 0;      ///< surface_colour(b, None), 0xRRGGBB
    std::uint16_t wall_slot = 0; ///< its walls' slot in the user's palette, with its bits (the tiles' wall_slot)
    std::uint32_t longest = 0;
    bool gabled = false; ///< roof == 'gabled'
    bool across = false; ///< orient == 'across'
    bool boat = false;   ///< building == 'houseboat'
    bool part = false;   ///< 'building:part' in its tags
    /// The loader guessed its roof's shape: while the user's palette has Atlas's guesses off, the plain box mirrors in
    /// its place (walls up to h, no gable).
    bool shape_guessed = false;
};

/// A bridge's deck over the water (waterLayer's decks): a bridge road (its centreline, half width plus 0.8 m) or a
/// bridge area (its ring), with its box widened as the port widens it.
struct Deck {
    std::vector<double> x;
    std::vector<double> z;
    double hw = 0.0;                ///< a road's reach from its centreline; an area has none
    bool road = false;              ///< a road (else an area)
    std::array<double, 4> box = {}; ///< min x, max x, min z, max z, widened
};

/// The decks of a tile's records at a level: its bridge roads and bridge areas, in its pack's frame (`head`'s), or in
/// `frame`'s metres (a tile of another pack drawn beside it: a point of the grid is a place in every frame).
void collect_decks(const tiles::Tile& tile, const tiles::RenderHead& head, std::uint8_t level, std::vector<Deck>& out);
void collect_decks(const tiles::Tile& tile, const tiles::Frame& frame, std::uint8_t level, std::vector<Deck>& out);

/// A tile's solids and trees at one level of the ladder: what the sun's grid holds and what casts the ground's shadows
/// (Hulls.hpp).
struct TileCasters {
    TileSolids solids;
    TileTrees trees;
    std::vector<Mirror> mirrors;
};

/// The solids and trees of `tile` at ladder `level` (0 to 13): every building not hidden with a height and every part
/// with a height, in the tile's order (buildings, then parts), each from its variant at the level where the tile
/// carries one, its ring simplified at the level; then every tree. make_tile's own, without the samples: the ground's
/// shadows (K9) read the solids the sun's march reads, and the water's reflections (K16) the solids it mirrors, in the
/// order of their reflection samples (SunTile::reflections).
[[nodiscard]] TileCasters solids_of(const tiles::Tile& tile, const tiles::RenderHead& head, std::uint8_t level);
/// The same in `frame`'s metres (a tile of another pack drawn beside it, whose solids a scene holds: SunGlobals).
[[nodiscard]] TileCasters solids_of(const tiles::Tile& tile, const tiles::Frame& frame, std::uint8_t level);

/// A tile's part of the sun's scene at one level of the ladder.
/// The most samples a tile's quay walls take (Kind::quay and Kind::quay_band: each piece of an edge outside the
/// bridges' decks one, and a tall wall's bands three every 5 m of a piece where the region draws them), and the most
/// steps of 2 m its edges near a deck take finding those pieces (each a test against the decks). Only the tile's
/// coordinates bound an edge's length. An edge whose samples or steps would take the tile past either, and every quay
/// edge after it in the tile, is left out whole (SunTile::quays_cut; finish_tile warns): no samples, and no pieces,
/// so the frame draws no wall for it once the sun's bits have come (passes/Quays.cpp). Eight times the most a tile
/// takes in the eleven regions (their windows as the phone builds them, the L13 and L12 tiles the windows make, and
/// each region's own cut; 1 Dec 2026), rounded up to a power of two: 3,209 samples (grachten's window 14/8415/5384),
/// 11,541 steps (grachten's window 14/8414/5384).
inline constexpr std::uint32_t most_tile_quay_samples = 1U << 15U;
inline constexpr std::uint32_t most_tile_quay_steps = 1U << 17U;

struct SunTile {
    tiles::TileKey key;
    std::uint8_t level = 0;
    TileSolids solids;
    TileTrees trees;
    TileSamples samples;
    /// Its quay walls' pieces with their samples (null: none), which its published bits carry.
    std::shared_ptr<const std::vector<QuayPiece>> quays;
    /// Its quay edges left out past most_tile_quay_samples or most_tile_quay_steps (none in a tile the regions hold).
    std::uint32_t quays_cut = 0;
#if defined(ATLAS_TESTS)
    /// The tests' (only where the tests are built): the 2 m steps its quay edges near a deck took, each counted where
    /// it is taken (fuzz_stage_t holds them to most_tile_quay_steps).
    std::uint64_t quay_steps = 0;
#endif
    /// Each mirror's first reflection sample (TileCasters::mirrors' order; null: none), which its published bits carry.
    std::shared_ptr<const std::vector<std::uint32_t>> reflections;
    /// Made whole (make_tile), or its solids alone (solids_tile: a tile of a scene whose bits no one asks for).
    bool whole = true;
};

/// The sample points, solids and trees of `tile` at ladder `level` (0 to 13): the rings simplified at it, each
/// building's and part's attributes from its variant at it where the tile carries one. `decks` are the bridges near
/// the tile (its own and its halo's, collect_decks), for its quay walls.
///
/// A frame cell's level's tile (L13, L12: load/Levels.hpp) has the samples its lean walls read (geometry::Builder's
/// lean): each wall as its one cell, no kit's band, no windows. `live` are the cells (bit r · n + c for row r from the
/// north and column c of the tile's n × n, Cells.hpp's) whose records the scene takes from this tile: another tile
/// holds the others' places (a place drawn from a window, or from another level), so their records are no solids and
/// their samples are lit as their faces turn to the sun, with no march (no_march), as their trees' crowns are.
[[nodiscard]] SunTile make_tile(const tiles::Tile& tile, const tiles::RenderHead& head, const Region& region,
                                std::uint8_t level, std::span<const Deck> decks, std::uint64_t live = all_cells);

/// make_tile in two parts, so that a scene decodes each of its tiles once: its decks are known only once every tile is
/// read, and only its quay walls read them. start_tile makes the rest of a tile from its one decode (with
/// collect_decks), and finish_tile its quay walls once the scene's decks are all known; make_tile is the two in turn.
struct TileStart {
    /// Every solid, tree and sample but the quay walls' (the windows' come after those, below).
    SunTile tile;
    /// Its windows' samples, which follow the quay walls'.
    TileSamples windows;
    /// A quay wall's edge with a wall: its record, its ends and its normal toward the water, its water's level.
    struct Quay {
        std::uint32_t record = 0;
        double ax = 0.0;
        double az = 0.0;
        double bx = 0.0;
        double bz = 0.0;
        double nx = 0.0;
        double nz = 0.0;
        double wy = 0.0;
    };
    std::vector<Quay> quays;
    /// Its cells that the scene takes from it (make_tile's `live`), and per list (Source) whether each record lies in
    /// them (none where every cell is live).
    std::uint64_t live = all_cells;
    std::array<std::vector<std::uint8_t>, 4> kept;
};
[[nodiscard]] TileStart start_tile(const tiles::Tile& tile, const tiles::RenderHead& head, const Region& region,
                                   std::uint8_t level, std::uint64_t live = all_cells);
[[nodiscard]] SunTile finish_tile(TileStart start, const Region& region, std::span<const Deck> decks);

/// A quay edge as its pieces read the bridges' decks: its midpoint and its length. A deck is near it where the deck's
/// box widened by the length holds the midpoint (deck_near). Only a near deck can cut a piece out (a point of the edge
/// lies within half the length of the midpoint on each axis), and the pieces ask only whether any deck is near and
/// whether any holds a point, so a tile's quay walls are the same over every list of decks whose near ones are the
/// same, in any order (SunGlobals keeps a tile's part on that).
struct QuayMark {
    double mx = 0.0;
    double mz = 0.0;
    double el = 0.0;
};
[[nodiscard]] QuayMark quay_mark(double ax, double az, double bx, double bz) noexcept;
/// Whether `deck` is near the quay edge `q` (the test finish_tile's pieces make).
[[nodiscard]] bool deck_near(const QuayMark& q, const Deck& deck) noexcept;
/// Every quay edge's mark of a tile's start, in its order.
[[nodiscard]] std::vector<QuayMark> quay_marks(const TileStart& start);

/// A deck's digest: its points' counts and points, its reach, its kind and its box, every byte of each (two decks of
/// one digest are the same deck to a quay wall).
[[nodiscard]] tiles::Sha256Digest deck_digest(const Deck& deck);
/// What a whole tile's quay walls are made against: the set of `decks` near any of its quay edges `quays` (deck_near),
/// their digests (`digests`: deck_digest's of `decks`, in their order) sorted, made unique and hashed. A tile's quay
/// walls are the same over any list of decks with the same set, in any order and with any repeat (QuayMark): the sun's
/// scenes keep a whole tile's part while the set's digest stays (scene::SunGlobals). The decks are first kept to the
/// edges' box widened by their longest edge and a metre, which every near deck meets (the metre for the widening's
/// rounding); a NaN mark is near no deck, as in finish_tile.
[[nodiscard]] tiles::Sha256Digest near_digest(std::span<const QuayMark> quays, std::span<const Deck> decks,
                                              std::span<const tiles::Sha256Digest> digests);
/// Whether a tile's part made in `frame` with `region` is what a scene made in `f` with `r` would make of the same tile
/// (start_tile and solids_of read their pack's head for its frame alone; the region is the six values a part reads).
[[nodiscard]] bool same_ground(const tiles::Frame& frame, const Region& region, const tiles::Frame& f,
                               const Region& r) noexcept;

/// A tile's solids alone at ladder `level`, in `frame`'s metres, as make_tile makes them (those of records outside
/// `live` left out): a tile of a scene whose bits no one asks for (the halo's around the resident tiles, SunGlobals),
/// whose solids the grid holds and which needs no samples.
[[nodiscard]] SunTile solids_tile(const tiles::Tile& tile, const tiles::Frame& frame, std::uint8_t level,
                                  std::uint64_t live = all_cells);

/// A tile's part of scene_maxh at a ladder level: whether it has a building or part with a height, the first of those
/// heights (a NaN's bits kept), and the largest of them that are not NaN (`numbers`: there is one).
struct Tallest {
    bool any = false;
    double first = 0.0;
    bool numbers = false;
    double most = 0.0;
};
/// `tile`'s part of scene_maxh at ladder `level`.
[[nodiscard]] Tallest tile_tallest(const tiles::Tile& tile, std::uint8_t level);
/// scene_maxh of tiles whose parts are `tiles`, in the pack's order of its chunks: Python's max from the first height
/// on, so a scene's tallest is folded from its tiles' kept by their chunks without decoding them again.
[[nodiscard]] double fold_tallest(std::span<const Tallest> tiles) noexcept;
/// Each tile's part of scene_maxh by its chunk's SHA-256 (sorted by it): what a pack's tiles gave, which another pack
/// holding some of the same chunks (a frame cell composed again) takes rather than decoding them.
using TallestByChunk = std::vector<std::pair<tiles::Sha256Digest, Tallest>>;
/// scene_maxh of `pack` at ladder `level` over its tiles of zoom `zoom`, each tile whose chunk `before` holds taken
/// from it and the others decoded (`decoded` counts them); `parts` is every tile's, for the next composition.
[[nodiscard]] tiles::Result<double> scene_maxh(const tiles::Pack& pack, std::uint8_t level, std::uint8_t zoom,
                                               const TallestByChunk& before, TallestByChunk& parts,
                                               std::uint64_t& decoded);

/// The scene's tallest solid at `level`: Python's max of the heights of every building not hidden with a height and
/// every part with a height in the pack's tiles of zoom `zoom` (its finest level when none), each from its variant at
/// `level` where it has one (fold_tallest of each tile's tile_tallest). Decodes every tile of that zoom once; 0 for a
/// pack without solids there.
[[nodiscard]] tiles::Result<double> scene_maxh(const tiles::Pack& pack, std::uint8_t level,
                                               std::optional<std::uint8_t> zoom = std::nullopt);

} // namespace atlas::sun
