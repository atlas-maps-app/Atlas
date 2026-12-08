// The frame builder (plan-vector D1, D5.12, D6, K7): the map's frame, what the device layer's renderer draws
// (gpu::Content, gpu/Frames.hpp) in place of VK bench's stand-in. Each frame, on the render thread:
//   1. stage F's per-frame values from the gesture camera (Kotlin's CameraState for this vsync) and the moment: the
//      engine camera on the device (view/Camera.hpp, through the active pack's ViewLadder when there is one,
//      view/Ladder.hpp), the screen layers (view/ScreenLayers.hpp), the cover (scene/Cover.hpp) and the painter ranks
//      (frame/Ranks.hpp), then every pass's own update (its draw lists). A new moment is shown once every pass is ready
//      for it (Pass::ready_for: the buildings' light, lit ahead on the pass's own thread), the frames showing the one
//      before till then, so the frame that first shows it shows it whole and none of them does a moment's long work;
//   2. the frame's slice of set 0's ring: the frame block (camera, theme, screen layers, counts), the rank table and
//      the selector table, written once, flushed;
//   3. the command buffer, in D5.12's order: the offscreen phases; the main pass's scene subpass (objects front to
//      back, the opaque ground, translucent in painter's order) with sets 0 and 1 bound once; the composite subpass
//      (the composite, then the labels and overlays); the phases after the main pass; with the GPU timestamps
//      gpu::Frames reads (Mark::offscreen, main, after) and each pass's counts.
// In both frame routes (dynamic rendering with local reads, the render pass with two subpasses), in every frame
// configuration the device layer picks (A on tilers, B, C; X1, VK bench's reference) and at 8 or 10 bits a channel.
// The one-subpass form (ONEPASS) is a conditional package A0 did not build: the builder refuses it.
//
// Nothing allocates per frame: the passes, their phases in order and the counters are made once; per-frame lists live
// in the passes' and the ranks' reused buffers.
#pragma once

#include "frame/Asked.hpp"
#include "frame/Chosen.hpp"
#include "frame/Counters.hpp"
#include "frame/FrameBlock.hpp"
#include "frame/FrameLayout.hpp"
#include "frame/Globals.hpp"
#include "frame/Pass.hpp"
#include "frame/PassRegistry.hpp"
#include "frame/Ranks.hpp"
#include "frame/RenderThreads.hpp"
#include "frame/Selectors.hpp"
#include "gpu/Frames.hpp"
#include "gpu/PipelineCache.hpp"
#include "style/CameraState.hpp"
#include "style/Palette.hpp"
#include "style/Theme.hpp"
#include "view/Camera.hpp"
#include "view/Ladder.hpp"
#include "view/ScreenLayers.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace atlas::scene {
class Cover;         // scene/Cover.hpp
class Heaps;         // scene/Heaps.hpp
struct House;        // scene/House.hpp
struct Outline;      // scene/House.hpp
class ItemTable;     // scene/ItemTable.hpp
struct ResidentPack; // scene/Packs.hpp
struct WorldFrame;   // scene/WorldTiles.hpp
struct ReliefFrame;  // scene/Relief.hpp
struct WorldName;    // scene/WorldNames.hpp
} // namespace atlas::scene

namespace atlas::labels {
struct LabelSet; // labels/ (K13): the app's label sprites for a frame (MapCore.labels, Appendix D)
class NameStore; // labels/Names.hpp: the world's names' sprites (MapCore.names, ENGINE.md step 5's step 9)
} // namespace atlas::labels

namespace atlas::markers {
class MarkerSet; // markers/Markers.hpp: the app's markers (MapCore.markers, ENGINE.md step 6)
} // namespace atlas::markers

namespace atlas::routes {
class RouteSet; // routes/Routes.hpp: the app's routes and areas (MapCore.routes, ENGINE.md step 6)
} // namespace atlas::routes

