// The buildings (plan-vector D10 "Buildings", D6, D7, D8; K10): one pass draws every building and part as the port's
// _draw_building does, in the objects slot (opaque, front to back by tile, at their true depth, writing the objects
// bit).
//   - Stage T (build, on a worker): geometry/Walls.hpp's primitives, faces and items of the tile at its level, written
//     into one range of the walls heap (twin/building/BuildingTile.hpp): the primitives (4 × uint4: a wall as one cell,
//     a skillion's or a houseboat's wall, a roof's face, an n-gon's piece), the near cells (two words each, cut from
//     their wall in the vertex stage), each face's geometry (2 × uint4), two areas of its colours, and the tile's rows
//     (one per item, written once the tile is taken). The items join the item table; the pass keeps each tile's counts,
//     its cells' ranges and its faces' light inputs (PassTile::cpu).
//   - Stage F (update, on the render thread): for each tile the cover draws, its rows once; its faces' colours for the
//     frame's moment, lit and unlit, on the CPU in binary64 (the port's bits on every device), once a tile and moment
//     into the area of them that no frame in flight reads, which both frame slots then read (passes/Light.cpp: a new
//     moment is lit ahead on a thread of the pass's own while the frames show the one before, ready_for, and the frame
//     that takes it copies its tiles' colours in); and its draws over its visible cells, with its sun bits' first texel
//     in set 1's sun_bits and their fade (scene::CoverTile's, K8's bits: no bits yet, every face unlit).
//     Its near cells are drawn only in the cells where one of their buildings lies nearer than the cells' reach (its
//     rank's near bit; BuildingTile::near_items): anywhere else they would draw nothing.
//   - The objects phase draws the walls and the near cells (shaders/building/draw.slang's walls_vs, 16 points of each
//     one's dilated outline through a static index buffer's fans) and the roofs (roofs_vs, 5 points each), tile by
//     tile from the nearest, at their true depth, so early depth testing shades each visible sample about once; the
//     vertex stage decides every primitive at the frame (shaders/building/building.slangh) from its building's rank
//     entry (its first painter slot and detail band, through the tile's rows). In the app's map a level's tile's kept
//     walls narrower on the screen than 2.5 device px are kept in a list of their own instead (the cull decides
//     them), which the strokes' phase draws at their share of each pixel (record_thin_walls: the far flicker).
//   - The roofs' thin edges (each face's .25, .45 or .4 px stroke, drawn as the objects' thin strokes through
//     ObjectStrokes): stage F writes this frame slot's jobs (each drawn tile's plain runs, the farthest tile first, cut
//     into runs of at most 64); before the main pass (the decide phase) a compute stage decides each such primitive
//     once into a record of its shape at the job's slots (shaders/building/draw.slang's roof_strokes_cs); after every
//     element of the ground (the strokes phase: translucent, at ground_order::objects) one draw a variant draws a
//     segment along each edge each record's stroke follows (roof_strokes_vs), at its face's own depth carried past the
//     edge and a little nearer, so a face's stroke lies over its own fill and over what lies behind its edge, under
//     every nearer face, as the renders paint it after its fill. None in the owner mode (its map takes a face's pixels
//     where its fill drew); where the device cannot make them, the roofs are drawn without them.
//   - The windows (ENGINE.md step 4, the facades: shaders/building/windows.slangh): stage F writes this frame slot's
//     jobs (each drawn tile's runs of windowed walls, at most 64 a job, with each one's shop glazing open or not at
//     night: one of its building's places open at the moment, its tile's hours answered once a minute,
//     passes/OpenHours.hpp; and the glazing's two glasses at night, ShopGlass); before the main pass (the decide phase)
//     each wall's parts are decided once into records, each part by a stage of its own over the walls that have it
//     (windows_cs each window, window_facades_cs the flat detail, church_windows_cs a church's windows,
//     window_materials_cs the material faces), and each wall into its own (its plane, its dark and lit windows' boxes
//     for the glass's gradients, its shop glazing's glass at night) by the first of them it has; in the
//     objects phase, after the walls and roofs, one draw draws every window's frame (its outline dilated by the frames'
//     half width, round joins) and another its glass, opaque, on its wall's plane a lead over the wall's cells. None in
//     the owner mode (a window is its wall's owner's).
//   - A tradition's kit's walls (trad_wall's, with weather): its stucco ground floor's band and its corner boards are
//     the walls' and roofs' primitives (the plain list's, drawn on their wall's plane at leads of their own over its
//     cells); stage F lays each frame's boards' lines (a record a line, where the view resolves them) and eaves'
//     shadows (a record a wall) by day, which the kit walls' phase draws over what lies under them on their walls'
//     planes (translucent, before the material faces).
//   - The detail (frame/Selectors.hpp): the cells' 460 m is the kind's band (its slots near and far); its detail
//     thresholds, each a bit of the rank entry's detail (building.slangh's BUILDING_DETAIL_), are the cells' 460 m, the
//     view's win_d, a church's own windows' 520 m, deep windows' 160 m and sash bars' 140 m, and the rest
//     (building.slangh's list, a kit's corner boards' reach the last).
//   - The twin (emit): every primitive the vertex stage draws, as the port's SVG element, its stroke in its style, and
//   each windowed wall's dark and lit windows' paths (twin/building/BuildingTwin.hpp).
// The roofs' half of the pass (its pipelines and draws, the strokes') is passes/Roofs.cpp; the windows' GPU half is
// passes/Windows.cpp; the light, passes/Light.cpp.
#pragma once

