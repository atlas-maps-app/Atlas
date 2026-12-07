// The cover (plan-vector D1 "The scene", D3, L14): the tiles a frame draws, each with what draws it, its visible cells,
// its fade and its place relative to the eye. Each frame, from the view and the active pack:
//   - every tile of the pack's finest level whose reach (its features' box and top, tiles::Reach) the view's frustum
//     may see, out to the cover's far distance, is wanted at the finest level within the finest level's reach of the
//     eye (or everywhere when the camera snapped onto one of the region's views: D3 pins L14 there), else at the next
//     level up; where the finest level has no tile, the next level's tiles are wanted for their visible cells;
//   - a wanted tile that is resident draws its visible cells (8 × 8 at L14); one that is not yet draws from its nearest
//     resident ancestor's cells over it (4 × 4 at L12, one L14 tile each), so nothing is ever a hole or drawn twice
//     once an ancestor is resident, and it is requested from the residency (visible tiles by their share of the screen,
//     nearest first; ancestors next, so an ancestor is resident before its children are dropped);
//   - a tile that comes to be drawn fades in over 180 ms (D3 "Transitions": 150-200 ms), so the frame at rest is exact
//     once the fades end;
//   - the levels asked for fit the heaps (ENGINE.md one pack per country, step 7): with a budget, every place's
//     coarsest level is asked for whatever it costs (the stand-in under every view), and the finest level within its
//     reach (the near view as before the levels), then nearest first each other place the level its distance asks for
//     where its tile's bytes fit what is left, else the next coarser that fits; a tile's
//     bytes are its heap ranges' while resident, as they were when it was resident before, else its chunk's raw bytes
//     times what its level's resident tiles take per raw byte (every level's before any of its own was resident),
//     every pass's whatever the parts drawn (a pass not built of a tile by its share, Cover::estimate). A
//     tile no place asks for is not drawn once the tile planned there is, and the world lets it go; so the near tiles
//     are never starved by far ones drawn in their stead. Each place's coarsest tile is kept resident under it while it
//     is in view (kept), so a finer tile drawn in its stead never holds the room the coarser ones wait for.
// Every place is composed in double relative to the eye (view::View::tile_place) through the frame drawn
// (view/Frames.hpp), so a tile of another pack's frame is placed by its affine. A coarser pack may be drawn around the
// active one (D3): its tiles the same way, but those wholly inside the active pack's box (the mask), whose ground lies
// under the active pack's; the world masks the coarser pack's items whose reference points lie inside it. Neighbours
// may be drawn beside them (frame cells' windows, ENGINE.md step 3; up to three, as four cells meet at a corner): each
// one's tiles where neither of those nor a neighbour before it has a tile.
#pragma once

#include "scene/Cells.hpp"
#include "scene/Residency.hpp"
#include "sun/BitTiles.hpp"
#include "view/Frames.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace atlas::scene {

/// No sun bits (CoverTile::sun_base): a tile drawn before its first bits, or a stand-in the sun's scene does not hold.
inline constexpr std::uint32_t no_sun = 0xFFFF'FFFFU;

/// The packs drawn beside the active one at most: the other frame cells in view (ENGINE.md one pack per country, step
/// 4: every cell in view drawn; three where four cells meet, more where a far view reaches beyond the cells around the
/// target: step 7, the levels), and how many of them, the nearest, have a sun's lane (their places' tiles near the
/// eye).
inline constexpr std::size_t max_neighbours = 8;
inline constexpr std::size_t sun_neighbours = 3;