namespace atlas::frame {

struct GroundRuns;  // frame/GroundRuns.hpp
struct MarkerBoxes; // frame/MarkerBoxes.hpp

/// How the frame is drawn (D16's modes).
enum class Mode : std::uint8_t {
    structural, ///< the core's filters off (mat, grain, cloud shadows): the gates' primary mode until A4
    full,       ///< every effect on
};

/// Where the frame's ground lies (FrameState::ground_reach): set by the ground pass's update, which comes before the
/// passes that light the ground it drew (the relief), so that they light nothing beyond it, the sky least of all.
struct GroundReach {
    /// Whether ground lies everywhere the frame looks down at (the world drawn beyond the countries' cover, ENGINE.md
    /// step 5, its land and sea under everything): nothing to keep inside.
    bool everywhere = true;
    /// Otherwise the plate's half side, metres about the frame's origin (Ground's ground_r: the tiles' and the windows'
    /// ground lies on it); 0 where the frame draws no ground.
    double half_side = 0;
};

/// What one frame derives before it records: every pass reads it, none writes it.
struct FrameState {
    /// The frame's number (the renderer's) and time (seconds, the clock fades run on).
    std::uint64_t number = 0;
    double seconds = 0;
    /// The gesture camera as Kotlin wrote it for this vsync.
    style::CameraState camera{};
    /// The engine camera on the device: through the active pack's ladder (placed), else the camera state alone.
    std::optional<view::View> view;
    /// ViewLadder.place's camera settings for the frame (the active pack's region), when there is a ladder.
    std::optional<view::Placed> placed;
    /// The screen layers' numbers (ScreenLayers.of).
    std::optional<view::Layers> layers;
    /// The moment's theme block, the one the frame shows (the inputs' once every pass is ready for it), and the
    /// shaders' Theme of it.
    style::ThemeBlock theme{};
    /// The camera rests (the camera state's rest flag): the vertex stage snaps.
    bool rest = false;
    /// The screen fields are read where the ground lies (FrameOptions::grounded, outside engine mode).
    bool grounded = false;
    /// The frame takes the terrain's relief (FrameInputs::terrain, outside engine mode: the renders' own frames lie on
    /// flat ground): the scene walks its relief tiles, and the relief pass lights what they hold (`relief` below).
    bool terrain = false;
    Mode mode = Mode::structural;
    /// The block set 0 holds this frame.
    shaders::FrameBlock block{};
    /// The scene the frame draws (null: no tiles): the cover and the item table with their ranks and detail bands,
    /// and the geometry heaps its tiles lie in. Its tiles were built by passes of the same names in the same order as
    /// the frame's (FrameScene::pass_names), so each pass finds its own in a tile's PassTile at its own place
    /// (Pass::index); a scene built by other passes is not drawn.
    const scene::Cover* cover = nullptr;
    const scene::ItemTable* items = nullptr;
    scene::Heaps* heaps = nullptr;
    const Ranks* ranks = nullptr;
    const Selectors* selectors = nullptr;
    /// The ground's painter slots this frame, every pass's (Pass::ground_slots): slots 0 to this, before every item's.
    std::uint32_t ground_slots = 0;
    /// The frame drawn (the world's: view::Frames::current), the one its metres are in; none without a pack.
    std::optional<view::GroundFrame> ground_frame;
    /// The packs' own stage T (scene/Packs.hpp): what each pass kept of the active pack and of the coarser one (null
    /// until built, or without such a pack), and of each pack drawn beside them (the world's neighbours, in its order:
    /// null where not built yet).
    const scene::ResidentPack* active_pack = nullptr;
    const scene::ResidentPack* coarser_pack = nullptr;
    std::span<const scene::ResidentPack* const> neighbour_packs;
    /// What the frame draws of the world beyond the countries' tiles (ENGINE.md step 5; the world pass's), or null: up
    /// to 18 km from the target, and without the world's packs, nothing.
    const scene::WorldFrame* world = nullptr;
    /// What the frame lights of the terrain's relief (ENGINE.md part 6, terrain; scene/Relief.hpp; the relief pass's),
    /// or null: no terrain pack, the terrain switched off (FrameInputs::terrain), or engine mode, whose frames are the
    /// renders' flat ground. And whether the light takes the sky-view (FrameInputs::sky_view).
    const scene::ReliefFrame* relief = nullptr;
    bool sky_view = true;
    /// The user's palette (FrameInputs::palette; null: today's), which the passes that draw by it read.
    const style::PaletteBlock* palette = nullptr;
    /// The app's label sprites for this frame (FrameInputs::labels; null: none).
    const labels::LabelSet* labels = nullptr;
    /// The world's names' sprites (FrameInputs::names; null: the frame shows no names), and the names no tile holds.
    labels::NameStore* names = nullptr;
    std::span<const scene::WorldName> extra_names;
    /// The app's markers for this frame (FrameInputs::markers; null: none).
    const markers::MarkerSet* markers = nullptr;
    /// The app's routes and areas for this frame (FrameInputs::routes; null: none).
    const routes::RouteSet* routes = nullptr;
    /// The building the app asks about this frame (FrameInputs::asked), if any, where it asks about its walls' colour
    /// (not AskedBuilding::own_wall): the buildings pass draws the tile's own building as asked.
    std::optional<AskedBuilding> asked;
    /// The house the frame draws in that building's place (FrameInputs::house, while the cover draws the tile it was
    /// read from, at their true depth: not under the painter switch), and that tile's place; null: none, the tile's
    /// own building is drawn. The ranks leave the building's own items out while it is set (RankOptions::replaced).
    const scene::House* house = nullptr;
    shaders::TilePlace house_place{};
    /// The house's walls: their flat colour (0xRRGGBB: the answer's or the board's grey, or the colour its tile gives
    /// them where the app does not ask about it) and whether the board's hatch lies over them.
    std::uint32_t house_wall = 0;
    bool house_hatched = false;
    /// What the app has chosen this frame (FrameInputs::chosen; null: nothing): the buildings pass tints the buildings
    /// (passes/Light.cpp) and the chosen pass draws their rims and the ground shapes (passes/Chosen.hpp). And each
    /// chosen building's outline the cover draws this frame, with its tile's place.
    const Chosen* chosen = nullptr;
    struct ChosenOutline {
        const scene::Outline* outline = nullptr;
        shaders::TilePlace place{};
        std::uint32_t key = 0; ///< the app's key of its shape (ChosenBuilding::key)
        std::uint32_t rgb = 0;
        bool listed = false;
    };
    std::vector<ChosenOutline> chosen_outlines;
    /// The frame slot (0 or 1): set 0's slice and the passes' own per-frame buffers.
    std::uint32_t slot = 0;
    /// The text runs the passes lay on the ground this frame (the runways' designators) for the ground's text pass,
    /// which updates after them: emptied before the passes update (frame/GroundRuns.hpp).
    GroundRuns* ground_runs = nullptr;
    /// The boxes the markers take this frame, for the labels, which update after the markers: emptied before the
    /// passes update (frame/MarkerBoxes.hpp).
    MarkerBoxes* marker_boxes = nullptr;
    /// The shapes the chosen pass draws this frame and how far each spans, for the markers pass, which updates after it
    /// and leaves out the pins they stand for (frame/Chosen.hpp's pin_gives_way): emptied before the passes update.
    ChosenShown* chosen_shown = nullptr;
    /// Where the ground lies this frame, for the passes that light it, which update after the ground's: set back to
    /// everywhere before the passes update (GroundReach).
    GroundReach* ground_reach = nullptr;
    /// Where a pass tells the platform of the threads the frame's work runs on (FrameOptions::render_threads), or null.
    RenderThreads* render_threads = nullptr;
};

/// The builder's choices, made once.
struct FrameOptions {
    /// The overdraw mode (Counters.hpp): every scene pipeline replaced by its overdraw twin, the composite passing the
    /// counts through, nothing after it.
    bool overdraw = false;
    /// The frame's clear colour where nothing draws, encoded 0-1 (the ground plate draws over it, K9).
    std::array<float, 4> clear{0.92F, 0.90F, 0.86F, 1.0F};
    /// The composite's steps the frame lets run (composite.slang's COMPOSITE_ bits, of those its mode runs): every one
    /// by default; 0 stubs them all, and the composite passes the colours through.
    std::uint32_t steps = ~0U;
    /// The owner mode (the likeness harness's owner map): every scene pipeline replaced by its owner twin, which
    /// writes the painter slot it draws at (shaders/frame/owner.slang), the composite passing it through, nothing after
    /// it; drawn at one sample under the painter switch, the frame read back gives each pixel's latest slot in
    /// painter's order (owner_map).
    bool owners = false;
    /// The painter switch: what stands up draws in the renderer's painter's order (whole items by one point each, as
    /// the renders sort them) instead of at its true depth, to compare the two (painter.slang).
    bool painter = false;
    /// The app's Look settings' grain: off, the materials' grain (`mat`) leaves the fills (FRAME_NO_GRAIN), as the
    /// paper's grain leaves the composite where its step is off (MapFrame::set_screen clears both).
    bool grain = true;
    /// The threads prepare runs the passes' own prepare on, the calling one among them, at most one a pass: 0 for one a
    /// core (std::thread::hardware_concurrency), 1 for the calling thread alone, the passes one after another. Where it
    /// is more than one, a pass may make parts of its own beside the rest (PassContext::threads: the buildings'
    /// windows).
    std::uint32_t threads = 0;
    /// The screen fields read where the ground lies (the app's map: FrameState::grounded): the clouds' shadows
    /// (COMPOSITE_CLOUD_GROUND) and the water's ripple, each keeping its place while the map moves and scaling with the
    /// zoom, instead of at the screen's own pixels as the renders read them (the user, 28 October: "The clouds cast
    /// their shadows in their places again?", "The water ripples should scale in size when zooming in and out but still
    /// fixed to their positions"). Never in engine mode: the renders' own frames.
    bool grounded = false;
    /// The passes the frame records, a bit each in the registry's order (bit i is passes()[i]'s): every one by
    /// default. A tool measuring what each pass costs the GPU leaves one out at a time (tests/frame/
    /// pinch_audit_vk_test.cpp's ATLAS_PINCH_COST); a pass left out still selects and updates, and records nothing.
    std::uint64_t passes = ~std::uint64_t{0};
    /// Where the passes tell the platform of the threads the frame's work runs on, each time the ground makes its team
    /// (frame/RenderThreads.hpp: the render thread's hint session on Android); none by default.
    std::shared_ptr<RenderThreads> render_threads;
};

/// What the frame draws of the world (scene/World.hpp): asked once a frame, once the frame's view is known and before
/// the passes' selections, ranks and updates.
class FrameScene {
public:
    FrameScene() = default;
    FrameScene(const FrameScene&) = delete;
    FrameScene& operator=(const FrameScene&) = delete;
    FrameScene(FrameScene&&) = delete;
    FrameScene& operator=(FrameScene&&) = delete;
    virtual ~FrameScene() = default;