#include "frame/Asked.hpp"
#include "frame/FrameBlock.hpp"
#include "frame/Pass.hpp"
#include "geometry/Walls.hpp"
#include "gpu/Memory.hpp"
#include "gpu/Pipelines.hpp"
#include "passes/ObjectStrokes.hpp"
#include "passes/OpenHours.hpp"
#include "scene/Heaps.hpp"
#include "style/Palette.hpp"
#include "tiles/layers/Buildings.hpp"
#include "twin/building/BuildingTile.hpp"
#include "twin/building/BuildingTwin.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace atlas::scene {
class TileBuild;
struct PassTile;
struct ResidentTile;
} // namespace atlas::scene

namespace atlas::passes {

/// The first of a tile's items that are the buildings pass's (its items are consecutive, in its builder's order).
[[nodiscard]] std::uint32_t first_item(const scene::ResidentTile& tile, std::uint16_t kind) noexcept;

/// Whether `kept` was taken from `now` or a copy of it (one owner), expired or not: its owner lives while it does, so
/// data made since is never taken for what it held (a tile's pass let go of and built again under the same handle).
[[nodiscard]] inline bool same_owner(const std::weak_ptr<const void>& kept,
                                     const std::shared_ptr<const void>& now) noexcept {
    return !kept.owner_before(now) && !now.owner_before(kept);
}

/// The pipeline of the walls' and roofs' opaque fills (building_fs), named `name`, with vertex stage `vertex` of
/// `module` and layout `layout`: at their true depth, writing it and the objects bit (the walls', the roofs' and their
/// kept forms').
[[nodiscard]] gpu::GraphicsDesc building_desc(const frame::PassContext& context, vk::ShaderModule module,
                                              std::string_view name, const char* vertex, vk::PipelineLayout layout);
/// Pipeline `desc` while a tile fades (ENGINE.md's standing fades: the pass binds it while Cover::dithers), named
/// `name`, with its module's fragment stage `fragment`, its own's fading twin, which keeps the samples of its tile's
/// standing fade (shaders/shared/fade.slang).
[[nodiscard]] gpu::GraphicsDesc fading_desc(gpu::GraphicsDesc desc, std::string_view name, const char* fragment);

/// The shop floors' glazing's glass at night in the style of the frame's active pack (its windows, as the frame block
/// takes them: FrameBuilder); none without a pack.
[[nodiscard]] ShopGlass shop_glass_of(const frame::FrameState& state) noexcept;

/// The buildings pass.
class Buildings final : public frame::Pass {
public:
    /// Made and let go of where its light ahead's type is known (passes/Light.cpp), the latter once its thread has
    /// stopped.
    Buildings();
    ~Buildings() override;
    Buildings(const Buildings&) = delete;
    Buildings& operator=(const Buildings&) = delete;
    Buildings(Buildings&&) = delete;
    Buildings& operator=(Buildings&&) = delete;

    [[nodiscard]] std::string_view name() const noexcept override { return "buildings"; }
    [[nodiscard]] std::span<const frame::Phase> phases() const noexcept override { return phase_list; }
    [[nodiscard]] gpu::Result<void> prepare(const frame::PassContext& context) override;
    void release() noexcept override;
    void kinds(frame::Selectors& selectors) override;
    void select(const frame::FrameState& state, frame::Selectors& selectors) override;
    void update(const frame::FrameState& state) override;
    /// A new moment's light ahead (passes/Light.cpp): every tile the frame before drew (`last`'s cover) lit for `next`
    /// on the pass's own thread, the tiles of each frame drawn meanwhile added; ready once every one is lit, and at
    /// once for a moment of the light the frames show.
    [[nodiscard]] bool ready_for(const frame::FrameState& last, const shaders::Theme& next,
                                 const std::function<void()>& wake) override;
    void record(const frame::Recording& recording, std::uint32_t phase) override;
    [[nodiscard]] gpu::Result<void> build(scene::TileBuild& build) const override;
    /// Its stage T serves every part of the buildings pass (style::camera_part::buildings).
    [[nodiscard]] std::uint64_t camera_parts() const noexcept override;
    void emit(const frame::FrameState& state, twin::Stream& out, std::uint32_t phase) const override;

    /// The phases: the drawing (objects); the roofs' thin edges, decided before the main pass (offscreen) and drawn
    /// after every element of the ground (translucent, at ground_order::objects: passes/Ground.hpp); the walls'
    /// material faces, decided with the windows and drawn over what lies under them just before the roofs' edges
    /// (translucent); a kit roof's tile courses and lit ridge, over its slopes and their edges just after them; a kit
    /// wall's boards' lines and eaves' shadow, over what lies under them just before the material faces.
    static constexpr std::uint32_t draw_phase = 0;
    static constexpr std::uint32_t decide_phase = 1;
    static constexpr std::uint32_t strokes_phase = 2;
    static constexpr std::uint32_t materials_phase = 3;
    static constexpr std::uint32_t roof_lines_phase = 4;
    static constexpr std::uint32_t kit_walls_phase = 5;
    static constexpr std::int32_t strokes_order = 1000;
    static constexpr std::int32_t materials_order = strokes_order - 1;
    static constexpr std::int32_t roof_lines_order = strokes_order + 1;
    static constexpr std::int32_t kit_walls_order = materials_order - 1;

