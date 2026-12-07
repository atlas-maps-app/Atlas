// The app's map in the core (plan-vector K11; D1, D3, D4): what the session draws in VK bench's stand-in's place while
// a map screen is on (standin/SessionMap.hpp). It holds the frame builder over the world (frame/FrameBuilder.hpp,
// scene/World.hpp), made on the session's device and made again after the device's loss; the packs the app lists
// (MapCore.packs: the render packs the APK carries, mapped where they lie in it, and those downloaded), kept across a
// loss and given to every world made; and the moment's theme (MapCore.moment, about once a minute).
//
// Per frame it takes the camera Kotlin wrote for the vsync: the pack the camera state names (pack_id: PackList's
// choice, the finest pack holding the target as the live map has always chosen it) is the pack the frame draws, and its
// profile's rules light it (the theme's TONE on for the regions' rules, off for the living map's, as the port's
// Regions.load and the living map's load set Amsterdam.TONE). A number it does not know leaves the choice to the world.
//
// After a frame it tells whether the picture was whole (the pack drawn, every tile the cover wants resident and drawn:
// the start's paper fades from one) and complete (whole, and every fade-in and the frame's blend done: the final
// picture) and whether more frames are due at the same camera (World::animating: a fade or the frame's blend under
// way); a tile published wakes the frame loop at rest (World::set_wake, the wake given here), and so does a new
// moment's light once lit ahead (FrameBuilder::set_wake: the frame that takes the moment), so the loop draws until the
// picture is final and then rests (D1: at rest the map draws nothing). Render thread only, but the world's clock and
// the wake, which its workers and the buildings' light call.
//
// Every world made holds the passes' own providers of set 1's globals (frame::Pass::providers, made with the map's
// resources: their fonts) and K17a's noise fields and byte tables (fx::FieldCache), kept under the app's cache.
#pragma once

#include "frame/FrameBuilder.hpp"
#include "labels/Names.hpp"
#include "labels/Sprites.hpp"
#include "markers/Markers.hpp"
#include "routes/Routes.hpp"
#include "scene/Pick.hpp"
#include "scene/World.hpp"
#include "standin/SessionMap.hpp"
#include "style/Palette.hpp"
#include "style/Theme.hpp"
#include "tiles/Store.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace atlas::fx {
class FieldCache; // fx/FieldCache.hpp
} // namespace atlas::fx

namespace atlas::frame {

/// One pack the app lists: its number (the camera state's pack_id), and where its bytes are: a file, or a range of an
/// open descriptor (an APK asset) that the map owns from then on and closes when the pack goes.
struct MapPack {
    std::uint64_t number = 0;
    tiles::PackRef ref;
};

/// What a map is made with besides its workers and its wake.
struct MapOptions {
    /// The app's cache folder: the noise fields are kept under cache_dir/fields (fx::FieldCache); empty: none kept,
    /// each world made makes them again.
    std::filesystem::path cache_dir;
    /// Where the passes' resources come from (their fonts: frame::files_under on a host, assets_of on Android); none
    /// by default.
    Resources resources;
    /// The hints of each world's tile workers (ENGINE.md gain 8: platform::WorkerSession on Android, made anew for
    /// each world, its workers' priority and their hint session); none by default.
    std::function<std::shared_ptr<scene::WorkerHints>()> worker_hints;
    /// Where the frame tells the platform of the threads its work runs on, the render thread and the ground's helpers
    /// (FrameOptions::render_threads: the render thread's hint session on Android); none by default.
    std::shared_ptr<RenderThreads> render_threads;
    /// The heaps' budget in bytes instead of the device's (scene::heap_budget): a test's, to compare budgets; 0 for the
    /// device's.
    std::uint64_t heaps_total = 0;
    /// How far the cover reaches at most, metres, instead of the world's (scene::WorldOptions::levels_far): a test's,
    /// to draw as before a frame cell's levels (12 km, the cover's reach until step 7); 0 for the world's.
    double levels_far = 0;
    /// How long a tile fades in, seconds, instead of the world's (scene::WorldOptions::fade_seconds): a test's, whose
    /// frames take seconds on lavapipe, to fade over as many of them as the phone's frames a fade spans; 0 for the
    /// world's.
    double fade_seconds = 0;
    /// The triangle governor's budget instead of the device's (scene::triangle_budget): a test's, to set the bias to
    /// work or to measure a view's triangles with none (a budget no view reaches); 0 for the device's.
    std::uint64_t triangle_budget = 0;
    /// The world's heap in bytes instead of the world's own (scene::WorldOptions::world_heap): a test's, to hold a
    /// view's world tiles in less room than they take; 0 for the world's.
    std::uint64_t world_heap = 0;
    /// The bytes that heap may grow to (scene::WorldOptions::world_heap_budget): a test's; 0 for none past it.
    std::uint64_t world_heap_budget = 0;
    /// The frame's clear colour instead of paper's (FrameOptions::clear): a test's, to tell where nothing draws.
    std::optional<std::array<float, 4>> clear;
};

/// The app's map.
class MapFrame final : public standin::SessionMap {
public:
    /// A map whose world builds tiles on `workers` threads (T8: 2-3 by core count); `wake` is called on a worker as
    /// each tile, a tile's sun bits or the noise fields are published (cheap and never blocking: the frame loop's frame
    /// request), for every world made.
    MapFrame(unsigned workers, std::function<void()> wake, MapOptions options = {});
    /// The session that draws it must have let go of it first (Session::map(nullptr), or the session's close).
    ~MapFrame() override;
    MapFrame(const MapFrame&) = delete;
    MapFrame& operator=(const MapFrame&) = delete;
    MapFrame(MapFrame&&) = delete;
    MapFrame& operator=(MapFrame&&) = delete;