    /// The active pack's ladder for the camera (none: the camera alone frames the view).
    [[nodiscard]] virtual const view::Ladder* ladder(const style::CameraState& camera) = 0;
    /// The frame's world for its view: the cover, the residency's requests, the tiles taken and let go of, the items.
    virtual void update(const FrameState& state) = 0;
    [[nodiscard]] virtual const scene::Cover* cover() const noexcept = 0;
    [[nodiscard]] virtual const scene::ItemTable* items() const noexcept = 0;
    /// The geometry heaps (null: none); set 1 binds them through their provider (globals).
    [[nodiscard]] virtual scene::Heaps* heaps() noexcept = 0;
    /// The names of the passes whose stage T built the scene's tiles and packs, in their order (a tile's PassTile and
    /// a pack's PassPack at each pass's place); none when the scene does not say.
    [[nodiscard]] virtual std::span<const std::string_view> pass_names() const noexcept { return {}; }
    /// The frame drawn after update (view::Frames::current), or none.
    [[nodiscard]] virtual std::optional<view::GroundFrame> ground_frame() const noexcept { return std::nullopt; }
    /// The packs' stage T of the active pack and of the coarser one, once built (null otherwise), and of the packs
    /// drawn beside them (each null until built; valid until the next update).
    [[nodiscard]] virtual const scene::ResidentPack* active_pack() const noexcept { return nullptr; }
    [[nodiscard]] virtual const scene::ResidentPack* coarser_pack() const noexcept { return nullptr; }
    [[nodiscard]] virtual std::span<const scene::ResidentPack* const> neighbour_packs() const noexcept { return {}; }
    /// What the frame draws of the world beyond the countries' tiles after update (valid until the next), or null.
    [[nodiscard]] virtual const scene::WorldFrame* world_frame() const noexcept { return nullptr; }
    /// What the frame lights of the terrain's relief after update (valid until the next), or null.
    [[nodiscard]] virtual const scene::ReliefFrame* relief_frame() const noexcept { return nullptr; }
    /// The providers of set 1's globals that no pass owns (frame/Globals.hpp), asked in this order each frame after
    /// update: the geometry heaps', the sun's, those added to the world.
    [[nodiscard]] virtual std::span<GlobalProvider* const> globals() noexcept { return {}; }
};

/// The frame's inputs for the next frame (the render thread's, from Kotlin and the scene).
struct FrameInputs {
    style::CameraState camera{};
    style::ThemeBlock theme{};
    double seconds = 0;
    Mode mode = Mode::structural;
    /// The world (null: nothing but the clear and the composite).
    FrameScene* scene = nullptr;
    /// The app's label sprites (MapCore.labels; null: none), read by K13's labels pass.
    const labels::LabelSet* labels = nullptr;
    /// The world's names' sprites (labels/Names.hpp; null: the frame shows no names): the labels pass says there which
    /// names the frame shows without a sprite, and draws those the app has handed (MapCore.namesWanted, names). And
    /// names no tile holds, picked as a tile's are (a test's: MapCore.testNames).
    labels::NameStore* names = nullptr;
    std::span<const scene::WorldName> extra_names;
    /// The app's markers (MapCore.markers; null: none), read by the markers pass.
    const markers::MarkerSet* markers = nullptr;
    /// The app's routes and areas (MapCore.routes; null: none), read by the routes pass.
    const routes::RouteSet* routes = nullptr;
    /// The building the app asks about (MapCore.ask), if any: the ranks and the buildings pass draw it as asked.
    std::optional<AskedBuilding> asked;
    /// That building's house in the roof asked about (scene/House.hpp; null: none), drawn by the house's pass in the
    /// building's place.
    const scene::House* house = nullptr;
    /// What the app has chosen (MapCore.chosen; null: nothing), and the chosen buildings' outlines read from their
    /// tiles (scene/House.hpp's outline_of), drawn by the chosen pass where the cover draws their tiles.
    const Chosen* chosen = nullptr;
    std::span<const std::shared_ptr<const scene::Outline>> outlines;
    /// The user's palette (MapCore.palette; null: today's).
    const style::PaletteBlock* palette = nullptr;
    /// The terrain's relief (ENGINE.md part 6, terrain; MapCore.terrain): off by default, so a frame whose inputs do
    /// not ask for it is the frame before the relief (every check that holds to the renders' flat ground); the app's
    /// map asks for it (MapFrame). And whether its light takes the sky-view (the relief's hollows).
    bool terrain = false;
    bool sky_view = true;
};

/// The map's frame.
class FrameBuilder final : public gpu::Content {
public:
    /// A builder of `passes` (the registry's, make_passes, or a test's), on `device`, its pipelines through `cache`,
    /// each module and pipeline announced to `watch` (the crash guard; may be null) from the thread that makes it.
    [[nodiscard]] static gpu::Result<std::unique_ptr<FrameBuilder>>
    create(const gpu::Device& device, const gpu::PipelineCache& cache, std::vector<std::unique_ptr<Pass>> passes,
           FrameOptions options = {}, gpu::PipelineWatch* watch = nullptr);
    ~FrameBuilder() override;
    FrameBuilder(const FrameBuilder&) = delete;
    FrameBuilder& operator=(const FrameBuilder&) = delete;
    FrameBuilder(FrameBuilder&&) = delete;
    FrameBuilder& operator=(FrameBuilder&&) = delete;