    /// What the last frame's strokes were: their jobs and records (one a plain primitive of the drawn runs).
    struct StrokeCounts {
        std::uint32_t jobs = 0;
        std::uint32_t records = 0;
    };
    [[nodiscard]] StrokeCounts stroke_counts() const noexcept { return stroke_counts_; }
    /// Whether the roofs' thin edges are drawn (the pass made their pipelines: not in the owner mode).
    [[nodiscard]] bool strokes() const noexcept { return strokes_ != nullptr; }
    /// The windows' decide stages (shaders/building/draw.slang), each run over the facade walls that have its part
    /// this frame: the windows and their near records (windows_cs), the flat detail: shop glazing, plinths and
    /// cornices (window_facades_cs), the churches' own windows (church_windows_cs), the material faces
    /// (window_materials_cs).
    enum class WindowStage : std::uint8_t { windows, facades, churches, materials };
    static constexpr std::size_t window_stages = 4;
    /// What the last frame's windows were: their jobs, the facade walls and the windows they decided (a shop's
    /// glazing among them), the windows of the walls nearer than 160 m (their reveals, sills and sash bars), the
    /// facades with a plinth or a cornice, the churches' own windows, and the material faces' fills and lines.
    struct WindowCounts {
        std::uint32_t jobs = 0;
        std::uint32_t walls = 0;
        std::uint32_t windows = 0;
        std::uint32_t nears = 0;
        std::uint32_t facades = 0;
        std::uint32_t churches = 0;
        std::uint32_t material_fills = 0;
        std::uint32_t material_lines = 0;
        std::uint32_t beams = 0;       ///< the hoist beams under old gables and on a kit's gables
        std::uint32_t roof_lines = 0;  ///< a kit roof's tile courses (a record a course) and lit ridges
        std::uint32_t kit_lines = 0;   ///< a kit wall's boards' lines (a record a line)
        std::uint32_t kit_shadows = 0; ///< and its eaves' shadows (a record a wall)
        /// Each decide stage's walls, in WindowStage's order (none: the stage did not run).
        std::array<std::uint32_t, window_stages> stage_walls{};
    };
    [[nodiscard]] WindowCounts window_counts() const noexcept { return window_counts_; }
    /// The triangles the last frame submitted for its walls, near cells and roofs, and the ones the GPU's cull kept of
    /// them (read back from that frame's indirect draws, so only once it has finished); none kept where the device
    /// draws them as their runs (no kept pipelines), every one submitted. Of the kept, the triangles drawn from shape
    /// records (their primitives decided once: passes/Kept.cpp), the bytes of records the frame wrote (each read back
    /// by its points), and the bytes both frame slots' records' buffers hold.
    struct KeptCounts {
        std::array<std::uint64_t, 3> submitted{};
        std::array<std::uint64_t, 3> kept{};
        std::array<std::uint64_t, 3> shaped{};
        std::uint64_t shape_bytes = 0;
        std::uint64_t shape_memory = 0;
    };
    [[nodiscard]] KeptCounts kept_counts() const;
    /// The most chunks of the walls' and of the near cells' kept lists a frame draws from shape records (each primitive
    /// decided once), the rest decided at each point; unset, as many as its frame slot's last frame kept with a quarter
    /// more, within the records' budget (passes/Kept.cpp). For the tests, which hold either way of drawing a list, and
    /// the two in one list, to the same pixels, and for VK bench, which draws the map's far views with the records on
    /// and off in turn (frame::MapFrame::set_shape_records).
    void most_shape_chunks(std::optional<std::uint32_t> most) noexcept { most_shape_chunks_ = most; }
    /// "" where the kept walls and near cells can be drawn from shape records, else why not: the lists drawn as their
    /// runs (no kept pipelines), or each kept primitive decided at each point (no records' pipelines).
    [[nodiscard]] std::string_view records_why() const noexcept;
#if defined(ATLAS_TESTS)
    /// Every kept job's tile on the dither's levels from `range`[0] to `range`[1] (its place's offset.w and scale.w:
    /// ENGINE.md's standing fades), the pass dithering; unset, each tile's own. For the tests, which hold the kept
    /// walls and near cells drawn from their records to the pixels of each decided at each point while a tile fades.
    void fade_every(std::optional<std::array<float, 2>> range) noexcept { fade_every_ = range; }
    /// Every tile's buildings built as a level's tile's are (geometry::BuildingInput::lean: each wall its one cell, no
    /// windowed walls, the records lean), so the tests hold the lean records to the twin with every shape of the
    /// synthetic tiles; set before the world builds a tile.
    void lean_every_tile(bool on) noexcept { lean_every_ = on; }
    /// The tests' and the measure's switch: in the app's map the levels' tiles' kept walls narrower on the screen
    /// than 2.5 device px drawn at their share of each pixel (record_thin_walls; on by default), else on the samples
    /// as every other wall (tests/frame/pinch_audit_vk_test.cpp's ATLAS_PINCH_THIN_WALLS).
    void draw_thin_walls(bool draw) noexcept { thin_walls_ = draw; }
    /// The tests' (buildings_vk_test): the records' lists in memory the CPU reads (read_records). Set before the first
    /// frame.
    void set_readable(bool on) noexcept { readable_ = on; }
    /// The last frame's records as the GPU draws them, each list in its draws' order, a record's uint4s together: what
    /// the strokes' and the windows' decide stages wrote (building.slangh's BuildingStrokeRecord, windows.slangh's
    /// records), and what the CPU laid (the hoist beams; the lines: a kit's walls' boards' lines, then its eaves'
    /// shadows, then its roofs' lines).
    struct Records {
        std::vector<hlsl::uint4> strokes;
        std::vector<hlsl::uint4> windows;
        std::vector<hlsl::uint4> walls;
        std::vector<hlsl::uint4> nears;
        std::vector<hlsl::uint4> facades;
        std::vector<hlsl::uint4> churches;
        std::vector<hlsl::uint4> material_fills;
        std::vector<hlsl::uint4> material_lines;
        std::vector<hlsl::uint4> beams;
        std::vector<hlsl::uint4> lines;
        std::uint32_t kit_lines = 0;
        std::uint32_t kit_shadows = 0;
    };
    /// Them (set_readable; read once that frame has finished).
    [[nodiscard]] Records read_records() const;
#endif
    /// How many chunks the last frame's thin walls' list may fill (0: no job left it any wall).
    [[nodiscard]] std::uint32_t thin_wall_chunks() const noexcept;
    /// How many of the last frame's tile draws read lean records.
    [[nodiscard]] std::size_t lean_draws() const noexcept {
        return static_cast<std::size_t>(std::ranges::count_if(draws_, [](const TileDraw& d) { return d.tile->lean; }));
    }
    /// Whether the windows are drawn (the pass made their pipelines: not in the owner mode).
    [[nodiscard]] bool windows() const noexcept { return windows_ != nullptr; }
    /// The most windows a frame decides (64 bytes a record, 160 more nearer than 160 m): the jobs beyond are left out,
    /// once logged. A tile holds no more (stage T's bound, geometry/Walls.cpp and sun/Samples.cpp alike).
    static constexpr std::uint32_t max_windows = tiles::building::most_tile_windows;
    /// The most church windows a frame draws (416 bytes a record; the jobs' church words hold 16 bits of them): the
    /// walls beyond go without, once logged.
    static constexpr std::uint32_t max_churches = 0xFFFFU;
    /// The most material fills and lines a frame draws (64 and 48 bytes a record): the walls beyond go without, once
    /// logged.
    static constexpr std::uint32_t max_materials = 1U << 20U;