/// One tile the frame draws: the tile wanted, the resident tile that draws it (itself, or its nearest resident
/// ancestor, whose cells over it are drawn), the drawn tile's cells that are visible (bit r · n + c), its fade (0 to
/// 1), its place relative to the eye, its distance from the eye and its share of the screen; and its sun (the world's
/// SunGlobals fills them each frame).
struct CoverTile {
    tiles::TileKey key;
    const ResidentTile* drawn = nullptr;
    std::uint64_t cells = 0;
    float fade = 1.0F;
    shaders::TilePlace place{};
    double distance = 0;
    double share = 0;
    /// The drawn tile's sun bits this frame, on the CPU (the twin's and the passes' own choices): its latest bucket's
    /// and the one before, and the swap's fade weight.
    std::optional<sun::TileView> sun;
    /// Where its texels begin in set 1's sun_bits, in texels (R32G32_UINT: per 32 samples the new bits, then the old;
    /// sample i's in texel sun_base + i / 32, bit i % 32), or no_sun; and how far the swap has faded (old 0, new 1).
    std::uint32_t sun_base = no_sun;
    float sun_weight = 1.0F;
    /// Kept under a tile fading in (ENGINE.md's fades): what the frame before drew where it lies, its nearest ancestor
    /// drawn or else its descendants drawn, until its fade ends; `cells` are its cells under the fading tile. The
    /// ground draws them under the fading tile's ground; Cover::tiles leaves it out, and what stands up draws it only
    /// in Cover::upright's entries of it, as it does a tile drawn's cells under a tile fading in beyond its own places
    /// (an entry under too).
    /// (`fade` is a tile's fade as the picture's completion reckons it; its place's scale.w the fade it is drawn at, 1
    /// for a tile that took over from nothing.)
    bool under = false;
    /// The passes of a part come back on that fade in on it from nothing, a bit each in the registry's order: a
    /// top-up's (Residency's), from the first frame that draws them, over the tile's fade time, the tile's own fade
    /// as it was (ENGINE.md's parts). Each draws its share of the place's range (Cover::dither); 0: none.
    std::uint64_t topped = 0;
};

/// The place a tile's tree and item jobs take where the ground bends (view::View::drop): its place lowered by the
/// bend's drop at the middle of its drawn tile's reach, from the frame's camera as the vertex stages read it
/// (camera.slang's bent: FrameCamera device.w and flags.z, flags.w). The ground bends by the vertex; what stands on a
/// tile bends with its tile, as their stages place it without the bend (shaders/spirv.budget holds the trees' stage at
/// its bytes, and the items' stages place as it does). Across a tile a few km wide the two part by a few metres at the
/// countries' reach, a fraction of a pixel. The place itself, bit for bit, where nothing bends.
[[nodiscard]] shaders::TilePlace bent_place(const shaders::FrameCamera& camera, const CoverTile& t) noexcept;

/// Whether entry `c` of `tiles` (Cover::upright) draws its tile's items: a tile drawn for several tiles (a stand-in
/// ancestor, its cells over each) draws them once, at its first entry, those under a tile fading in too (its entries
/// under, after the tiles drawn, draw none); a tile kept under one fading in draws at each of its entries the items in
/// its cells there (draws_item).
[[nodiscard]] inline bool draws_items(std::span<const CoverTile> tiles, std::size_t c) noexcept {
    for (std::size_t e = 0; e < c; ++e) {
        if (tiles[e].drawn == tiles[c].drawn && !tiles[e].under) return false;
    }
    return true;
}

/// Whether entry `t` of Cover::upright draws item row `row` of its tile, whose cell `cells` holds (ItemTable::cell):
/// every item of a tile drawn, those in its cells alone of a tile kept under one fading in (ENGINE.md's standing fades:
/// its other entries take the rest, each its own cells' range of the dither).
[[nodiscard]] inline bool draws_item(const CoverTile& t, std::span<const std::uint8_t> cells,
                                     std::uint32_t row) noexcept {
    return !t.under || (row < cells.size() && ((t.cells >> cells[row]) & 1U) != 0U);
}