    /// The next frame's inputs. The camera state must be read and checked (style::read_camera_state) and the theme
    /// block too (style::read_theme_block).
    void set_inputs(const FrameInputs& inputs) noexcept { inputs_ = inputs; }
    /// The frame loop's frame request, called once a pass's work ahead for a new moment is done (Pass::ready_for: from
    /// that pass's thread) and once a frame takes a moment the inputs have moved on from, so the frame that takes the
    /// next comes at rest too. Cheap and never blocking (the world's wake); none by default.
    void set_wake(std::function<void()> wake) { wake_ = std::move(wake); }
    /// The painter switch (FrameOptions::painter), from the next frame on.
    void set_painter(bool painter) noexcept { options_.painter = painter; }
    /// The composite's steps the frame lets run from now on (FrameOptions::steps).
    void set_steps(std::uint32_t steps) noexcept { options_.steps = steps; }
    /// The materials' grain (FrameOptions::grain), from the next frame on.
    void set_grain(bool grain) noexcept { options_.grain = grain; }
    /// The passes the frame records from the next frame on (FrameOptions::passes).
    void set_passes(std::uint64_t passes) noexcept { options_.passes = passes; }
    /// The rows of the resident tiles the frame does not draw ranked all the same from the next frame on, as before the
    /// ranks knew the tiles drawn (RankOptions::rank_undrawn): the pinch audit's measure of what the skip saves.
    void rank_undrawn(bool on) noexcept { rank_undrawn_ = on; }