    /// The item kind the pass's items take (its Selectors row, from kinds()).
    [[nodiscard]] std::uint16_t kind() const noexcept { return kind_; }
    /// What the last emit wrote: its elements, and how many of them their sun bit lit (the twin's count, for tests).
    struct Emitted {
        std::size_t elements = 0;
        std::size_t sunlit = 0;
    };
    [[nodiscard]] Emitted emitted() const noexcept { return emitted_; }
    /// Each element the last emit wrote, its depth as the vertex stage gives it, in the stream's order (the tests'
    /// depth raster).
    [[nodiscard]] std::span<const twin::ElementDepth> depths() const noexcept { return depths_; }
    /// The CPU's light so far. On the render thread: the tiles it lit for a moment (into an area of their colours,
    /// which both frame slots then read), their faces, the time it took and the longest a tile took; and the tiles
    /// whose colours it copied in from the light ahead, and the time the copies took. Ahead, on the pass's own thread:
    /// the tiles it lit, their faces and the time it took, counted as the frame that takes their moment takes them.
    struct Lighting {
        std::uint64_t tiles = 0;
        std::uint64_t faces = 0;
        double ms = 0.0;
        double longest_ms = 0.0;
        std::uint64_t copied = 0;
        double copy_ms = 0.0;
        std::uint64_t ahead_tiles = 0;
        std::uint64_t ahead_faces = 0;
        double ahead_ms = 0.0;
    };
    [[nodiscard]] Lighting lighting() const noexcept { return lighting_; }
    void reset_lighting() noexcept { lighting_ = {}; }
#if defined(ATLAS_TESTS)
    /// Waits until the light ahead has lit every tile asked for (tests).
    void wait_ahead();
#endif

    /// The primitives per index buffer chunk (65,536 points of u16 indexes), and each one's indexes.
    static constexpr std::uint32_t edged_chunk = 4096;
    static constexpr std::uint32_t edged_indices = 42; // a fan of 14 triangles over 16 points
    static constexpr std::uint32_t plain_chunk = 13107;
    static constexpr std::uint32_t plain_indices = 9; // a fan of 3 triangles over 5 points

private:
    static constexpr std::array<frame::Phase, 6> phase_list{{
        {.slot = frame::Slot::objects, .order = 0, .id = draw_phase},
        {.slot = frame::Slot::offscreen, .order = 0, .id = decide_phase},
        {.slot = frame::Slot::translucent, .order = strokes_order, .id = strokes_phase},
        {.slot = frame::Slot::translucent, .order = materials_order, .id = materials_phase},
        {.slot = frame::Slot::translucent, .order = roof_lines_order, .id = roof_lines_phase},
        {.slot = frame::Slot::translucent, .order = kit_walls_order, .id = kit_walls_phase},
    }};