    /// The packs the app lists from now on, replacing the last list: those gone leave the world (their descriptors
    /// closed), new and changed ones open in it (now if the world is made, else when it is), the same ones stay as
    /// they are, and one that does not open is not kept (the next listing tries it again). A line per pack listed:
    /// "<id> opened", "<id> listed" (no world yet), "<id> kept" or "<id>: <why not>".
    [[nodiscard]] std::string set_packs(std::vector<MapPack> packs);
    /// The moment's theme from now on (checked by style::read_theme_block).
    void set_theme(const style::ThemeBlock& theme) noexcept { theme_ = theme; }
    /// The user's palette from now on (checked by style::read_palette_block; today's look until one is handed over).
    void set_palette(const style::PaletteBlock& palette) noexcept {
        palette_ = palette;
        ++palette_revision_;
    }
    /// The user's palette, and how many times one was handed over (a pass redoes what it drew by it when that moves).
    [[nodiscard]] const style::PaletteBlock& palette() const noexcept { return palette_; }
    [[nodiscard]] std::uint64_t palette_revision() const noexcept { return palette_revision_; }
    /// The app's labels from now on (MapCore.labels; null: none), drawn by the labels pass.
    void set_labels(std::shared_ptr<const labels::LabelSet> labels) noexcept { labels_ = std::move(labels); }
    /// The world's names' sprites (labels/Names.hpp): what the frames want of the app, and what it hands back.
    [[nodiscard]] labels::NameStore& names() noexcept { return names_; }
    /// The map's clock at its last frame, seconds (the names' store's times are on it).
    [[nodiscard]] double seconds() const noexcept { return seconds_; }
    /// Names no tile holds, picked as a tile's are from now on (a test's; none: an empty list).
    void set_extra_names(std::vector<scene::WorldName> names) { extra_names_ = std::move(names); }
    /// The app's markers from now on (MapCore.markers; null: none), drawn by the markers pass.
    void set_markers(std::shared_ptr<const markers::MarkerSet> markers) noexcept { markers_ = std::move(markers); }
    /// The app's routes and areas from now on (MapCore.routes; null: none), drawn by the routes pass.
    void set_routes(std::shared_ptr<const routes::RouteSet> routes) noexcept { routes_ = std::move(routes); }
    /// The building the app asks about from now on (MapCore.ask; none: no question open), drawn as asked; asked about
    /// in a roof (AskedBuilding::roof), its house is read from the tile that draws it, now where one does and else as
    /// one comes (next).
    void set_asked(std::optional<AskedBuilding> asked);
    /// The house the frames draw in the asked building's place (null: none), for tests and logs.
    [[nodiscard]] const scene::House* house() const noexcept { return house_.get(); }
    /// The screen's haze, vignette and grain on or off from now on (the app's Look settings: FrameOptions::steps
    /// without their composite steps when off; the grain off takes the materials' grain off the fills too,
    /// FrameOptions::grain), kept for every frame builder made.
    void set_screen(bool haze, bool vignette, bool grain) noexcept;
    /// The kept walls' and near cells' shape records on (the default: as many as the frame slot's last frame kept) or
    /// off from now on, each kept primitive then decided at each point (passes::Buildings::most_shape_chunks(0)), for
    /// VK bench's comparison of the two at the map's far views (MapCore.shapeRecords); kept for every frame builder
    /// made. "" where the frames' buildings draw from records, else why they cannot, or not yet (no frame drawn since
    /// the frame builder or its output was made: what the device makes is known then).
    [[nodiscard]] std::string set_shape_records(bool on);
    /// The passes the frames record from now on (FrameOptions::passes: a tool's measure of each pass's GPU work), kept
    /// for every frame builder made.
    void set_passes(std::uint64_t passes) noexcept {
        passes_ = passes;
        if (builder_) builder_->set_passes(passes);
    }
    /// The passes the frames record from now on by their names in the registry (VK bench's configurations and its
    /// split of the GPU's time by pass: MapCore.passes): those named in `keep`, comma-separated, or every one for "".
    /// "" or why not (a name no registered pass has), the passes then as they were.
    [[nodiscard]] std::string set_passes_named(std::string_view keep);
    /// The last frame's counts by pass, a line each in the registry's order: `<name> <draws> <dispatches>
    /// <triangles>` (a pass left out records nothing, so counts none); "" before a frame builder is made.
    [[nodiscard]] std::string passes_line() const;
    /// The stage F of the frames drawn since the last call, part by part (FrameBuilder::stage_f_parts: the scene's
    /// update, the globals, the ranks, then each pass's select and update together in the registry's order, ms): the
    /// parts a frame first, then each frame's, oldest first; and from now on kept for the next call where `keep` (VK
    /// bench, around a measurement), else not kept at all (the app's map keeps none). At most 16,384 frames are kept;
    /// later ones go unkept until the next call. Any thread.
    [[nodiscard]] std::vector<double> take_stage_f(bool keep);
    /// The frames' ranks over the rows of the resident tiles not drawn too, or not (FrameBuilder::rank_undrawn: the
    /// pinch audit's measure), for the frame builder there is.
    void rank_undrawn(bool on) noexcept {
        if (builder_) builder_->rank_undrawn(on);
    }
    /// The terrain's relief on (the default) or off from now on (MapCore.terrain; FrameInputs::terrain), and whether
    /// its light takes the sky-view (on by default: a test's and a tool's switch).
    void set_terrain(bool on) noexcept { terrain_ = on; }
    void set_sky_view(bool on) noexcept { sky_view_ = on; }
    [[nodiscard]] bool terrain() const noexcept { return terrain_; }
    /// The terrain's rasters the map wants whose chunks are not on the phone, nearest first
    /// (scene::ReliefTiles::wants), the L9 tiles the relief's tiles lie in (blocks), and the registry ids of the
    /// sources of the relief the last frame drew, comma-separated (sources).
    [[nodiscard]] std::vector<scene::WorldWant> terrain_wants() const;
    [[nodiscard]] std::vector<tiles::TileKey> terrain_blocks() const;
    [[nodiscard]] std::string terrain_sources() const;
    /// The store's terrain pack whose SHA-256 is `identity`, or null.
    [[nodiscard]] std::shared_ptr<const tiles::StorePack> terrain_pack(const tiles::Sha256Digest& identity) const;
    /// Where the fling under way lands (scene::World::set_landing, ENGINE.md gain 26), or none; kept for a world made
    /// later.
    void set_landing(std::optional<scene::World::Landing> landing) noexcept {
        landing_ = landing;
        if (world_) world_->set_landing(landing);
    }