/// What the cover is made of for a frame.
struct CoverInputs {
    /// The active pack (the store's) and the frame drawn; null: no tiles.
    const tiles::StorePack* pack = nullptr;
    /// The camera snapped onto one of the region's views: the finest level everywhere (D3).
    bool pinned = false;
    /// The ladder index tiles are built at (rhead's tolerance_of for the view).
    std::uint8_t tolerance = 0;
    /// How far from the eye the finest level serves (D3: L14 within about 4.7 km), and the next where a third follows
    /// it (a frame cell's coarse level, L13, before its far level, L12: ENGINE.md one pack per country, step 7; to 12
    /// km, as far as alpha 23's windows drew every building).
    double fine_reach = 4700.0;
    double coarse_reach = 12'000.0;
    /// How far the cover reaches (the frustum's far plane, metres of depth).
    double far = 12'000.0;
    /// How far a place whose pack holds no coarser tile there (a cell before the phone took its levels, windows outside
    /// the countries) is drawn at its finest level: the cover's reach before the levels.
    double fine_far = 12'000.0;
    /// The renders' least cull margin, CSS px.
    double margin_px = 40.0;
    /// How long a tile fades in, seconds.
    double fade_seconds = 0.18;
    /// A coarser pack drawn around the active one (D3: the canal ring around the Westerkerk; null: none), the ladder
    /// index its tiles are built at, and the box its tiles are left out under when they lie wholly inside it (the
    /// active pack's box, whose ground covers them; their items inside it are masked by the world).
    const tiles::StorePack* coarser = nullptr;
    std::uint8_t coarser_tolerance = 0;
    std::optional<tiles::GridBox> mask;
    /// The packs drawn beside the active one, in the world's order (World::neighbours: frame cells' windows beside a
    /// render pack or beside a cell's windows, render packs beside a cell's windows; null: none), and the ladder index
    /// each one's tiles are built at. None is masked, but a neighbour's tiles at a place where the active pack, the
    /// coarser one or a neighbour before it has a tile of its finest level are left out: windows are built where no
    /// pack has a tile, and a pack's tile there is the one drawn.
    std::array<const tiles::StorePack*, max_neighbours> neighbours{};
    std::array<std::uint8_t, max_neighbours> neighbour_tolerances{};
    /// The heaps' bytes the tiles asked for may take (0: no limit): the plan's budget.
    std::uint64_t budget = 0;
};

/// What the plan takes a tile to cost per raw byte of its chunk before any tile was resident: the levels' densest
/// tiles hold their walls in 11 to 12 times their raw bytes (Alkmaar's L13, 30 October), their roofs, ground and trees
/// besides.
inline constexpr double first_ratio = 16.0;

/// What the governor takes a tile to draw per raw byte of its chunk before any tile was resident, in triangles (the
/// Noord-Holland levels' and windows' measured, ENGINE.md step 5's governor).
inline constexpr double first_triangle_ratio = 1.0;

/// The frame's cover.
class Cover {
public:
    /// The cover of `view` (its camera in the frame drawn by `frames`) over `in.pack`, drawn from `residency`'s
    /// resident tiles, at `seconds` (the frame's clock). Render thread.
    void update(const view::View& view, const view::Frames& frames, const CoverInputs& in, const Residency& residency,
                double seconds);

