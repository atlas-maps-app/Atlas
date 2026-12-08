// The packs' own stage T (scene/Packs.hpp; frame::Pass::build_pack): when a pack becomes the one drawn, a thread of the
// world's runs every pass's build_pack over it once, reading its tiles, and publishes what each pass kept as the pack's
// ResidentPack; the frame's state carries it (FrameState::active_pack) from the frame that takes it on; a pack drawn
// again is not built again, a pack added to the store again is another pack, built again, and what was built of a pack
// goes with it from the store. A pass whose parts are all left out builds nothing of it, and is built onto it as one
// of its parts comes back (ENGINE.md's parts). On a synthetic render pack (tests/building/fixture.hpp's tile), so CI
// runs it. A frame cell's compositions as its windows join: one waiting is not built once a newer is asked for, and
// each is built with what its passes kept of the last one built (scene::PackBuild::before), through the world too; and
// every frame drawn meanwhile is handed the earlier composition's stage T, a cell composed again as the one drawn or as
// a neighbour the target then pans into; a pack added again whole under its id in another style none.
#include "base/pymath/PyMath.hpp"
#include "frame/FrameBuilder.hpp"
#include "gpu/PipelineCache.hpp"
#include "load/Window.hpp"
#include "scene/Packs.hpp"
#include "scene/World.hpp"
#include "tests/building/fixture.hpp"
#include "tests/gpu/gpu_fixture.hpp"
#include "tests/load/corner.hpp"
#include "tiles/Container.hpp"
#include "twin/Twin.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

using namespace atlas;

namespace {

/// What the pack probe keeps of a pack: its id, the tiles of its finest level it read and their features.
struct PackSeen {
    std::string id;
    std::uint32_t tiles = 0;
    std::uint64_t features = 0;
};

/// A pass whose pack-level stage T reads every tile of a pack's finest level once and keeps what it saw; of the camera
/// parts `parts` (every one when none is given: frame::Pass's).
class PackProbe final : public frame::Pass {
public:
    explicit PackProbe(std::uint64_t parts = ~std::uint64_t{0}) : parts_(parts) {}
    [[nodiscard]] std::string_view name() const noexcept override { return "pack probe"; }
    [[nodiscard]] std::uint64_t camera_parts() const noexcept override { return parts_; }
    [[nodiscard]] std::span<const frame::Phase> phases() const noexcept override { return {}; }
    [[nodiscard]] gpu::Result<void> prepare(const frame::PassContext& c) override {
        (void)c;
        return {};
    }
    void release() noexcept override {}
    void record(const frame::Recording& r, std::uint32_t phase) override {
        (void)r;
        (void)phase;
    }
    [[nodiscard]] gpu::Result<void> build_pack(scene::PackBuild& b) const override {
        auto seen = std::make_shared<PackSeen>();
        seen->id = b.pack().id;
        ATLAS_GPU_CHECK(b.tiles([&seen](const tiles::Tile& t, const tiles::ChunkRef& c) {
            (void)t;
            ++seen->tiles;
            seen->features += c.count;
        }));
        b.keep(std::shared_ptr<const PackSeen>(std::move(seen)), sizeof(PackSeen));
        builds.fetch_add(1);
        return {};
    }
    mutable std::atomic<int> builds{0};

private:
    std::uint64_t parts_;
};

/// A pass whose pack-level stage T notes each build (its pack, and what it was given of an earlier composition of the
/// pack's id), keeps what it saw as the pack probe does, and for a pack of id `hold`'s waits until let go: a pack
/// under way while others are asked for.
class GateProbe final : public frame::Pass {
public:
    struct Built {
        std::string id;
        const tiles::StorePack* pack = nullptr;
        const void* before = nullptr; ///< PackBuild::before's data, or null
        const void* kept = nullptr;
        std::uint32_t tiles = 0;
    };
    [[nodiscard]] std::string_view name() const noexcept override { return "gate probe"; }
    [[nodiscard]] std::span<const frame::Phase> phases() const noexcept override { return {}; }
    [[nodiscard]] gpu::Result<void> prepare(const frame::PassContext& c) override {
        (void)c;
        return {};
    }
    void release() noexcept override {}
    void record(const frame::Recording& r, std::uint32_t phase) override {
        (void)r;
        (void)phase;
    }
    [[nodiscard]] gpu::Result<void> build_pack(scene::PackBuild& b) const override {
        {
            std::unique_lock lock(mutex_);
            if (b.pack().id == held_) {
                entered_ = true;
                changed_.notify_all();
                changed_.wait(lock, [this] { return held_.empty(); });
            }
        }
        auto seen = std::make_shared<PackSeen>();
        seen->id = b.pack().id;
        ATLAS_GPU_CHECK(b.tiles([&seen](const tiles::Tile& t, const tiles::ChunkRef& c) {
            (void)t;
            ++seen->tiles;
            seen->features += c.count;
        }));
        const std::scoped_lock lock(mutex_);
        built_.push_back({.id = seen->id,
                          .pack = &b.pack(),
                          .before = b.before() != nullptr ? b.before()->cpu.get() : nullptr,
                          .kept = seen.get(),
                          .tiles = seen->tiles});
        b.keep(std::shared_ptr<const PackSeen>(std::move(seen)), sizeof(PackSeen));
        return {};
    }
    /// From now on a build of pack `id` waits for open().
    void hold(std::string id) {
        const std::scoped_lock lock(mutex_);
        held_ = std::move(id);
        entered_ = false;
    }
    /// Waits until a held build waits.
    void wait_entered() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return entered_; });
    }
    void open() {
        {
            const std::scoped_lock lock(mutex_);
            held_.clear();
        }
        changed_.notify_all();
    }
    [[nodiscard]] std::vector<Built> built() const {
        const std::scoped_lock lock(mutex_);
        return built_;
    }
    /// What a frame's stage F was handed of the pack drawn (FrameState::active_pack): what the probe kept of it.
    struct Handed {
        std::string id;
        std::uint32_t tiles = 0;
    };
    /// Its stage F: notes what the frame handed it of the pack drawn, as a pass drawing the pack's items reads it, or
    /// nothing.
    void update(const frame::FrameState& state) override {
        const PackSeen* seen = state.active_pack != nullptr && index() < state.active_pack->passes.size()
                                   ? state.active_pack->passes[index()].cpu_as<PackSeen>()
                                   : nullptr;
        const std::scoped_lock lock(mutex_);
        handed_.push_back(seen != nullptr ? std::optional(Handed{.id = seen->id, .tiles = seen->tiles}) : std::nullopt);
    }
    /// What each frame's stage F was handed, frame by frame.
    [[nodiscard]] std::vector<std::optional<Handed>> handed() const {
        const std::scoped_lock lock(mutex_);
        return handed_;
    }