    /// Whether the last frame's picture was whole: every tile the view wants drawn by itself (the pack drawn, every
    /// tile the cover wants resident and drawn, its parts' top-ups taken; beyond the countries' reach every world tile
    /// in view), whatever still fades. The start's paper fades from it (loadfacts, 1 December 2026).
    [[nodiscard]] bool whole() const noexcept { return picture().whole; }
    /// Whether the last frame's picture was complete: whole, and no fade left (a world tile or a cover tile fading in,
    /// a part come back on, the frame's blend): the final picture at rest.
    [[nodiscard]] bool complete() const noexcept {
        const Picture p = picture();
        return p.whole && !p.fading;
    }
    /// What the last frame had at the camera's target (scene::World::at_target, loadfacts part 4): what it drew at the
    /// L14 place under it, what it wanted there and lacked, and the reach the place's depth falls in; unknown before a
    /// frame was made. The presented upcall carries it packed (scene::AtTarget::packed).
    [[nodiscard]] scene::AtTarget at_target() const noexcept {
        return made() ? world_->at_target() : scene::AtTarget{};
    }
    /// Whether the last frame left the picture mid-transition (a fade, the frame's blend, or a pass's own fade such as
    /// a label's or a canal name's: FrameBuilder::fading): another is due at the same camera, so none stops part-faded
    /// when the gesture ends on its first frame.
    [[nodiscard]] bool animating() const noexcept { return made() && (world_->animating() || builder_->fading()); }
    /// How long from now until a frame is due though nothing lands or moves (scene::World::due_at: a waiting pack
    /// switch's hold ends), seconds, at least 0; none where no such frame is to come. The frame loop's timer asks it.
    [[nodiscard]] std::optional<double> due_in() const noexcept;
    /// The pack the last frame drew ("" for none).
    [[nodiscard]] std::string_view drawn_pack() const noexcept;
    /// Its world's `vk tiles <n> resident <MB> build <ms>` line (Appendix C).
    [[nodiscard]] std::string tiles_line() const;
    /// The windows its world wants built, nearest first (scene::World::wanted_windows; none before it is made).
    [[nodiscard]] std::vector<tiles::TileKey> wanted_windows() const;
    /// The places in view its world draws from windows, nearest first (scene::World::windows_in_view).
    [[nodiscard]] std::vector<tiles::TileKey> windows_in_view() const;
    /// The frame cells' levels' tiles its world wants, in its order (scene::World::wanted_levels).
    [[nodiscard]] std::vector<tiles::TileKey> wanted_levels() const;
    /// The frame cells' levels' tiles its world draws or keeps in view (scene::World::levels_in_view).
    [[nodiscard]] std::vector<tiles::TileKey> levels_in_view() const;
    /// The world's cache of remote packs' heads and chunks (ENGINE.md step 6: the world's own LRU), for its world and
    /// every world made from now on; null: none, so a remote pack opens nowhere.
    void set_world_cache(std::shared_ptr<tiles::ExpandedCache> cache);
    /// The world's tiles whose chunks are not on the phone, nearest first (scene::WorldTiles::wants; none before the
    /// world draws).
    [[nodiscard]] std::vector<scene::WorldWant> world_wants() const;
    /// The world's blocks its cover reaches without an open pack, nearest first (scene::WorldTiles::blocks).
    [[nodiscard]] std::vector<tiles::TileKey> world_blocks() const;
    /// The open pack `id` of its world's store, or null.
    [[nodiscard]] std::shared_ptr<const tiles::StorePack> world_pack(std::string_view id) const;
    /// The building under the view's device point (`x`, `y`) as the last frame drew it (scene/Pick.hpp: the ray from
    /// the last frame's eye through that point, among the buildings of the packs its resident tiles came from), or
    /// none.
    [[nodiscard]] std::optional<scene::Picked> pick(double x, double y);
    /// What the view's device point (`x`, `y`) shows of the ground as the last frame drew it, from that frame's own
    /// decisions (passes::Ground::pick: the ray from its eye through that point), or none. A building or an item may
    /// stand before it: the app asks pick first.
    [[nodiscard]] std::optional<scene::PickedGround> pick_ground(double x, double y);
    /// The world, while made (tests).
    [[nodiscard]] scene::World* world() noexcept { return world_.get(); }
    /// The frame builder, while made (tests: the last frame's state).
    [[nodiscard]] const FrameBuilder* builder() const noexcept { return builder_.get(); }
#if defined(ATLAS_TESTS)
    /// A test's: the frame builder, while made, to plant a failure in its next frame (FrameLayout::fail_next_begin).
    [[nodiscard]] FrameBuilder* builder() noexcept { return builder_.get(); }
    /// A test's clock for the map (the world's: the cover's fades, the tiles' publication, the frames due): from the
    /// next frame on it stands at the frame before's time plus `step` a frame, beginning where the steady clock
    /// stands, so a fade spans as many frames as the test says however long lavapipe takes over them; for the rest of
    /// the map's life.
    void step_seconds(double step) noexcept;
#endif