    /// The tiles drawn, nearest first.
    [[nodiscard]] std::span<const CoverTile> tiles() const noexcept { return std::span(tiles_).first(drawn_tiles_); }
    /// The same, then the tiles kept under those fading in (CoverTile::under), nearest first: the ground's.
    [[nodiscard]] std::span<const CoverTile> with_under() const noexcept { return tiles_; }
    /// The same, for the world to fill their sun (SunGlobals::prepare).
    [[nodiscard]] std::span<CoverTile> with_under() noexcept { return tiles_; }
    /// What stands up draws (the buildings, trees, things, items and doors; ENGINE.md's standing fades): the tiles
    /// drawn, then each tile under one fading in once for each start of its cells (CoverTile::under; nearest first),
    /// its cells there: a tile kept under, or a tile drawn in its cells under one fading in beyond those its own
    /// entries draw (a stand-in still drawn for another place). Each keeps the dither's levels from its place's
    /// offset.w to its scale.w (shaders/shared/fade.slang): a tile drawn from 0 to its fade where it takes over from a
    /// tile the frame before drew, else to 1; a tile under one from the fade over it to its own (1 but where it fades
    /// in over one in turn), so that every pixel is one tile's. The tiles drawn alone, each whole, while no tile fades
    /// in over one the frame before drew. Laid out by lay_upright (until then, tiles()).
    [[nodiscard]] std::span<const CoverTile> upright() const noexcept {
        return upright_.empty() ? tiles() : std::span<const CoverTile>(upright_);
    }
    /// Whether what stands up draws dithered this frame (a tile fades in over one the frame before drew): the passes
    /// that stand up bind their fading pipelines, whose fragments keep upright()'s ranges.
    [[nodiscard]] bool dithers() const noexcept { return dithers_; }
    /// Lays upright() out from the tiles drawn and those kept under them, their sun filled (after SunGlobals::prepare,
    /// which fills with_under()'s). Render thread.
    void lay_upright();
    /// The requests for the residency (want), by lane and priority.
    [[nodiscard]] std::span<const Request> requests() const noexcept { return requests_; }
    /// The tiles wanted at the finest level that are not resident yet (drawn from an ancestor, or not at all).
    [[nodiscard]] std::size_t missing() const noexcept { return missing_; }
    /// The resident tiles kept under the places in view though not drawn (their handles): with a budget, each place's
    /// coarsest level, the stand-in under every view, which the plan counts whatever it costs. The world keeps them
    /// as it keeps the tiles drawn, so a place zoomed out from draws its coarsest tile at once and its finer ones go:
    /// drawn in its stead, they held the room the coarser tiles of the places around it waited for, which then showed
    /// nothing (the Westerkerk zoomed out from 5 to 20 km, 30 October). And a place's own tile where none of its cells
    /// is seen (its features all beyond the view, or none): let go of as not drawn, it was asked for again the next
    /// frame and built again, again and again while the heaps were full (Alkmaar from 5 km, its finest tiles).
    [[nodiscard]] std::span<const std::uint32_t> kept() const noexcept { return kept_; }
    /// Whether a tile is drawn below its full weight over what it takes over from (its fade below 1, lay_under), or a
    /// part come back on fades in on one (CoverTile::topped): what the picture still changes by. A tile drawn whole
    /// from its first frame, over nothing the frame before drew there, is not fading however young.
    [[nodiscard]] bool fading() const noexcept { return fading_; }
    /// The range of the dither's levels pass `pass` (its place in the registry) draws entry `t` with
    /// (shared/fade.slang, fade_word): its place's, offset.w to scale.w, or for a pass come back on that fades in on it
    /// from nothing (CoverTile::topped) the first part of it, as far as its fade has gone (none at its first frame, all
    /// at its end).
    [[nodiscard]] std::array<float, 2> dither(const CoverTile& t, std::size_t pass) const noexcept;
    /// How many tiles drawn lack a pass a part drawn wants (Residency::lacks: their top-ups not taken yet), which the
    /// picture's completion waits for (MapFrame::complete).
    [[nodiscard]] std::size_t lacking() const noexcept { return lacking_; }
    /// The active pack and the coarser one drawn this frame (their store ids; empty: none).
    [[nodiscard]] std::string_view active() const noexcept { return pack_id_; }
    [[nodiscard]] std::string_view coarser() const noexcept { return coarser_id_; }

    /// The heaps' bytes the tiles asked for this frame are planned to take (0 without a budget), and how many places
    /// the plan gave a coarser level than their distance asks for.
    [[nodiscard]] std::uint64_t planned() const noexcept { return planned_; }
    [[nodiscard]] std::size_t coarsened() const noexcept { return coarsened_; }
    /// The triangles the tiles the places in view are planned at hold (ENGINE.md step 5, the triangle governor's
    /// count): each place its share of its tile's (one of a tile's 4^(fine - z) places), a resident tile's as its
    /// passes count them (PassTile::triangles), one not resident as it was when resident before, else its chunk's raw
    /// bytes times what its level's resident tiles draw per raw byte (any level's before one of its own was
    /// resident). With or without a budget for the heaps.
    [[nodiscard]] std::uint64_t triangles() const noexcept { return triangles_; }
    /// How many places in view nothing draws this frame (neither their tile nor another level's is resident), and how
    /// many of them alpha 23 drew: a window's within fine_far, the reach before the levels.
    [[nodiscard]] std::size_t holes() const noexcept { return holes_; }
    [[nodiscard]] std::size_t near_holes() const noexcept { return near_holes_; }