private:
    mutable std::mutex mutex_;
    mutable std::condition_variable changed_;
    mutable std::string held_;
    mutable bool entered_ = false;
    mutable std::vector<Built> built_;
    std::vector<std::optional<Handed>> handed_;
};

/// The windows of frame cell L10 526/337 as the app builds them (load::build_window), each with a house `east` and
/// `north` metres of the cell's north-west corner, written under `folder`; their ids the app's.
class CellWindows {
public:
    explicit CellWindows(std::filesystem::path folder) : folder_(std::move(folder)) {
        at_.corner = tiles::TileKey(14, 526U << 4U, 337U << 4U);
        const std::array<std::int32_t, 4> box = tiles::tile_box(at_.corner);
        at_.lat0 = static_cast<double>(box[2]) / 1e7;
        at_.lon0 = static_cast<double>(box[1]) / 1e7;
        at_.kx = 111320.0 * pymath::cos(pymath::radians(at_.lat0));
        std::filesystem::create_directories(folder_);
    }
    /// Window (dx, dy) of the cell, its house at (`east`, `north`); empty where it was not built.
    [[nodiscard]] tiles::PackRef window(std::uint32_t dx, std::uint32_t dy, double east, double north) {
        return window_at(tiles::TileKey(14, at_.corner.x + dx, at_.corner.y + dy), east, north);
    }
    /// The window of place `k`, any L14 place (another cell's by the corner too), its house at (`east`, `north`) of
    /// the corner; empty where it was not built.
    [[nodiscard]] tiles::PackRef window_at(const tiles::TileKey& k, double east, double north) {
        const std::string json = std::format(R"({{"version":0.6,"elements":[{}]}})",
                                             test::made_building(way_, R"("building":"yes","building:levels":"4")",
                                                                 east, north - 30.0, east + 30.0, north, at_));
        const auto built = load::build_window(std::as_bytes(std::span(json.data(), json.size())), k, load::place_of(k));
        ATLAS_REQUIRE_OR_RETURN(tiles::PackRef{}, built.has_value(), built.error().what);
        const std::filesystem::path file = folder_ / std::format("{}-{}-{}.atlas", k.x, k.y, way_);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(built->pack.data()), // NOLINT: the pack's bytes as chars
                  static_cast<std::streamsize>(built->pack.size()));
        return {.id = "window/" + load::place_of(k).name, .kind = tiles::PackKind::window, .path = file.string()};
    }
    /// The point `east` and `north` metres of the corner: {lat, lon}.
    [[nodiscard]] std::array<double, 2> at(double east, double north) const noexcept { return at_.at(east, north); }
    /// The metres east and north of the corner of the point (`lat`, `lon`), as at() takes them.
    [[nodiscard]] std::array<double, 2> metres(double lat, double lon) const noexcept {
        return {(lon - at_.lon0) * at_.kx, (lat - at_.lat0) * 110540.0};
    }
    [[nodiscard]] static std::string cell() { return tiles::Store::cell_id(tiles::TileKey(10, 526, 337)); }

private:
    std::filesystem::path folder_;
    test::CornerWindows at_;
    std::int64_t way_ = 1;
};

/// The store's pack of id `id`, or null.
[[nodiscard]] std::shared_ptr<const tiles::StorePack> pack_of(const tiles::Store& store, std::string_view id) {
    for (const std::shared_ptr<const tiles::StorePack>& p : store.packs()) {
        if (p->id == id) return p;
    }
    return nullptr;
}

/// A camera over the synthetic tile's buildings, at rest, on a 1080 × 2400 px frame.
[[nodiscard]] style::CameraState over_the_tile() {
    style::CameraState c{};
    c.version = style::camera_state_version;
    c.latitude = 52.37422;
    c.longitude = 4.88486;
    c.bearing = 20.0;
    c.pitch = 50.0;
    c.distance = 260.0;
    c.density = 1080.0 / 412.0;
    c.width_px = 1080;
    c.height_px = 2400;
    c.width_dp = 412;
    c.height_dp = 916;
    c.principal_x = 206.0;
    c.principal_y = 440.0;
    c.flags = style::camera_flag::rest;
    return c;
}

} // namespace