    /// Every pass's prepare (Pass::prepare) for `pass` and `output`, on several threads at once (FrameOptions::threads,
    /// ENGINE.md gain 20): the first picture waits for the longest pass, not for their sum. On a failure the first
    /// pass to fail in the registry's order says why, and everything the passes made goes.
    [[nodiscard]] gpu::Result<void> prepare(const gpu::MainPass& pass, const gpu::Output& output) override;
    void release() override;
    void record(const gpu::FrameContext& frame) override;
    /// Every pass holds its targets apart (Pass::release_targets, prepare_targets).
    [[nodiscard]] bool resizes() const noexcept override { return true; }
    void release_targets() override;
    /// Every pass's prepare_targets for `pass` (resized) and `output`, in the registry's order, on the calling thread:
    /// they make images and framebuffers alone. On a failure the first pass to fail says why, and every pass lets go of
    /// what it holds (release), as on prepare's.
    [[nodiscard]] gpu::Result<void> prepare_targets(const gpu::MainPass& pass, const gpu::Output& output) override;

    /// The last frame's state and counts.
    [[nodiscard]] const FrameState& state() const noexcept { return state_; }
    [[nodiscard]] std::span<const PassCounters> counters() const noexcept { return counters_; }
    /// The last frame's counts over every pass.
    [[nodiscard]] Count total() const noexcept;
    /// CPU milliseconds of the last frame: stage F (camera, layers, cover, ranks, the passes' updates) and recording.
    [[nodiscard]] double stage_f_ms() const noexcept { return stage_f_ms_; }
    [[nodiscard]] double record_ms() const noexcept { return record_ms_; }
    /// The last frame's stage F part by part, in milliseconds (tests: where a frame's CPU goes): the scene's update,
    /// the globals, the ranks, and each pass's select and update together, in the registry's order.
    struct StageFParts {
        double scene_ms = 0;
        double globals_ms = 0;
        double ranks_ms = 0;
        std::vector<double> pass_ms;
    };
    [[nodiscard]] const StageFParts& stage_f_parts() const noexcept { return stage_f_parts_; }
    /// The passes, in the registry's order.
    [[nodiscard]] std::span<const std::unique_ptr<Pass>> passes() const noexcept { return passes_; }
    /// Whether a pass the frames record left a fade of its own under way in the last frame (Pass::fading: a label's,
    /// a canal name's): another frame is due at the same camera.
    [[nodiscard]] bool fading() const noexcept;
    /// The last frame's ranks (the rows it drew) and the kinds' names (tests: what a frame drew, kind by kind).
    [[nodiscard]] const Ranks& ranks() const noexcept { return ranks_; }
    [[nodiscard]] const Selectors& selectors() const noexcept { return selectors_; }
    [[nodiscard]] FrameLayout& layout() noexcept { return *layout_; }
    [[nodiscard]] const FrameOptions& options() const noexcept { return options_; }
    /// Milliseconds the driver spent making the pipelines the last prepare made (over every thread), and how many it
    /// made.
    [[nodiscard]] double pipelines_ms() const noexcept { return pipelines_ms_; }
    [[nodiscard]] std::uint32_t pipeline_count() const noexcept { return pipeline_count_; }
    /// Milliseconds the last prepare took from its call to its return, and the threads it ran the passes on.
    [[nodiscard]] double prepare_ms() const noexcept { return prepare_ms_; }
    [[nodiscard]] std::uint32_t prepare_threads() const noexcept { return prepare_threads_; }
    /// Whether it holds anything prepare made.
    [[nodiscard]] bool holds_prepared() const noexcept { return prepared_; }