    /// A resident tile that the frame draws at a place in view only in the stead of the tile the place asks for (a
    /// finer or a coarser level's, until that one is resident), never one a place in view plans or keeps: its key and
    /// pack, the place (its finest level's key) and the tile it asks for, its heaps' bytes, the place's share of the
    /// view (its priority), and the place's other resident level that would stand in without it (backup). One for each
    /// place it stands in at. The world lets it go when a tile waits for room (World::make_room).
    struct StandIn {
        tiles::TileKey key;
        std::string_view pack;
        tiles::TileKey place;
        tiles::TileKey wanted;
        std::uint64_t bytes = 0;
        double share = 0;
        std::optional<tiles::TileKey> backup;
    };
    [[nodiscard]] std::span<const StandIn> stand_ins() const noexcept { return stand_ins_; }
    /// The resident tiles of the places in view that the frame neither draws nor keeps, and that stand in at none nor
    /// would (a finer level's where the coarser one planned is resident, a level's where the window is), each once:
    /// their key, pack and bytes (the rest unused).
    [[nodiscard]] std::span<const StandIn> spare() const noexcept { return spare_; }
    /// A place in view and the resident tile that draws it this frame (its plan's level's, or the one standing in for
    /// it), whether or not any of its cells is seen: the sun's scene takes the place's buildings from that tile
    /// (SunGlobals). One for each place drawn, its pack's finest level's key; its distance from the eye, and whether
    /// the heaps' plan gave it a coarser level than its distance asks for (the pinch audit's).
    struct Placed {
        std::string_view pack;
        tiles::TileKey place;
        tiles::TileKey tile;
        double d = 0.0;
        bool coarsened = false;
    };
    [[nodiscard]] std::span<const Placed> placed() const noexcept { return placed_; }
    /// The place holding (`lat`, `lon`) (the grid's 1e-7°) as the first pack drawn with a place there plans it this
    /// frame: the place (its pack's finest level's key), the tile its plan gives it, and whether that tile is
    /// resident (`residency`'s, the one update drew from); none where no pack drawn has a place there (no tile of any
    /// of its levels, or beyond the reach its tiles are drawn to). The fact at the camera's target
    /// (scene/AtTarget.hpp).
    struct Target {
        tiles::TileKey place;
        tiles::TileKey planned;
        bool resident = false;
    };
    [[nodiscard]] std::optional<Target> target(std::int32_t lat, std::int32_t lon, const Residency& residency) const;

private:
    /// A pack drawn this frame: its store's pack and id, whether it is the active one, and its tiles' ladder index.
    struct Drawn {
        const tiles::StorePack* pack = nullptr;
        std::string_view id;
        bool active = false;
        std::uint8_t tolerance = 0;
    };
    /// One place of a drawn pack's finest level in view: its pack (drawn_'s index), where it lies, how far it is and
    /// its priority, its levels' tiles there (finest first; none where the pack has none), the level its distance asks
    /// for and the level the plan gives it (indexes into keys).
    struct Spot {
        std::uint32_t x = 0;
        std::uint32_t y = 0;
        double d = 0;
        double priority = 0;
        std::array<std::optional<tiles::TileKey>, 3> keys{};
        std::uint8_t pack = 0;
        std::uint8_t want = 0;
        std::uint8_t plan = 0;
    };
    /// The places of one pack in view (the active one; the coarser one outside `mask`; a neighbour where none of
    /// `above` has a tile of its finest level), each with the level its distance asks for.
    void walk(const Drawn& drawn, const view::Frames& frames, const Frustum& frustum, const CoverInputs& in,
              const std::optional<tiles::GridBox>& mask, std::span<const tiles::StorePack* const> above);
    /// What the resident tiles of the packs drawn take: each one's bytes and triangles remembered with the passes built
    /// of it, and per zoom and pass the heaps' bytes and triangles per raw byte of their chunks of the tiles built with
    /// it (shares_, any_).
    void measure(const Residency& residency);
    /// The heaps' bytes tile `k` of pack `p` takes with every pass, whatever the parts drawn (so that the plan is the
    /// same with a part left out as with it drawn, and comes back without a tile planned in the room its passes then
    /// take): those built of it, its ranges' while resident, as they were when it was resident before; the others (a
    /// tile not resident before: every pass) its chunk's raw bytes times their shares at its level (any level's before
    /// one of its own was resident with it); a pass no tile was built with yet (its part left out since the world
    /// began) nothing, until one is. Before any tile was measured: its raw bytes times first_ratio.
    [[nodiscard]] std::uint64_t estimate(const Drawn& p, const tiles::TileKey& k, const Residency& residency) const;
    /// The levels within the budget (Spot::plan).
    void plan(const CoverInputs& in, const Residency& residency);
    /// The triangles tile `k` of pack `p` draws (triangles_'s estimate for it, every pass's as `estimate`'s bytes), and
    /// the places' sum of them.
    [[nodiscard]] double estimate_triangles(const Drawn& p, const tiles::TileKey& k, const Residency& residency) const;
    /// What tile `k` of pack `p` holds of every pass, the heaps' bytes or the triangles, as estimate and
    /// estimate_triangles take it.
    [[nodiscard]] double every_pass(const Drawn& p, const tiles::TileKey& k, const Residency& residency,
                                    bool triangles) const;
    void count_triangles(const Residency& residency);
    /// Pack `p`'s places drawn at their planned levels, and what they lack asked for.
    void emit(std::size_t p, const view::View& view, const view::Frames& frames, const Frustum& frustum,
              const Residency& residency, double seconds);
    void draw(const ResidentTile& tile, std::uint64_t cells, const view::View& view, const view::Frames& frames,
              const Frustum& frustum, tiles::TileKey wanted, double seconds);