    using Run = BuildingRun;
    /// One tile's draws: its push constants (without the list's first primitive or near cell, nor its list's kind),
    /// and its runs of each list.
    struct TileDraw {
        std::array<std::byte, 64> push{};
        std::uint32_t edged_at = 0;   ///< the walls heap's uint4 index of the tile's first edged primitive
        std::uint32_t cells_at = 0;   ///< of its first near cells
        std::uint32_t plain_at = 0;   ///< of its first plain primitive
        std::uint32_t windows_at = 0; ///< of its first windowed wall
        std::uint32_t edged_runs = 0;
        std::uint32_t cell_runs = 0;
        std::uint32_t plain_runs = 0;
        std::uint32_t window_runs = 0;
        std::uint32_t runs_first = 0;   ///< its runs in runs_: edged, then near cells, then plain, then windowed walls
        std::uint32_t windows_from = 0; ///< its window group's first sun sample
        const BuildingTile* tile = nullptr;  ///< its layout (the windowed walls' windows, for the jobs)
        std::span<const std::uint32_t> rows; ///< its items' rows (their ranks say whose windows the frame draws)
        std::uint32_t reveals = 0;           ///< the walls heap's word of its reveals' colours at the frame's moment
        std::uint32_t facades = 0;           ///< the walls heap's uint4 of its items' plinths' and cornices' slots
        double distance = 0;                 ///< the tile's distance from the eye (the draws go nearest first)
        /// Kept under a tile fading in (scene::CoverTile::under: ENGINE.md's standing fades), its cells there: the
        /// records the CPU makes (the hoist beams, a kit's lines and shadows) keep its items in them alone; 0 for a
        /// tile drawn, every item.
        std::uint64_t under = 0;
        /// Whether it makes those records: not an entry under one fading in of a tile drawn, whose entries drawn make
        /// them as at rest (scene::draws_items).
        bool records = true;
    };

    /// The roofs' thin edges' pipelines, sets and buffers (below; made in passes/Roofs.cpp).
    struct Strokes;
    /// The windows' (below; made in passes/Windows.cpp).
    struct Windows;
    /// The kept primitives' (below; made in passes/Kept.cpp).
    struct Kept;
    /// The light of a new moment ahead, on a thread of the pass's own (passes/Light.cpp).
    struct Ahead;

    [[nodiscard]] gpu::Result<void> prepare_roofs(const frame::PassContext& context);
    [[nodiscard]] gpu::Result<void> prepare_strokes(const frame::PassContext& context);
    [[nodiscard]] gpu::Result<void> prepare_windows(const frame::PassContext& context);
    [[nodiscard]] gpu::Result<void> prepare_kept(const frame::PassContext& context);
    void record_walls(const frame::Recording& recording);
    void record_roofs(const frame::Recording& recording);
    /// This frame slot's kept primitives' jobs, from the draws (stage F): every run of the walls, the near cells and
    /// the roofs, in the order their draws go, in jobs of at most 64.
    void write_kept_jobs(std::uint32_t slot);
    /// The cull, the scan and the scatter (the decide phase), and list `list`'s kept draws (0 the walls, 1 the near
    /// cells, 2 the roofs).
    void record_kept_cull(const frame::Recording& recording);
    void record_kept(const frame::Recording& recording, std::uint32_t list);
    /// The thin walls (the far flicker): the levels' tiles' kept walls narrower on the screen than building.slangh's
    /// BUILDING_THIN_PX, which the cull keeps in a list of their own in the app's map (BUILDING_LIST_THIN in their
    /// jobs), drawn in the strokes' phase, after everything opaque and the ground's translucent layers: their colour
    /// at the share of each pixel they hold, over what lies behind them, depth tested and not written, the list's
    /// chunks last first (the farthest tiles' first). As any blended thing they are hidden behind what is nearer and
    /// write no depth, so a translucent thing drawn after them (a tree's side) lies over them whichever is nearer; a
    /// depth draw after their colour hid those on the walls' samples, at a pass more over the list and with the
    /// samples' twinkle back (ENGINE.md). The objects bit is left alone: a pixel a thin wall holds part of is no
    /// silhouette of the objects group to the composite.
    void record_thin_walls(const frame::Recording& recording);
    /// Whether this frame draws its walls, near cells and roofs kept.
    [[nodiscard]] bool drawn_kept() const noexcept;
    /// This frame slot's stroke jobs, from the draws (stage F).
    void write_jobs(std::uint32_t slot);
    /// This frame slot's window jobs, from the draws (stage F): the walls of the items whose windows the frame's ranks
    /// draw, with their windows' widths.
    void write_window_jobs(std::uint32_t slot, const frame::FrameState& state);
    void record_decide(const frame::Recording& recording);
    void record_window_decide(const frame::Recording& recording);
    void record_strokes(const frame::Recording& recording);
    void record_windows(const frame::Recording& recording);
    void record_materials(const frame::Recording& recording);
    void record_roof_lines(const frame::Recording& recording);
    void record_kit_walls(const frame::Recording& recording);