TEST_CASE("a pack's own stage T: built once when it is drawn, published to the frame, built again when added again, "
          "and let go of with it") {
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    auto owned = std::make_unique<PackProbe>();
    const PackProbe* probe = owned.get();
    passes.push_back(std::move(owned));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    frame::FrameBuilder& fb = **builder;
    CHECK(fb.passes()[0]->index() == 0);
    std::atomic<double> now{0}; // the world's clock, read on its workers' threads too
    std::atomic<int> wakes{0};  // before the world: its threads call the wake until it is gone
    auto world =
        scene::World::create(*session->device, fb.passes(), {.workers = 2, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    w.set_wake([&wakes] { wakes.fetch_add(1); });
    const std::string path =
        test::building::write_pack(test::building::tile(), test::building::tile_features, "packs-test");
    const auto add = [&w, &path] {
        auto added = w.store().add({.id = "synthetic", .kind = tiles::PackKind::bundled, .path = path});
        ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    };
    add();
    fb.set_inputs({.camera = over_the_tile(), .scene = &w});
    // The frames until the pack is drawn and its stage T arrives: the first asks, the thread builds, a later one takes.
    const auto frames = [&](std::uint64_t first, std::uint64_t last) {
        for (std::uint64_t n = first; n <= last; ++n) {
            now = static_cast<double>(n) * 0.016;
            ATLAS_REQUIRE(fb.derive(n, 0, nullptr));
            w.update(fb.state());
            w.residency().wait_idle();
            w.pack_stage().wait_idle();
        }
    };
    frames(1, 4);
    ATLAS_REQUIRE(w.active() != nullptr, "the synthetic pack holds the camera's target");
    const scene::ResidentPack* built = w.active_pack();
    ATLAS_REQUIRE(built != nullptr, "the pack's stage T was published and taken");
    CHECK(built->id == "synthetic");
    CHECK(built->source.get() == w.active());
    REQUIRE(built->passes.size() == 1);
    const auto* seen = built->passes[0].cpu_as<PackSeen>();
    ATLAS_REQUIRE(seen != nullptr, "the probe kept what it saw of the pack");
    CHECK(seen->id == "synthetic");
    CHECK(seen->tiles == 1);
    CHECK(seen->features == test::building::tile_features);
    CHECK(built->passes[0].cpu_bytes == sizeof(PackSeen));
    CHECK(built->build_ms >= 0.0);
    CHECK(probe->builds.load() == 1);
    CHECK(wakes.load() >= 1); // its publication woke the frame loop
    MESSAGE("the synthetic pack's stage T: " << seen->tiles << " tile, " << seen->features << " features, in "
                                             << built->build_ms << " ms");

    // The frame builder's own stage F hands it to the passes (FrameState::active_pack), as it records or emits a frame.
    const std::weak_ptr<const void> kept = built->passes[0].cpu;
    twin::Stream stream;
    fb.emit(stream, 5);
    CHECK(fb.state().active_pack == built);
    CHECK(fb.state().coarser_pack == nullptr);
    // More frames of the same pack: built once.
    frames(6, 12);
    CHECK(probe->builds.load() == 1);
    CHECK(w.active_pack() == built);

    // The pack added again is another pack: the old one's stage T goes, the new one is built.
    CHECK(w.store().remove("synthetic"));
    add();
    frames(13, 20);
    CHECK(probe->builds.load() == 2);
    const scene::ResidentPack* again = w.active_pack();
    ATLAS_REQUIRE(again != nullptr);
    CHECK(again->source.get() == w.active());
    CHECK(kept.expired()); // the first pack's data went with it

    // Gone from the store: nothing of it is kept.
    const std::weak_ptr<const void> kept_again = again->passes[0].cpu;
    CHECK(w.store().remove("synthetic"));
    frames(21, 24);
    CHECK(w.active() == nullptr);
    CHECK(w.active_pack() == nullptr);
    CHECK(kept_again.expired());
    for (const std::string& m : session->take_messages()) CHECK_MESSAGE(false, m);
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

TEST_CASE("a pack's own stage T builds no pass whose parts are all left out, and builds it onto the pack as one of its "
          "parts comes back, the others' as they were (ENGINE.md's parts)") {
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    // the probe of every part, then one of the names on the ground's alone (the canal names' pass, GroundText's)
    std::vector<std::unique_ptr<frame::Pass>> passes;
    auto every = std::make_unique<PackProbe>();
    auto names = std::make_unique<PackProbe>(style::camera_part::ground_text);
    const PackProbe* all = every.get();
    const PackProbe* text = names.get();
    passes.push_back(std::move(every));
    passes.push_back(std::move(names));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    frame::FrameBuilder& fb = **builder;
    std::atomic<double> now{0};
    auto world =
        scene::World::create(*session->device, fb.passes(),
                             {.workers = 2, .sun = {.enabled = false}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    const std::string path =
        test::building::write_pack(test::building::tile(), test::building::tile_features, "packs-parts-test");
    auto added = w.store().add({.id = "synthetic", .kind = tiles::PackKind::bundled, .path = path});
    ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    style::CameraState camera = over_the_tile();
    std::uint64_t n = 0;
    const auto frames = [&](std::uint64_t parts, int count) {
        camera.parts = parts;
        fb.set_inputs({.camera = camera, .scene = &w});
        for (int k = 0; k < count; ++k) {
            ++n;
            now = static_cast<double>(n) * 0.016;
            ATLAS_REQUIRE(fb.derive(n, 0, nullptr));
            w.update(fb.state());
            w.residency().wait_idle();
            w.pack_stage().wait_idle();
        }
    };
    // The names left out: the pack's stage T is the first probe's alone, the second's never run.
    frames(style::camera_part::ground_text, 4);
    const scene::ResidentPack* built = w.active_pack();
    ATLAS_REQUIRE(built != nullptr, "the pack's stage T was published and taken");
    REQUIRE(built->passes.size() == 2);
    CHECK(built->built == 0b01U);
    CHECK(all->builds.load() == 1);
    CHECK(text->builds.load() == 0);
    CHECK(built->passes[0].cpu_as<PackSeen>() != nullptr);
    CHECK(built->passes[1].cpu == nullptr);
    CHECK(built->passes[1].cpu_bytes == 0);
    const std::shared_ptr<const void> first = built->passes[0].cpu;
    // Drawn again: the second probe is built onto the pack alone, and published with the first's data as it was (the
    // same object, not built again) in the pack's one ResidentPack.
    frames(0, 4);
    const scene::ResidentPack* joined = w.active_pack();
    ATLAS_REQUIRE(joined != nullptr);
    CHECK(joined->built == 0b11U);
    CHECK(all->builds.load() == 1);
    CHECK(text->builds.load() == 1);
    CHECK(joined->passes[0].cpu == first);
    const auto* seen = joined->passes[1].cpu_as<PackSeen>();
    ATLAS_REQUIRE(seen != nullptr, "the names' probe kept what it saw of the pack");
    CHECK(seen->id == "synthetic");
    CHECK(seen->tiles == 1);
    CHECK(seen->features == test::building::tile_features);
    CHECK(joined->source.get() == w.active());
    // the frame builder's own stage F hands the joined pack to the passes, as it emits a frame
    twin::Stream stream;
    fb.emit(stream, ++n);
    CHECK(fb.state().active_pack == joined);
    // Left out and drawn again: nothing is built again; what was built stays while the pack does.
    frames(style::camera_part::ground_text, 3);
    frames(0, 3);
    CHECK(all->builds.load() == 1);
    CHECK(text->builds.load() == 1);
    CHECK(w.active_pack() == joined);
    for (const std::string& m : session->take_messages()) CHECK_MESSAGE(false, m);
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

TEST_CASE("the packs' stage builds a frame cell's newest composition alone: one waiting goes as a newer is asked for, "
          "its earlier build handed on, and one waiting as another is under way takes what that one built") {
    std::vector<std::unique_ptr<frame::Pass>> passes;
    auto owned = std::make_unique<GateProbe>();
    GateProbe& probe = *owned;
    passes.push_back(std::move(owned));
    tiles::Store store;
    const std::string path =
        test::building::write_pack(test::building::tile(), test::building::tile_features, "packs-burst-test");
    ATLAS_REQUIRE(store.add({.id = "synthetic", .kind = tiles::PackKind::bundled, .path = path}).has_value());
    CellWindows cell(std::filesystem::path(ATLAS_TEST_SCRATCH) / "packs-burst");
    const std::array<tiles::PackRef, 6> windows{cell.window(0, 0, 300, -300),  cell.window(1, 0, 1790, -300),
                                                cell.window(0, 1, 300, -1790), cell.window(1, 1, 1790, -1790),
                                                cell.window(2, 0, 3280, -300), cell.window(2, 1, 3280, -1790)};
    for (const tiles::PackRef& r : windows) ATLAS_REQUIRE(!r.path.empty());
    scene::PackStage stage(store, passes);
    std::vector<std::shared_ptr<const scene::ResidentPack>> published;
    const auto join = [&](const tiles::PackRef& r) {
        const auto added = store.add(r);
        ATLAS_REQUIRE_OR_RETURN(std::shared_ptr<const tiles::StorePack>{}, added.has_value(),
                                tiles::describe(added.error()));
        return pack_of(store, CellWindows::cell());
    };
    // The cell of one window, built.
    const auto first = join(windows[0]);
    ATLAS_REQUIRE(first != nullptr);
    stage.want(first);
    stage.wait_idle();
    stage.take(published);
    ATLAS_REQUIRE(published.size() == 1);
    const std::shared_ptr<const scene::ResidentPack> built = published[0];
    published.clear();

    // While the stage builds another pack, three more windows join, each composition asked for as the world asks: the
    // first with the cell's build before (the world's), the others with none (the world let it go with its source).
    // The newest alone is built, given that build.
    probe.hold("synthetic");
    stage.want(pack_of(store, "synthetic"));
    probe.wait_entered();
    const auto second = join(windows[1]);
    stage.want(second, ~std::uint64_t{0}, built);
    const auto third = join(windows[2]);
    stage.want(third);
    const auto fourth = join(windows[3]);
    stage.want(fourth);
    CHECK(stage.dropped() == 2);
    probe.open();
    stage.wait_idle();
    stage.take(published);
    ATLAS_REQUIRE(published.size() == 2);
    CHECK(published[0]->id == "synthetic");
    CHECK(published[1]->source == fourth);
    std::vector<GateProbe::Built> seen = probe.built();
    ATLAS_REQUIRE(seen.size() == 3);
    CHECK(seen[0].before == nullptr);
    CHECK(seen[2].pack == fourth.get());
    CHECK(seen[2].before == built->passes[0].cpu.get());
    CHECK(seen[2].tiles == 4);
    const std::shared_ptr<const scene::ResidentPack> newest = published[1];
    published.clear();

    // A composition under way when a newer is asked for is built, and the newer, waiting, takes what it built.
    probe.hold(CellWindows::cell());
    const auto fifth = join(windows[4]);
    stage.want(fifth, ~std::uint64_t{0}, newest);
    probe.wait_entered();
    const auto sixth = join(windows[5]);
    stage.want(sixth);
    probe.open();
    stage.wait_idle();
    stage.take(published);
    ATLAS_REQUIRE(published.size() == 2);
    CHECK(published[0]->source == fifth);
    CHECK(published[1]->source == sixth);
    seen = probe.built();
    ATLAS_REQUIRE(seen.size() == 5);
    CHECK(seen[3].before == newest->passes[0].cpu.get());
    CHECK(seen[4].before == published[0]->passes[0].cpu.get());
    CHECK(seen[4].tiles == 6);
    CHECK(stage.dropped() == 2);
    stage.stop();
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

TEST_CASE("the world asks for a frame cell's newer composition with what its passes kept of the one drawn before") {
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    auto owned = std::make_unique<GateProbe>();
    const GateProbe& probe = *owned;
    passes.push_back(std::move(owned));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    frame::FrameBuilder& fb = **builder;
    std::atomic<double> now{0};
    auto world =
        scene::World::create(*session->device, fb.passes(),
                             {.workers = 2, .sun = {.enabled = false}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    CellWindows cell(std::filesystem::path(ATLAS_TEST_SCRATCH) / "packs-world-cell");
    const tiles::PackRef a = cell.window(0, 0, 300, -300);
    const tiles::PackRef b = cell.window(1, 0, 1790, -300);
    ATLAS_REQUIRE(!a.path.empty() && !b.path.empty());
    ATLAS_REQUIRE(w.store().add(a).has_value());
    // over the first window's house
    style::CameraState camera = over_the_tile();
    const std::array<double, 2> house = cell.at(315, -315);
    camera.latitude = house[0];
    camera.longitude = house[1];
    fb.set_inputs({.camera = camera, .scene = &w});
    std::uint64_t n = 0;
    const auto frames = [&](int count) {
        for (int k = 0; k < count; ++k) {
            ++n;
            now = static_cast<double>(n) * 0.016;
            ATLAS_REQUIRE(fb.derive(n, 0, nullptr));
            w.update(fb.state());
            w.residency().wait_idle();
            w.pack_stage().wait_idle();
        }
    };
    frames(5);
    ATLAS_REQUIRE(w.active_pack() != nullptr, "the cell's stage T was published and taken");
    CHECK(w.active_pack()->id == CellWindows::cell());
    const std::shared_ptr<const void> kept = w.active_pack()->passes[0].cpu;
    ATLAS_REQUIRE(kept != nullptr);
    // the second window joins: the cell composed again, built with what the first composition's build kept
    ATLAS_REQUIRE(w.store().add(b).has_value());
    frames(6);
    const scene::ResidentPack* again = w.active_pack();
    ATLAS_REQUIRE(again != nullptr);
    CHECK(again->source.get() == w.active());
    CHECK(again->passes[0].cpu != kept);
    const std::vector<GateProbe::Built> seen = probe.built();
    ATLAS_REQUIRE(seen.size() == 2);
    CHECK(seen[0].before == nullptr);
    CHECK(seen[1].before == kept.get());
    CHECK(seen[1].tiles == 2);
    for (const std::string& m : session->take_messages()) CHECK_MESSAGE(false, m);
}

TEST_CASE("a frame cell composed again under its id is drawn with a stage T on every frame: the earlier composition's "
          "until its own is in (the whole map flashed as an area's windows landed, the user, 7 Dec)") {
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    auto owned = std::make_unique<GateProbe>();
    GateProbe& probe = *owned;
    passes.push_back(std::move(owned));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    frame::FrameBuilder& fb = **builder;
    std::atomic<double> now{0};
    auto world =
        scene::World::create(*session->device, fb.passes(),
                             {.workers = 2, .sun = {.enabled = false}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    // a build held when a check ends the case early is let go of before the world joins its threads
    const std::unique_ptr<GateProbe, void (*)(GateProbe*)> opened(&probe, [](GateProbe* p) { p->open(); });
    CellWindows cell(std::filesystem::path(ATLAS_TEST_SCRATCH) / "packs-again-cell");
    const tiles::PackRef a = cell.window(0, 0, 300, -300);
    const tiles::PackRef b = cell.window(1, 0, 1790, -300);
    ATLAS_REQUIRE(!a.path.empty() && !b.path.empty());
    ATLAS_REQUIRE(w.store().add(a).has_value());
    // over the first window's house
    style::CameraState camera = over_the_tile();
    const std::array<double, 2> house = cell.at(315, -315);
    camera.latitude = house[0];
    camera.longitude = house[1];
    fb.set_inputs({.camera = camera, .scene = &w});
    // a frame as the loop draws it: derived, the world updated, every pass's stage F (FrameBuilder::emit)
    twin::Stream stream;
    std::uint64_t n = 0;
    const auto frame = [&] {
        const std::size_t before = probe.handed().size();
        ++n;
        now = static_cast<double>(n) * 0.016;
        fb.emit(stream, n);
        ATLAS_REQUIRE(probe.handed().size() == before + 1, "the frame was derived and its stage F ran");
        w.residency().wait_idle();
    };
    // the cell of one window drawn, its stage T in and its tiles faded in
    for (int k = 0; k < 200 && (k < 5 || w.animating()); ++k) {
        frame();
        w.pack_stage().wait_idle();
    }
    ATLAS_REQUIRE(w.active() != nullptr && w.active()->id == CellWindows::cell());
    ATLAS_REQUIRE(w.active_pack() != nullptr, "the cell's stage T was published and taken");
    const std::weak_ptr<const void> earlier = w.active_pack()->passes[0].cpu;
    // The second window joins: the cell composed again under its id, its build held through the frames that follow.
    probe.hold(CellWindows::cell());
    ATLAS_REQUIRE(w.store().add(b).has_value());
    const std::size_t joined = probe.handed().size();
    for (int k = 0; k < 6; ++k) frame();
    // its build asked for, and waiting; the newest composition drawn from the first of them
    probe.wait_entered();
    CHECK(w.active() == pack_of(w.store(), CellWindows::cell()).get());
    probe.open();
    w.pack_stage().wait_idle();
    for (int k = 0; k < 3; ++k) {
        frame();
        w.pack_stage().wait_idle();
    }
    // Every frame since was handed the cell's stage T: the earlier composition's (one window's tile) while its own was
    // held, then its own (two).
    const std::vector<std::optional<GateProbe::Handed>> handed = probe.handed();
    std::size_t bare = 0;
    std::optional<std::size_t> first;
    for (std::size_t i = joined; i < handed.size(); ++i) {
        if (handed[i]) continue;
        ++bare;
        if (!first) first = i - joined + 1;
    }
    MESSAGE(std::format("{} of the {} frames drawn after the second window joined had no stage T of the cell{}", bare,
                        handed.size() - joined, first ? std::format(", the first the {}th", *first) : ""));
    CHECK(bare == 0);
    for (std::size_t i = joined; i < joined + 6 && i < handed.size(); ++i) {
        const std::optional<GateProbe::Handed>& h = handed[i];
        if (!h) continue;
        CHECK(h->id == CellWindows::cell());
        CHECK(h->tiles == 1);
    }
    ATLAS_REQUIRE(handed.back().has_value());
    CHECK(handed.back()->tiles == 2);
    const scene::ResidentPack* again = w.active_pack();
    ATLAS_REQUIRE(again != nullptr);
    CHECK(again->source.get() == w.active());
    CHECK(earlier.expired()); // the earlier composition's went as its successor's came in
    for (const std::string& m : session->take_messages()) CHECK_MESSAGE(false, m);
}

TEST_CASE("a frame cell composed again beside the one drawn keeps its stage T for it: a pan into it draws the earlier "
          "composition's until its own is in (the trace's second path, 7 Dec)") {
    // Four cells' windows about their corner (tests/load/corner.hpp), the target a metre inside the south-east one,
    // its window named as the app names the window under the target (MapFrame); the north-east cell beside it.
    const auto made = test::corner_windows(std::filesystem::path(ATLAS_TEST_SCRATCH) / "packs-again-corner");
    ATLAS_REQUIRE(made.has_value(), made.error());
    const test::CornerWindows& m = *made;
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    auto owned = std::make_unique<GateProbe>();
    GateProbe& probe = *owned;
    passes.push_back(std::move(owned));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    frame::FrameBuilder& fb = **builder;
    std::atomic<double> now{0};
    auto world =
        scene::World::create(*session->device, fb.passes(),
                             {.workers = 2, .sun = {.enabled = false}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    const std::unique_ptr<GateProbe, void (*)(GateProbe*)> opened(&probe, [](GateProbe* p) { p->open(); });
    for (const auto& [name, file] : m.windows) {
        const auto joined = w.store().add({.id = name, .kind = tiles::PackKind::window, .path = file.string()});
        ATLAS_REQUIRE(joined.has_value(), tiles::describe(joined.error()));
    }
    style::CameraState camera = over_the_tile();
    camera.latitude = m.lat0 - (1.0 / 110540.0);
    camera.longitude = m.lon0 + (1.0 / m.kx);
    fb.set_inputs({.camera = camera, .scene = &w});
    w.set_active(m.windows.back().first);
    twin::Stream stream;
    std::uint64_t n = 0;
    const auto frame = [&] {
        const std::size_t before = probe.handed().size();
        ++n;
        now = static_cast<double>(n) * 0.016;
        fb.emit(stream, n);
        ATLAS_REQUIRE(probe.handed().size() == before + 1, "the frame was derived and its stage F ran");
        w.residency().wait_idle();
    };
    for (int k = 0; k < 200 && (k < 5 || w.animating()); ++k) {
        frame();
        w.pack_stage().wait_idle();
    }
    ATLAS_REQUIRE(w.active() != nullptr && w.active()->id == m.cells.back());
    const auto beside = [&w](const std::string& id) -> const scene::ResidentPack* {
        for (const scene::ResidentPack* p : w.neighbour_packs()) {
            if (p != nullptr && p->id == id) return p;
        }
        return nullptr;
    };
    ATLAS_REQUIRE(beside(m.cells[1]) != nullptr, "the north-east cell's stage T, built as the drawn one's neighbour");
    // A second window joins the north-east cell, 1.8 km east and 0.3 km north of the corner: the cell composed again
    // under its id, its build held.
    probe.hold(m.cells[1]);
    CellWindows more(std::filesystem::path(ATLAS_TEST_SCRATCH) / "packs-again-corner-more");
    const tiles::PackRef second = more.window_at(tiles::TileKey(14, m.corner.x + 1, m.corner.y - 1), 1790, 300);
    ATLAS_REQUIRE(!second.path.empty());
    ATLAS_REQUIRE(w.store().add(second).has_value());
    for (int k = 0; k < 3; ++k) frame();
    probe.wait_entered(); // asked for as the neighbour's, and waiting
    // The pan: the target 60 m into the north-east window, named, so that cell's windows are the pack drawn.
    camera.latitude = m.lat0 + (60.0 / 110540.0);
    camera.longitude = m.lon0 + (60.0 / m.kx);
    fb.set_inputs({.camera = camera, .scene = &w});
    w.set_active(m.windows[1].first);
    const std::size_t panned = probe.handed().size();
    for (int k = 0; k < 6; ++k) frame();
    ATLAS_REQUIRE(w.active() != nullptr);
    CHECK(w.active()->id == m.cells[1]);
    probe.open();
    w.pack_stage().wait_idle();
    for (int k = 0; k < 3; ++k) {
        frame();
        w.pack_stage().wait_idle();
    }
    // Every frame since the pan was handed a stage T: the north-east cell's earlier composition's (its one window's
    // tile) from the frame it is drawn while its own was held, then its own (two).
    const std::vector<std::optional<GateProbe::Handed>> handed = probe.handed();
    std::size_t bare = 0;
    std::optional<std::size_t> first;
    for (std::size_t i = panned; i < handed.size(); ++i) {
        if (handed[i]) continue;
        ++bare;
        if (!first) first = i - panned + 1;
    }
    MESSAGE(std::format("{} of the {} frames drawn after the pan had no stage T of the pack drawn{}", bare,
                        handed.size() - panned, first ? std::format(", the first the {}th", *first) : ""));
    CHECK(bare == 0);
    for (std::size_t i = panned; i < panned + 6 && i < handed.size(); ++i) {
        const std::optional<GateProbe::Handed>& h = handed[i];
        if (!h || h->id != m.cells[1]) continue;
        CHECK(h->tiles == 1);
    }
    ATLAS_REQUIRE(handed.back().has_value());
    CHECK(handed.back()->id == m.cells[1]);
    CHECK(handed.back()->tiles == 2);
    for (const std::string& msg : session->take_messages()) CHECK_MESSAGE(false, msg);
}

TEST_CASE("a frame cell composed again stays the pack drawn where another pack holds the target too: no switch to the "
          "other, nor to its frame (the trace's second path, 7 Dec)") {
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    auto owned = std::make_unique<GateProbe>();
    GateProbe& probe = *owned;
    passes.push_back(std::move(owned));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    frame::FrameBuilder& fb = **builder;
    std::atomic<double> now{0};
    auto world =
        scene::World::create(*session->device, fb.passes(),
                             {.workers = 2, .sun = {.enabled = false}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    const std::unique_ptr<GateProbe, void (*)(GateProbe*)> opened(&probe, [](GateProbe* p) { p->open(); });
    // A window whose house lies over the synthetic tile's buildings (over_the_tile's target), its frame cell drawn;
    // then the synthetic pack, which holds the target too and comes first in the store (bundled before windows).
    const style::CameraState camera = over_the_tile();
    CellWindows windows(std::filesystem::path(ATLAS_TEST_SCRATCH) / "packs-again-over");
    const tiles::TileKey place =
        tiles::tile_of(14, tiles::grid_round(camera.latitude), tiles::grid_round(camera.longitude));
    const std::string cell =
        tiles::Store::cell_id(tiles::TileKey(tiles::Store::cell_level, place.x >> 4U, place.y >> 4U));
    const std::array<double, 2> target = windows.metres(camera.latitude, camera.longitude);
    const tiles::PackRef first = windows.window_at(place, target[0] - 15.0, target[1] + 15.0);
    // the second window the place east of it, its house in its middle
    const tiles::TileKey next(14, place.x + 1, place.y);
    const std::array<std::int32_t, 4> box = tiles::tile_box(next);
    const std::array<double, 2> middle =
        windows.metres(static_cast<double>(box[0] + box[2]) / 2e7, static_cast<double>(box[1] + box[3]) / 2e7);
    const tiles::PackRef second = windows.window_at(next, middle[0], middle[1]);
    ATLAS_REQUIRE(!first.path.empty() && !second.path.empty());
    ATLAS_REQUIRE(w.store().add(first).has_value());
    fb.set_inputs({.camera = camera, .scene = &w});
    twin::Stream stream;
    std::uint64_t n = 0;
    std::vector<std::string> drawn; // the pack drawn by each frame
    const auto frame = [&] {
        ++n;
        now = static_cast<double>(n) * 0.016;
        fb.emit(stream, n);
        w.residency().wait_idle();
        drawn.push_back(w.active() != nullptr ? w.active()->id : std::string());
    };
    const auto settle = [&] {
        for (int k = 0; k < 200 && (k < 5 || w.animating()); ++k) {
            frame();
            w.pack_stage().wait_idle();
        }
    };
    settle();
    ATLAS_REQUIRE(w.active() != nullptr && w.active()->id == cell, "the window's cell holds the target");
    const std::string path =
        test::building::write_pack(test::building::tile(), test::building::tile_features, "packs-again-over");
    ATLAS_REQUIRE(w.store().add({.id = "synthetic", .kind = tiles::PackKind::bundled, .path = path}).has_value());
    settle();
    ATLAS_REQUIRE(w.active() != nullptr && w.active()->id == cell, "the pack drawn stays while it holds the target");
    const std::optional<view::GroundFrame> framed = w.ground_frame();
    ATLAS_REQUIRE(framed.has_value());
    // The second window joins: the cell composed again under its id, its build held.
    probe.hold(cell);
    ATLAS_REQUIRE(w.store().add(second).has_value());
    const std::size_t joined = drawn.size();
    const std::size_t handed_from = probe.handed().size();
    std::size_t moved = 0; // frames drawn in another frame than the cell's
    for (int k = 0; k < 6; ++k) {
        frame();
        moved += w.ground_frame() != framed ? 1U : 0U;
    }
    probe.wait_entered();
    probe.open();
    settle();
    // The cell drawn by every frame since, in its own frame, handed its stage T: the earlier composition's while its
    // own was held, then its own.
    std::size_t other = 0;
    for (std::size_t i = joined; i < drawn.size(); ++i) other += drawn[i] != cell ? 1U : 0U;
    const std::vector<std::optional<GateProbe::Handed>> handed = probe.handed();
    std::size_t not_its = 0;
    for (std::size_t i = handed_from; i < handed.size(); ++i) {
        const std::optional<GateProbe::Handed>& h = handed[i];
        not_its += !h || h->id != cell ? 1U : 0U;
    }
    MESSAGE(
        std::format("of the {} frames after the second window joined, {} drew another pack than the cell ({} of the "
                    "first 6 in another frame) and {} had no stage T of the cell",
                    drawn.size() - joined, other, moved, not_its));
    CHECK(other == 0);
    CHECK(moved == 0);
    CHECK(not_its == 0);
    ATLAS_REQUIRE(handed.back().has_value());
    CHECK(handed.back()->tiles == 2);
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    for (const std::string& m : session->take_messages()) CHECK_MESSAGE(false, m);
}

TEST_CASE("a pack added again whole under its id in another style is drawn with no stage T until its own is in: what "
          "each pass kept of the earlier one was made in the earlier style (a region's pack updated, a remote pack "
          "fetched afresh; the lead, 8 Dec)") {
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    auto owned = std::make_unique<GateProbe>();
    GateProbe& probe = *owned;
    passes.push_back(std::move(owned));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    frame::FrameBuilder& fb = **builder;
    std::atomic<double> now{0};
    auto world =
        scene::World::create(*session->device, fb.passes(),
                             {.workers = 2, .sun = {.enabled = false}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    // a build held when a check ends the case early is let go of before the world joins its threads
    const std::unique_ptr<GateProbe, void (*)(GateProbe*)> opened(&probe, [](GateProbe* p) { p->open(); });
    // the synthetic tile in its pack's own style, and in another (the kit's tradition among its tables)
    const std::string first =
        test::building::write_pack(test::building::tile(), test::building::tile_features, "packs-style-first");
    const std::string other = test::building::write_pack(test::building::tile(), test::building::tile_features,
                                                         "packs-style-other", test::building::kit_pack());
    const std::string id = "styled";
    ATLAS_REQUIRE(w.store().add({.id = id, .kind = tiles::PackKind::bundled, .path = first}).has_value());
    fb.set_inputs({.camera = over_the_tile(), .scene = &w});
    // a frame as the loop draws it: derived, the world updated, every pass's stage F (FrameBuilder::emit)
    twin::Stream stream;
    std::uint64_t n = 0;
    const auto frame = [&] {
        const std::size_t before = probe.handed().size();
        ++n;
        now = static_cast<double>(n) * 0.016;
        fb.emit(stream, n);
        ATLAS_REQUIRE(probe.handed().size() == before + 1, "the frame was derived and its stage F ran");
        w.residency().wait_idle();
    };
    // the pack drawn, its stage T in and its tiles faded in
    for (int k = 0; k < 200 && (k < 5 || w.animating()); ++k) {
        frame();
        w.pack_stage().wait_idle();
    }
    ATLAS_REQUIRE(w.active() != nullptr && w.active()->id == id);
    ATLAS_REQUIRE(w.active_pack() != nullptr, "the pack's stage T was published and taken");
    const std::shared_ptr<const tiles::StorePack> was = pack_of(w.store(), id);
    const std::weak_ptr<const void> earlier = w.active_pack()->passes[0].cpu;
    // Added again whole under its id, in the other style (its own read from its own bytes), its build held through the
    // frames that follow.
    probe.hold(id);
    ATLAS_REQUIRE(w.store().add({.id = id, .kind = tiles::PackKind::bundled, .path = other}).has_value());
    const std::shared_ptr<const tiles::StorePack> again = pack_of(w.store(), id);
    ATLAS_REQUIRE(was != nullptr && again != nullptr && again != was);
    ATLAS_REQUIRE(was->pack.style_tables() != nullptr && again->pack.style_tables() != nullptr);
    CHECK_FALSE(std::ranges::equal(again->pack.style_tables()->bytes(), was->pack.style_tables()->bytes()));
    CHECK(again->pack.shared_style() != was->pack.shared_style());
    const std::size_t added = probe.handed().size();
    for (int k = 0; k < 6; ++k) frame();
    // its build asked for, and waiting; the pack drawn the new one from the first frame
    probe.wait_entered();
    CHECK(w.active() == again.get());
    // No frame since was handed the earlier pack's stage T: the new one drawn with none until its own is in.
    const std::vector<std::optional<GateProbe::Handed>> held = probe.handed();
    std::size_t stood_in = 0;
    for (std::size_t i = added; i < held.size(); ++i) stood_in += held[i].has_value() ? 1U : 0U;
    MESSAGE(std::format("{} of the {} frames drawn while the other style's build was held were handed the earlier "
                        "pack's stage T",
                        stood_in, held.size() - added));
    CHECK(stood_in == 0);
    CHECK(w.active_pack() == nullptr);
    probe.open();
    w.pack_stage().wait_idle();
    for (int k = 0; k < 3; ++k) {
        frame();
        w.pack_stage().wait_idle();
    }
    // then its own, and the earlier pack's gone with it
    const scene::ResidentPack* own = w.active_pack();
    ATLAS_REQUIRE(own != nullptr);
    CHECK(own->source.get() == w.active());
    const std::vector<std::optional<GateProbe::Handed>> last = probe.handed();
    ATLAS_REQUIRE(last.back().has_value());
    CHECK(last.back()->tiles == 1);
    CHECK(earlier.expired());
    std::error_code ignored;
    std::filesystem::remove(first, ignored);
    std::filesystem::remove(other, ignored);
    for (const std::string& m : session->take_messages()) CHECK_MESSAGE(false, m);
}

TEST_CASE("a pack switch waiting for the named pack draws no frame while nothing of it lands: its stage T published "
          "wakes the loop, and the end of its hold is the world's due time (ENGINE.md's audit, B1)") {
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    auto owned = std::make_unique<GateProbe>();
    GateProbe& probe = *owned;
    passes.push_back(std::move(owned));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    frame::FrameBuilder& fb = **builder;
    std::atomic<double> now{0}; // the world's clock, read on its workers' threads too
    std::atomic<int> wakes{0};  // before the world: its threads call the wake until it is gone
    auto world =
        scene::World::create(*session->device, fb.passes(),
                             {.workers = 2, .sun = {.enabled = false}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    w.set_wake([&wakes] { wakes.fetch_add(1); });
    // a build held when a check ends the case early is let go of before the world joins its threads
    const std::unique_ptr<GateProbe, void (*)(GateProbe*)> opened(&probe, [](GateProbe* p) { p->open(); });
    const std::string path =
        test::building::write_pack(test::building::tile(), test::building::tile_features, "packs-switch");
    ATLAS_REQUIRE(w.store().add({.id = "synthetic", .kind = tiles::PackKind::bundled, .path = path}).has_value());
    fb.set_inputs({.camera = over_the_tile(), .scene = &w});
    std::uint64_t n = 0;
    double t = 0;
    const auto draw = [&] {
        ++n;
        now = t;
        ATLAS_REQUIRE(fb.derive(n, 0, nullptr));
        w.update(fb.state());
        w.residency().wait_idle();
    };
    // the synthetic pack drawn, its stage T in and its tiles faded in
    for (int k = 0; k < 200 && (k < 5 || w.animating()); ++k) {
        t += 1.0 / 60.0;
        draw();
        w.pack_stage().wait_idle();
    }
    ATLAS_REQUIRE(w.active() != nullptr);
    ATLAS_REQUIRE(w.active()->id == "synthetic");
    CHECK_FALSE(w.animating());
    CHECK_FALSE(w.due_at().has_value());
    const tiles::StorePack* const before = w.active();
    // A frame cell's window named while the synthetic pack still holds the target: the switch waits for the cell's
    // pack, its stage T held from before the pack was added (no pack_stage().wait_idle() while it is held).
    probe.hold(CellWindows::cell());
    CellWindows cell(std::filesystem::path(ATLAS_TEST_SCRATCH) / "packs-switch-cell");
    const tiles::PackRef a = cell.window(0, 0, 300, -300);
    ATLAS_REQUIRE(!a.path.empty());
    ATLAS_REQUIRE(w.store().add(a).has_value());
    w.set_active(a.id);
    // The frame loop's rule at 60 vsyncs a second (jni/Bridge.cpp's on_vsync and rest, frame/Due.hpp): a vsync draws
    // where the camera is new (the pack named is in it), a wake came since the last, the last frame left the world
    // animating, or the world's due time has come (the render thread's timer); else the loop rests.
    const auto run = [&](std::optional<double> open_after) {
        wakes = 0;
        bool due = true;
        const double named = t;
        double let_go = -1;
        int vsyncs = 0;
        int drawn = 0;
        double switched = -1;
        while (t < named + 6.0) {
            t += 1.0 / 60.0;
            now = t;
            ++vsyncs;
            if (open_after && let_go < 0 && t >= named + *open_after) {
                probe.open();
                w.pack_stage().wait_idle(); // its stage T published: the wake
                let_go = t;
            }
            const bool woke = wakes.exchange(0) > 0;
            const std::optional<double> at = w.due_at();
            const bool draws = due || woke || (at && t >= *at);
            if (!draws) continue;
            draw();
            ++drawn;
            due = w.animating();
            if (w.active() != before) {
                switched = t;
                break;
            }
        }
        ATLAS_REQUIRE(switched >= 0);
        CHECK(w.active()->id == CellWindows::cell());
        CHECK_FALSE(w.due_at().has_value());
        MESSAGE(std::format("the switch waited {} vsyncs ({:.2f} s; each drew a frame before B1) and drew {} frames, "
                            "switching {:.3f} s after the pack was named{}",
                            vsyncs, switched - named, drawn, switched - named,
                            let_go >= 0 ? std::format(", {:.3f} s after its stage T was let go", switched - let_go)
                                        : std::string(" (its stage T held)")));
        // a few frames: the camera's, the wake's or the hold's end, and the switch's own (a tile of the cell's asked
        // for meanwhile wakes one more)
        CHECK(drawn <= 8);
        if (let_go >= 0) {
            // drawn as soon as its stage T is in, as before
            CHECK(switched - let_go <= 3.0 / 60.0 + 1e-9);
        } else {
            // at the hold's end, as before: the first vsyncs after it
            CHECK(switched - named >= scene::World::incoming_hold);
            CHECK(switched - named <= scene::World::incoming_hold + 3.0 / 60.0 + 1e-9);
        }
    };
    SUBCASE("its stage T held through the hold") { run(std::nullopt); }
    SUBCASE("its stage T let go of after a second") { run(1.0); }
    probe.open();
    w.pack_stage().wait_idle();
    for (const std::string& m : session->take_messages()) CHECK_MESSAGE(false, m);
}