    // standin::SessionMap
    [[nodiscard]] std::string make(const gpu::Device& device, const gpu::PipelineCache& cache,
                                   gpu::PipelineWatch* watch) override;
    [[nodiscard]] bool made() const noexcept override { return builder_ != nullptr; }
    void release(gpu::PipelineWatch* watch) noexcept override;
    [[nodiscard]] gpu::Content& content() noexcept override { return *builder_; }
    [[nodiscard]] bool ready() const noexcept override { return made() && theme_.has_value(); }
    void next(const style::CameraState& camera, double seconds) override;
    [[nodiscard]] standin::MapCounts counts() const noexcept override;
    void set_gpu_noise(bool on) noexcept override { gpu_noise_ = on; }
    [[nodiscard]] bool noise_due(const style::CameraState& camera) const override;
    bool make_noise(const style::CameraState& camera) override;
    /// The world's noise fields, while made (tests).
    [[nodiscard]] fx::FieldCache* fields() noexcept { return fields_; }

private:
    /// The last frame's picture: whether every tile the view wants is drawn (whole), and whether a fade still changes
    /// it (fading), as complete() and whole() read them, so the rule exists once.
    struct Picture {
        bool whole = false;
        bool fading = false;
    };
    [[nodiscard]] Picture picture() const noexcept;
    /// Seconds on the world's clock (its workers read it too).
    [[nodiscard]] double now() const noexcept;
    /// Opens `pack` in the world; "" or why not.
    [[nodiscard]] std::string open(const MapPack& pack);