    /// The rows of a tile's items, written once into its range in `heaps` (the render thread, the first frame it is
    /// drawn).
    void write_rows(scene::Heaps& heaps, const scene::ResidentTile& tile, const scene::PassTile& mine,
                    const BuildingTile& b);
    /// The area of the tile's colours (0 or 1) that frame slot `slot` reads at this frame's moment (passes/Light.cpp),
    /// with the walls of the building `asked` about, where the tile holds it, in its flat colour (lit and unlit alike):
    /// where neither area holds the moment and that building's revision, lit first into the one the other slot's frame,
    /// which may be in flight, does not read (copied in from the light ahead where it lit the tile, else lit now), and
    /// `wrote` set: the heaps' flush is the caller's.
    [[nodiscard]] std::uint32_t light(scene::Heaps& heaps, const shaders::Theme& theme, std::uint32_t slot,
                                      const scene::ResidentTile& tile, const std::optional<frame::AskedBuilding>& asked,
                                      const scene::PassTile& mine, const BuildingTile& b, bool& wrote);
    /// The tiles the light ahead lit for the frame's new moment `theme`, taken by the frame that takes it, and let go
    /// of once that frame's tiles have their colours.
    void take_ahead(const shaders::Theme& theme);
    /// Whether `state` shows a moment other than the last frame's (its theme, or the user's palette): then it is the
    /// moment, a new one.
    [[nodiscard]] bool new_moment(const frame::FrameState& state);
    void drop_ahead() noexcept;
    /// The light ahead of a moment the frame builder no longer asks about (ready_for not asked since the last frame:
    /// its inputs back at the moment shown) let go of, with the tiles it holds.
    void forget_ahead();

    std::uint16_t kind_ = 0;
#if defined(ATLAS_TESTS)
    bool lean_every_ = false;                        // lean_every_tile
    bool thin_walls_ = true;                         // draw_thin_walls
    bool readable_ = false;                          // set_readable
    std::optional<std::array<float, 2>> fade_every_; // fade_every
#endif
    bool grounded_ = false; ///< the frame is the app's map's (update)
    std::optional<std::uint32_t> most_shape_chunks_;
    /// The parts the map leaves out this frame (the camera state's, style::camera_part), from select on.
    std::uint64_t left_out_ = 0;
    [[nodiscard]] bool out(std::uint64_t part) const noexcept { return (left_out_ & part) != 0U; }
    mutable Emitted emitted_;
    mutable std::vector<twin::ElementDepth> depths_;
    Lighting lighting_;
    /// The shop floors' hours' answers at the frame's moment (their glazing at night): the render thread's, the
    /// jobs' and emit's.
    mutable OpenHours hours_;

    // made in prepare
    vk::raii::ShaderModule draw_module_{nullptr};
    vk::raii::Pipeline walls_{nullptr};
    vk::raii::Pipeline roofs_{nullptr};
    /// The same while a tile fades (building_fading_fs), bound while dithers_ (as are the windows' and the kept
    /// primitives' fading pipelines).
    vk::raii::Pipeline walls_fading_{nullptr};
    vk::raii::Pipeline roofs_fading_{nullptr};
    gpu::Buffer edged_index_;
    gpu::Buffer plain_index_;
    vk::PipelineLayout frame_layout_;
    std::unique_ptr<Strokes> strokes_;
    StrokeCounts stroke_counts_;
    std::unique_ptr<Windows> windows_;
    WindowCounts window_counts_;
    bool windows_capped_ = false;   ///< a frame's windows passed max_windows (logged once)
    bool churches_capped_ = false;  ///< a frame's church windows passed max_churches (logged once)
    bool materials_capped_ = false; ///< a frame's material fills or lines passed max_materials (logged once)
    std::unique_ptr<Kept> kept_;