    /// Derives the frame's state from the inputs, as record does before it records (also the twin's entry, which draws
    /// nothing): the view, the placed camera, the layers, the block. False when the camera state names no frame size.
    /// A frame drawn into an output shows a new moment once every pass is ready for it; the first frame, and one
    /// derived without an output (the twin's, which has no frames to keep even), show the inputs' at once.
    bool derive(std::uint64_t number, std::uint32_t slot, const gpu::Output* output);

    /// The twin of frame `number` (D16's L1): stage F as record runs it (the world's update, set 1's globals, the
    /// selections, ground slots, ranks and the passes' updates), then every pass's phases emitted in the frame's order
    /// into `out` (cleared first), under the frame's groups (twin::Stream::root, the SVG's clip to the frame;
    /// objects, the objects' shared group; ground, the ground's). It records nothing; `out` is left empty when the
    /// camera state names no frame size.
    void emit(twin::Stream& out, std::uint64_t number);

    /// The owner of painter slot `slot` in the last frame (its item's ItemSpec::owner): 0 for a ground slot, a slot no
    /// item holds, or no items.
    [[nodiscard]] std::uint64_t owner_of(std::uint32_t slot) const noexcept;
    /// The owner map of an owner-mode frame read back as 8-bit RGBA rows (`rgba`, 4 bytes a pixel) into `out`, a key
    /// per pixel (owner_of its slot; 0 where nothing drew).
    void owner_map(std::span<const std::uint8_t> rgba, std::span<std::uint64_t> out) const noexcept;

private:
    FrameBuilder(const gpu::Device& device, const gpu::PipelineCache& cache, FrameOptions options,
                 gpu::PipelineWatch* watch) noexcept;
    void record_slot(const gpu::FrameContext& frame, Slot slot);
    /// The moment the frame shows (derive's): the inputs' at once when `at_once` or for the first frame, else the one
    /// asked about once every pass is ready for it (Pass::ready_for). A moment asked about stays asked about until it
    /// is shown, though the inputs move on meanwhile, so a moment that changes every frame is still shown, one light
    /// ahead at a time.
    [[nodiscard]] const style::ThemeBlock& take_moment(bool at_once);
    /// Stage F after derive: the world's update, set 1's globals, the selections, ground slots, ranks, the updates.
    void stage_f();
    /// Whether passes named `names`, in that order, are the frame's own (true for none: the scene does not say); says
    /// so once when they are not.
    [[nodiscard]] bool built_by(std::span<const std::string_view> names);
    void write_ring(std::uint32_t slot);