    /// A pass come back on that fades in on a tile (CoverTile::topped): its place in the registry, and since when (the
    /// first frame that drew it); in tops_, how far it has faded this frame, and the tile's handle.
    struct Top {
        std::uint8_t pass = 0;
        double since = 0;
        float weight = 0;
        std::uint32_t handle = 0;
    };
    /// A resident tile drawn, and when it was first drawn (its fade).
    struct Shown {
        std::uint32_t handle = 0;
        double since = 0;
        bool drawn = false; // this frame
        bool whole =
            false; // drawn whole from its first frame, the frame before having drawn nothing it takes over from
        std::uint64_t built = 0; // the passes it was drawn with (ResidentTile::built), the frame before
        std::vector<Top> tops;   // its passes come back on, fading in
    };
    /// An ancestor's cells to draw this frame over its missing descendants.
    struct Pending {
        tiles::TileKey key;
        std::uint64_t cells = 0;
        bool planned = false; // a place's own tile (its plan's level), kept though none of its cells is seen
    };
    void keep(std::uint32_t handle);
    void request(const tiles::TileKey& key, Lane lane, double priority, std::uint8_t tolerance, std::string_view pack,
                 std::uint64_t bytes);
    /// The stand-ins and the spare tiles of the frame, once every pack's places are drawn.
    void sort_out(const Residency& residency);
    /// Under each tile fading in, what the frame before drew where it lies (CoverTile::under), after the tiles drawn.
    void lay_under(const view::View& view, const view::Frames& frames, const Frustum& frustum,
                   const Residency& residency, double seconds);