    // the render thread's, per frame
    /// What stands up draws dithered this frame (scene::Cover::dithers): the fading pipelines are bound.
    bool dithers_ = false;
    /// `fading` while dithers_ (where the pass made it), else `rest`.
    [[nodiscard]] vk::Pipeline pick(const vk::raii::Pipeline& rest, const vk::raii::Pipeline& fading) const noexcept {
        return dithers_ && *fading ? *fading : *rest;
    }
    std::vector<TileDraw> draws_;
    std::vector<Run> runs_;
    /// The tiles (their handles) whose rows are written, and the buildings' data they were written for: a tile's
    /// buildings let go of and built again (their part left out and drawn again, scene::Residency::retire_passes)
    /// lie in a new range, written anew.
    std::unordered_map<std::uint32_t, std::weak_ptr<const void>> rows_written_;
    std::vector<std::uint32_t> drawn_handles_;
    /// The tiles (their handles) with a building nearer than the cells' reach this frame: no other's near cells draw.
    std::vector<std::uint32_t> near_tiles_;
    /// A tile's two areas of colours (BuildingTile::colours_at, reveals_at): the moment each holds (0: none), the
    /// revision of the building asked about it was lit with where the tile holds that building (0 where it holds none),
    /// and the one each frame slot reads.
    struct Lit {
        std::array<std::uint64_t, 2> moment{};
        std::array<std::uint64_t, 2> asked{};
        std::array<std::uint8_t, 2> read{0, 1};
        /// The buildings' data its areas were lit for (as rows_written_'s: built again, its new range holds none).
        std::weak_ptr<const void> of;
    };
    /// The moments the CPU's light has seen (a moment: the frame block's theme), and each tile's areas.
    std::array<std::byte, sizeof(shaders::Theme)> theme_{};
    style::PaletteBlock palette_{}; ///< the user's palette the moment is lit in (FrameState::palette's)
    std::uint64_t moment_ = 0;
    std::unordered_map<std::uint32_t, Lit> lit_;
    /// The building asked about, and its revision (a count of its changes).
    std::optional<frame::AskedBuilding> asked_;
    std::uint64_t asked_revision_ = 0;
    std::vector<std::uint32_t> colours_;
    std::vector<std::uint32_t> reveals_;
    std::vector<std::uint16_t> asked_items_; ///< light()'s: the asked building's items in the tile it lights
    std::unique_ptr<Ahead> ahead_;           ///< made as the first new moment is asked about
    bool asked_ahead_ = false;               ///< ready_for was asked since the last frame
};

struct Buildings::Strokes {
    const gpu::Device* device = nullptr;
    /// Set 2: the jobs (the compute stage's), the records as the vertex stage reads them and as the compute stage
    /// writes them; a set, a jobs buffer (written by the CPU) and a records buffer (the GPU's) a frame slot.
    vk::raii::DescriptorSetLayout set_layout{nullptr};
    vk::raii::DescriptorPool pool{nullptr};
    std::array<vk::raii::DescriptorSet, 2> sets{vk::raii::DescriptorSet{nullptr}, vk::raii::DescriptorSet{nullptr}};
    std::array<gpu::Buffer, 2> jobs;
    std::array<gpu::Buffer, 2> records;
    /// The strokes' pipelines' layout (the frame's sets, then set 2), the compute stage's, and its pipeline.
    vk::raii::PipelineLayout layout{nullptr};
    vk::raii::PipelineLayout compute_layout{nullptr};
    vk::raii::Pipeline decide{nullptr};
    /// roof_strokes_vs's two pipelines.
    ObjectStrokes draw;
    // the render thread's, per frame: the jobs' words, the frame slot they went to, and what they hold
    std::vector<std::uint32_t> words;
    std::uint32_t slot = 0;
    std::uint32_t jobs_now = 0;
    std::uint32_t records_now = 0;
};

struct Buildings::Windows {
    const gpu::Device* device = nullptr;
    /// Set 2 of the windows' pipelines: the jobs (the compute stage's), the windows' records as the compute stage
    /// writes them and as the vertex stages read them, the walls' records alike; a set, a jobs buffer (written by the
    /// CPU) and a buffer of each record (the GPU's) a frame slot.
    vk::raii::DescriptorSetLayout set_layout{nullptr};
    vk::raii::DescriptorPool pool{nullptr};
    std::array<vk::raii::DescriptorSet, 2> sets{vk::raii::DescriptorSet{nullptr}, vk::raii::DescriptorSet{nullptr}};
    std::array<gpu::Buffer, 2> jobs;
    std::array<gpu::Buffer, 2> records;
    std::array<gpu::Buffer, 2> walls;
    std::array<gpu::Buffer, 2> nears;
    std::array<gpu::Buffer, 2> facades;
    std::array<gpu::Buffer, 2> churches;
    std::array<gpu::Buffer, 2> material_fills;
    std::array<gpu::Buffer, 2> material_lines;
    std::array<gpu::Buffer, 2> beams; ///< the hoist beams' records, which the CPU writes each frame
    /// The lines' records, which the CPU writes each frame: a kit's walls' boards' lines and eaves' shadows, then its
    /// roofs' lines (each record six uint4).
    std::array<gpu::Buffer, 2> roof_lines;
    /// The draws' layout (the frame's sets, then set 2), the compute stages', their pipelines (WindowStage's order),
    /// and the near windows' parts', the facades', the glass's, the frames' and the church windows' pipelines; the
    /// material faces' fills' and lines' (translucent).
    vk::raii::PipelineLayout layout{nullptr};
    vk::raii::PipelineLayout compute_layout{nullptr};
    std::array<vk::raii::Pipeline, window_stages> decide{vk::raii::Pipeline{nullptr}, vk::raii::Pipeline{nullptr},
                                                         vk::raii::Pipeline{nullptr}, vk::raii::Pipeline{nullptr}};
    vk::raii::Pipeline near{nullptr};
    vk::raii::Pipeline facades_pipeline{nullptr};
    vk::raii::Pipeline glass{nullptr};
    vk::raii::Pipeline frames{nullptr};
    vk::raii::Pipeline church{nullptr};
    vk::raii::Pipeline material_fills_pipeline{nullptr};
    vk::raii::Pipeline material_lines_pipeline{nullptr};
    vk::raii::Pipeline beams_pipeline{nullptr};
    vk::raii::Pipeline roof_lines_pipeline{nullptr};
    vk::raii::Pipeline kit_shadows_pipeline{nullptr};
    /// The same while a tile fades, those whose fragments write no coverage at rest (building_fading_fs,
    /// window_glass_fading_fs, material_fading_fs); the frames', the beams' and the lines' fragments, which write
    /// theirs, keep their standing fade's samples among it at rest too.
    vk::raii::Pipeline near_fading{nullptr};
    vk::raii::Pipeline facades_fading{nullptr};
    vk::raii::Pipeline glass_fading{nullptr};
    vk::raii::Pipeline church_fading{nullptr};
    vk::raii::Pipeline material_fills_fading{nullptr};
    vk::raii::Pipeline material_lines_fading{nullptr};
    vk::raii::Pipeline kit_shadows_fading{nullptr};
    // the render thread's, per frame: the jobs' words (each decide stage's lanes after the jobs), the frame slot they
    // went to, and what they hold (each stage's lanes and its first word; the church windows' records, and the most
    // segments of leading one of them has; the material faces' records)
    std::vector<std::uint32_t> words;
    std::array<std::vector<std::uint32_t>, window_stages> lanes;
    std::uint32_t slot = 0;
    std::uint32_t jobs_now = 0;
    std::array<std::uint32_t, window_stages> lanes_now{};
    std::array<std::uint32_t, window_stages> lanes_at{};
    std::uint32_t walls_now = 0;
    std::uint32_t records_now = 0;
    std::uint32_t nears_now = 0;
    std::uint32_t facades_now = 0;
    std::uint32_t churches_now = 0;
    std::uint32_t segments_now = 0;
    std::uint32_t material_fills_now = 0;
    std::uint32_t material_lines_now = 0;
    std::uint32_t beams_now = 0;
    std::uint32_t roof_lines_now = 0;
    std::uint32_t kit_lines_now = 0; ///< the lines' first records: the kit walls' lines, then their shadows
    std::uint32_t kit_shadows_now = 0;
    std::vector<hlsl::uint4> beam_words;      ///< this frame's beam records, as the CPU writes them
    std::vector<hlsl::uint4> roof_line_words; ///< and its lines'
};

struct Buildings::Kept {
    const gpu::Device* device = nullptr;
    /// Set 2 of the kept pipelines and of the cull's compute stages: the jobs (the CPU's), their candidates' counts and
    /// places, the kept primitives (as the scatter writes them and the vertex stage reads them), the lists' kept counts
    /// and chunks' indirect draws, and the kept walls' and near cells' shape records (as the shapes' scatter writes
    /// them and the vertex stage reads them); a set and a buffer of each a frame slot (the draws' read back, for the
    /// counts and the next frame of the slot's records).
    vk::raii::DescriptorSetLayout set_layout{nullptr};
    vk::raii::DescriptorPool pool{nullptr};
    std::array<vk::raii::DescriptorSet, 2> sets{vk::raii::DescriptorSet{nullptr}, vk::raii::DescriptorSet{nullptr}};
    std::array<gpu::Buffer, 2> jobs;
    std::array<gpu::Buffer, 2> counts;
    std::array<gpu::Buffer, 2> kept;
    std::array<gpu::Buffer, 2> draws;
    std::array<gpu::Buffer, 2> shapes;
    /// The most bytes of shape records a frame slot's buffer holds on the device (passes/Kept.cpp's most_shape_bytes).
    vk::DeviceSize shape_budget = 0;
    /// The kept draws' layout (the frame's sets, then set 2), the compute stages', their pipelines and the kept walls'
    /// and roofs' pipelines, decided at each point, and the walls' and near cells' from their records (with the
    /// records' scatter, none where the device cannot make them: every kept primitive decided at each point), each
    /// with its pipeline while a tile fades.
    vk::raii::PipelineLayout layout{nullptr};
    vk::raii::PipelineLayout compute_layout{nullptr};
    vk::raii::Pipeline cull{nullptr};
    vk::raii::Pipeline scan{nullptr};
    vk::raii::Pipeline scatter{nullptr};
    vk::raii::Pipeline shape_scatter{nullptr};
    vk::raii::Pipeline walls{nullptr};
    vk::raii::Pipeline roofs{nullptr};
    vk::raii::Pipeline walls_fading{nullptr}; ///< the same while a tile fades (building_fading_fs)
    vk::raii::Pipeline roofs_fading{nullptr};
    vk::raii::Pipeline walls_shaped{nullptr};
    vk::raii::Pipeline walls_shaped_fading{nullptr}; ///< the same while a tile fades (walls_shape_fading_vs)
    /// The thin walls' list's (record_thin_walls): decided at each point and from the records, blended, the depth
    /// tested and not written, a tile's fade in their fragments. None where the device cannot make them: every wall
    /// then stays on the samples.
    vk::raii::Pipeline thin{nullptr};
    vk::raii::Pipeline thin_shaped{nullptr};
    gpu::Buffer thin_index; ///< their boxes' fans (two triangles over a wall's 4 points), a chunk's
    // the render thread's, per frame: the jobs' words, the frame slot they went to, their count, and each list's first
    // chunk draw, chunk draws, primitives submitted and shape records; each frame slot's, whether its draws hold its
    // last frame's kept counts
    std::vector<std::uint32_t> words;
    std::uint32_t slot = 0;
    std::uint32_t jobs_now = 0;
    std::array<std::uint32_t, 4> first_draw{};
    std::array<std::uint32_t, 4> chunks{};
    std::array<std::uint32_t, 4> submitted{};
    std::array<std::uint32_t, 4> records{};
    std::array<bool, 2> counted{};
};

} // namespace atlas::passes