    /// One phase of one pass, in the frame's order.
    struct Step {
        Slot slot;
        std::int32_t order;
        std::uint32_t pass;
        std::uint32_t phase;
    };

    const gpu::Device& device_;
    const gpu::PipelineCache& cache_;
    FrameOptions options_;
    gpu::PipelineWatch* watch_ = nullptr;
    std::unique_ptr<FrameLayout> layout_;
    std::vector<std::unique_ptr<Pass>> passes_;
    std::vector<Step> steps_; ///< every phase, sorted: slot, order, registry
    std::array<std::pair<std::uint32_t, std::uint32_t>, slot_count> slot_steps_{}; ///< each slot's [first, last)
    std::vector<PassCounters> counters_;
    /// The trace sections' names (gain 21): each pass's prepare, select and update, and each slot's recording.
    struct TraceNames {
        std::string prepare;
        std::string select;
        std::string update;
    };
    std::vector<TraceNames> trace_names_;
    std::array<std::string, slot_count> slot_trace_names_;
    Selectors selectors_;
    Ranks ranks_;
    std::vector<std::uint32_t> rank_tiles_; ///< the drawn tiles' handles, ascending (RankOptions::tiles)
    bool rank_undrawn_ = false;
    std::string configuration_;
    vk::raii::ShaderModule overdraw_module_{nullptr};
    vk::raii::ShaderModule owner_module_{nullptr};
    FrameInputs inputs_;
    std::optional<style::ThemeBlock> shown_; ///< the moment the frames show (FrameState::theme)
    std::optional<style::ThemeBlock> asked_; ///< the moment the passes are asked about (Pass::ready_for)
    std::function<void()> wake_;
    FrameState state_;
    std::unique_ptr<GroundRuns> ground_runs_;
    std::unique_ptr<MarkerBoxes> marker_boxes_;
    ChosenShown chosen_shown_;
    GroundReach ground_reach_;
    std::uint32_t quarter_turns_ = 0;
    std::uint32_t levels_ = 255;
    bool depth24_ = false;      ///< the main pass's depth is 24-bit fixed point (painter.slang's scale)
    std::uint32_t samples_ = 1; ///< the scene's samples a pixel (the frame block's info.w: the standing fades' dither)
    bool prepared_ = false;
    bool other_passes_said_ = false; ///< built_by said once that a scene's passes are not the frame's
    double stage_f_ms_ = 0;
    double record_ms_ = 0;
    StageFParts stage_f_parts_;
    double pipelines_ms_ = 0;
    std::uint32_t pipeline_count_ = 0;
    double prepare_ms_ = 0;
    std::uint32_t prepare_threads_ = 0;
};

} // namespace atlas::frame