    /// A tile fading in and one it takes over from (lay_under), kept under it or still drawn for another place, for
    /// what stands up (lay_upright): the two's entries in tiles_ (the latter's first).
    struct Pair {
        std::size_t over = 0;
        std::size_t under = 0;
    };
    /// No start: a cell that nothing fading lies over.
    static constexpr float none_start = 2.0F;

    std::vector<CoverTile> tiles_;
    std::vector<Pair> pairs_;                   // this frame's, lay_under's order
    std::vector<std::array<float, 64>> starts_; // by entry of tiles_ and cell, where its range starts (lay_upright)
    std::vector<std::size_t> order_;            // update's sort of tiles_: by entry, the one it was before
    std::vector<std::size_t> moved_;            // the same the other way: by entry before, the one it is
    std::vector<CoverTile> sorted_;             // tiles_ in that order, before the swap
    std::vector<CoverTile> upright_;
    bool dithers_ = false;
    std::size_t drawn_tiles_ = 0;            // tiles_'s tiles drawn, before those kept under the fading ones
    std::vector<std::uint32_t> drew_;        // the handles of the tiles drawn this frame, those kept under too (sorted)
    std::vector<std::uint32_t> drew_before_; // the frame before's
    std::vector<Request> requests_;
    std::vector<Shown> shown_;
    std::vector<Pending> pending_;
    std::string pack_id_;                                   // the active pack's
    std::string coarser_id_;                                // the coarser pack's
    std::array<std::string, max_neighbours> neighbour_ids_; // the neighbours'
    std::size_t missing_ = 0;
    double fade_seconds_ = 0.18;
    bool fading_ = false;
    std::vector<Top> tops_; // this frame's passes come back on, fading in (each tile's once)
    std::size_t lacking_ = 0;
    std::array<Drawn, 2 + max_neighbours> drawn_{};
    std::size_t drawn_count_ = 0;
    std::vector<Spot> spots_;
    std::vector<std::uint32_t> kept_;
    bool planning_ = false; // a budget this frame: the plan and the coarsest levels kept
    std::uint64_t planned_ = 0;
    std::size_t coarsened_ = 0;
    std::size_t holes_ = 0;
    std::size_t near_holes_ = 0;
    double fine_far_ = 12'000.0; // CoverInputs::fine_far, for near_holes_
    std::vector<StandIn> stand_ins_;
    std::vector<StandIn> spare_;
    std::vector<Placed> placed_;
    std::vector<std::uint32_t> standing_;        // the stand-ins' handles, as stand_ins_ (sort_out)
    std::vector<std::uint32_t> backing_;         // the stand-ins' backups' handles
    std::vector<std::uint32_t> planned_handles_; // the resident tiles the places in view plan
    /// What one pass's ranges take of a tile per raw byte of its chunk: the heaps' bytes and the triangles drawn (the
    /// governor's), learnt from the resident tiles built with it (`seen`: one was; a tile built without it, its part
    /// left out, tells nothing of it).
    struct Share {
        double heap = 0;
        double triangles = 0;
        bool seen = false;
    };
    /// The passes reckoned apart (the registry's first; those past them are reckoned built with every tile).
    static constexpr std::size_t share_passes = 16;
    /// Per zoom and pass, the resident tiles' shares, and the same over every zoom (a zoom none of whose tiles was
    /// resident with the pass yet).
    std::array<std::array<Share, share_passes>, 32> shares_{};
    std::array<Share, share_passes> any_{};
    std::size_t passes_seen_ = 0; // the resident tiles' passes, as measured (0: none measured yet)
    /// The tiles resident before (by tile_id), for when they are asked for again: the heaps' bytes and the triangles
    /// their passes built held, and which passes those were.
    struct Held {
        std::uint64_t bytes = 0;
        std::uint64_t triangles = 0;
        std::uint64_t built = 0;
    };
    std::unordered_map<std::uint64_t, Held> held_;
    std::uint64_t triangles_ = 0;
};

} // namespace atlas::scene