    unsigned workers_;
    std::function<void()> wake_;
    MapOptions options_;
    std::shared_ptr<tiles::ExpandedCache> world_cache_; // set_world_cache
    std::chrono::steady_clock::time_point epoch_;
#if defined(ATLAS_TESTS)
    double test_step_ = 0;               // step_seconds': 0 while the steady clock runs
    std::atomic<double> test_now_{-1.0}; // the test's clock, seconds since epoch_ (read on the world's workers too)
#endif
    std::vector<MapPack> packs_;
    std::optional<style::ThemeBlock> theme_;
    style::PaletteBlock palette_{};
    std::uint64_t palette_revision_ = 0;
    std::shared_ptr<const labels::LabelSet> labels_;
    labels::NameStore names_;
    std::vector<scene::WorldName> extra_names_;
    double seconds_ = 0;
    std::shared_ptr<const markers::MarkerSet> markers_;
    std::shared_ptr<const routes::RouteSet> routes_;
    std::optional<AskedBuilding> asked_;
    /// The asked building's house in the roof asked about (scene/House.hpp), read from the tile that draws the
    /// building; the tile that said it draws none of it as itself (its key and pack: not read again for the same
    /// question); and when the tiles are next looked through for it (seconds_), while no frame draws it.
    std::shared_ptr<const scene::House> house_;
    std::optional<std::pair<tiles::TileKey, std::string>> house_refused_;
    double house_due_ = 0;
    /// Reads the asked building's house where a resident tile draws the building and the house kept is not that
    /// tile's.
    void read_house();
    bool gpu_noise_ = false;
    std::uint32_t steps_ = ~0U;
    bool grain_ = true;
    bool terrain_ = true;
    bool sky_view_ = true;
    std::uint64_t passes_ = ~std::uint64_t{0};
    bool shape_records_ = true;
    /// set_shape_records' choice on the frame builder's buildings pass: "" where it draws from records, else why not.
    [[nodiscard]] std::string apply_shape_records();
    std::optional<scene::World::Landing> landing_;
    std::uint64_t active_number_ = 0;
    std::string active_id_;
    /// take_stage_f's frames, kept by counts() (the session's call once a frame is drawn) while stage_f_keep_.
    mutable std::mutex stage_f_mutex_;
    mutable std::vector<double> stage_f_log_;
    mutable std::size_t stage_f_width_ = 0;
    bool stage_f_keep_ = false; // under stage_f_mutex_
    void keep_stage_f() const noexcept;
    std::unique_ptr<FrameBuilder> builder_;
    std::unique_ptr<scene::World> world_; // after the builder: it goes first (its workers run the builder's passes)
    fx::FieldCache* fields_ = nullptr;    // the world's noise fields (it holds them), while made
};

/// The theme `theme` with `profile`'s rules: TONE on for every profile but the living map's, and off wherever the
/// user's strength of it is 0 (the theme's tone_strength).
[[nodiscard]] style::ThemeBlock with_profile(style::ThemeBlock theme, tiles::Profile profile) noexcept;

/// The theme for `pack` drawn as the active pack: its profile's (with_profile), but the regions' light (TONE) for
/// every pack whose frame lies where the windows draw the renders' New looks (load::draws_new_looks: the
/// Netherlands), the windows, the bundled canal ring and the living Westerkerk alike, so the light does not change as
/// the camera leaves the Westerkerk for the windows around it or zooms out over the canal ring. The likeness's twin
/// takes the renders' own light from its theme (jni/TestTwin.cpp), not this.
[[nodiscard]] style::ThemeBlock with_pack(style::ThemeBlock theme, const tiles::StorePack& pack) noexcept;

} // namespace atlas::frame
