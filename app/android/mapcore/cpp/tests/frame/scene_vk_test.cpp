// The scene on the host's Vulkan (plan-vector D3, D5.7, K7): the geometry heaps (ranges placed from either end of the
// budget, written in place, grown with their bytes kept at their offsets, retired and freed after their frames), and
// the world over the bundled render packs (ATLAS_TILES_DIR, as the tile reader's and the sun's tests take them): the
// active pack for the camera, its ladder snapping the Westerkerk home onto the living map's view, the cover's requests
// built on the workers by every pass's stage T into the heaps, published, taken with their items, drawn with their
// visible cells, fading in, and let go of when the camera leaves, the passes' CPU-side data with them (counted in the
// tiles' native bytes); the sun's scene the resident tiles and their 220 m halo; and frame cells' windows beside the
// active pack, where four cells meet the three around it, each with its own sun.
#include "base/arena.hpp"
#include "base/pymath/PyMath.hpp"
#include "frame/FrameBuilder.hpp"
#include "frame/MapFrame.hpp"
#include "frame/PassRegistry.hpp"
#include "frame/Ranks.hpp"
#include "frame/Selectors.hpp"
#include "gpu/PipelineCache.hpp"
#include "load/Levels.hpp"
#include "load/PackStyle.hpp"
#include "load/Regions.hpp"
#include "load/Window.hpp"
#include "osm/Overpass.hpp"
#include "scene/Cells.hpp"
#include "scene/Cover.hpp"
#include "scene/Heaps.hpp"
#include "scene/World.hpp"
#include "sun/BitTiles.hpp"
#include "sun/Samples.hpp"
#include "tests/building/fixture.hpp"
#include "tests/gpu/gpu_fixture.hpp"
#include "tests/load/corner.hpp"
#include "tests/load/query.hpp"
#include "tests/tiles/support.hpp"
#include "tiles/Chunks.hpp"
#include "tiles/Container.hpp"
#include "tiles/Directory.hpp"
#include "tiles/Error.hpp"
#include "tiles/Grid.hpp"
#include "tiles/PackWriter.hpp"
#include "tiles/Source.hpp"
#include "tiles/TileBox.hpp"
#include "tiles/layers/Buildings.hpp"
#include "view/Camera.hpp"
#include "view/Frames.hpp"
#include "view/Ladder.hpp"

#if !defined(__ANDROID__)
#include "gpu/Offscreen.hpp"
#endif

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace atlas;

namespace {

[[nodiscard]] std::string environment(const char* name) {
    const char* v = std::getenv(name); // NOLINT(concurrency-mt-unsafe): read before threads start
    return v == nullptr ? std::string() : std::string(v);
}

/// What the probe keeps of a tile on the CPU: each building's first vertex in the frame's metres, in double.
struct FirstVertices {
    std::vector<double> xz;
};

/// A pass whose stage T writes each tile's key and cell counts into the points heap, adds an item per building and
/// keeps the buildings' first vertices on the CPU (PassTile::cpu); it serves every part, or `parts` alone
/// (frame::Pass::camera_parts: built only while one of them is drawn).
class BuildProbe final : public frame::Pass {
public:
    BuildProbe() = default;
    explicit BuildProbe(std::uint64_t parts, std::string_view name, std::uint16_t kind = 0) noexcept
        : parts_(parts), name_(name), kind_(kind) {}
    [[nodiscard]] std::string_view name() const noexcept override { return name_; }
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
    [[nodiscard]] gpu::Result<void> build(scene::TileBuild& b) const override {
        entered.fetch_add(1);
        while (held.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1)); // a test holds it under way
        const tiles::Tile& t = b.tile();
        const auto cells = static_cast<std::uint32_t>(t.cells.size());
        ATLAS_GPU_LET(range, b.allocate(scene::HeapKind::points, 16 + 4 * cells, 16));
        {
            const scene::Heaps::Writer w = b.heaps().writer(range);
            const std::uint32_t head[4] = {t.header.level, t.header.x, t.header.y, cells};
            std::memcpy(w.bytes().data(), head, sizeof head);
            for (std::uint32_t c = 0; c < cells; ++c) {
                std::memcpy(w.bytes().data() + std::size_t{16} + (std::size_t{4} * c), &t.cells[c].total, 4);
            }
        }
        b.out().ranges[0] = range;
        b.out().cell_first.assign(cells + 1, 0);
        for (std::uint32_t c = 0; c < cells; ++c) b.out().cell_first[c + 1] = b.out().cell_first[c] + t.cells[c].total;
        auto kept = std::make_shared<FirstVertices>();
        if (const tiles::Layer* layer = t.layer(tiles::LayerId::building)) {
            for (std::uint32_t i = 0; i < layer->count; ++i) {
                const tiles::RingView ring = layer->ring(tiles::building::ring, i);
                if (ring.size() == 0) continue;
                const tiles::Frame& f = b.head().frame;
                const double x = f.x(ring.lon[0]);
                const double z = f.z(ring.lat[0]);
                kept->xz.push_back(x);
                kept->xz.push_back(z);
                b.add_item(
                    {.x = x,
                     .y = 5.0,
                     .z = z,
                     .offset = 0,
                     .cut_x = x,
                     .cut_z = z,
                     .order = scene::order_of(0, static_cast<std::uint64_t>(layer->integer(tiles::building::index, i))),
                     .kind = kind_,
                     .flags = scene::item_flag::radius,
                     .slots = {8, 4, 2, 1},
                     .min_depth = 2.0F,
                     .radius = 30.0F,
                     .tile = 0});
            }
        }
        const std::size_t bytes = sizeof(FirstVertices) + (kept->xz.capacity() * sizeof(double));
        b.keep(std::shared_ptr<const FirstVertices>(std::move(kept)), bytes);
        built.fetch_add(1);
        return {};
    }
    mutable std::atomic<int> built{0};
    /// Builds begun, and while set each waits before it builds (a top-up kept under way).
    mutable std::atomic<int> entered{0};
    std::atomic<bool> held{false};

private:
    std::uint64_t parts_ = ~std::uint64_t{0};
    std::string_view name_ = "build probe";
    std::uint16_t kind_ = 0;
};

/// Lets a probe's builds go on when it goes (a failed check must not leave the world's workers waiting).
struct Release {
    Release(const Release&) = delete;
    Release& operator=(const Release&) = delete;
    Release(Release&&) = delete;
    Release& operator=(Release&&) = delete;
    explicit Release(BuildProbe& probe) noexcept : probe_(probe) {}
    ~Release() { probe_.held.store(false); }

private:
    BuildProbe& probe_;
};

/// The Westerkerk home (amsterdam.py's main camera): 10 m west and 30 m north of the Westerkerk, yaw 52°, 38° down,
/// 430 m, on S1 (1080 × 2400 px, 412 × 916 dp).
[[nodiscard]] style::CameraState home() {
    style::CameraState c{};
    c.version = style::camera_state_version;
    const double kx = 111320 * pymath::cos(pymath::radians(52.3746));
    c.latitude = 52.3746 - (-30.0) / 110540.0;
    c.longitude = 4.8840 + (-10.0) / kx;
    c.bearing = 52.0;
    c.pitch = 52.0;
    c.distance = 430.0;
    c.principal_x = 206.0;
    c.principal_y = 440.0;
    c.density = 1080.0 / 412.0;
    c.width_px = 1080;
    c.height_px = 2400;
    c.width_dp = 412;
    c.height_dp = 916;
    c.flags = style::camera_flag::rest;
    return c;
}

/// The tiles world `w`'s cover draws as themselves (a stand-in ancestor has no bits of its own) without their sun bits,
/// on the CPU or in the frame's buffer, as "z/x/y" each.
[[nodiscard]] std::vector<std::string> drawn_without_bits(scene::World& w) {
    std::vector<std::string> out;
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        if (t.drawn->key.z != t.key.z) continue;
        if (!t.sun || t.sun_base == scene::no_sun) out.push_back(std::format("{}/{}/{}", t.key.z, t.key.x, t.key.y));
    }
    return out;
}

/// A pass of the camera parts `parts` whose stage T places `count` ranges of the heaps' points on each tile, of
/// `bytes[z - 12]` bytes each at zoom z (12 to 14): the heaps' room a test sizes.
class RoomProbe final : public frame::Pass {
public:
    RoomProbe(std::uint64_t parts, std::string_view name, std::uint32_t count,
              std::array<std::uint32_t, 3> bytes) noexcept
        : parts_(parts), name_(name), count_(count), bytes_(bytes) {}
    [[nodiscard]] std::string_view name() const noexcept override { return name_; }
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
    [[nodiscard]] gpu::Result<void> build(scene::TileBuild& b) const override {
        const std::uint32_t z = std::clamp<std::uint32_t>(b.tile().header.level, 12, 14);
        for (std::uint32_t k = 0; k < count_; ++k) {
            ATLAS_GPU_LET(range, b.allocate(scene::HeapKind::points, bytes_.at(z - 12), 16));
            b.out().ranges.at(k) = range;
        }
        b.out().cell_first.assign(b.tile().cells.size() + 1, 0);
        return {};
    }

private:
    std::uint64_t parts_;
    std::string_view name_;
    std::uint32_t count_;
    std::array<std::uint32_t, 3> bytes_;
};
} // namespace

TEST_CASE("the geometry heaps allocate, write in place, grow keeping every range's bytes, and free after the frames") {
    auto session = test::open_session();
    if (!session) return;
    scene::HeapBudget budget;
    budget.initial = vk::DeviceSize{64} << 10U;
    budget.total = vk::DeviceSize{2} << 20U;
    auto heaps = scene::Heaps::create(*session->device, budget);
    ATLAS_REQUIRE(heaps.has_value(), heaps.error().text());
    scene::Heaps& h = **heaps;
    std::vector<scene::HeapRange> ranges;
    std::vector<std::byte> pattern(1000);
    for (std::size_t i = 0; i < 200; ++i) { // 200 KB in a 64 KB heap: it grows twice
        auto r = h.allocate(scene::HeapKind::walls, 1000, 64);
        ATLAS_REQUIRE(r.has_value(), r.error().text());
        CHECK(r->offset % 64 == 0);
        for (std::size_t k = 0; k < pattern.size(); ++k) pattern[k] = static_cast<std::byte>((i * 31 + k) & 0xFF);
        h.write(*r, pattern);
        ranges.push_back(*r);
    }
    CHECK(h.capacity() >= 200'000);
    CHECK(h.stats().growths >= 2);
    CHECK(h.version() >= 2);
    // Every range kept its bytes at its offset through the growths.
    bool kept = true;
    for (std::size_t i = 0; i < ranges.size(); ++i) {
        const scene::Heaps::Writer w = h.writer(ranges[i]);
        for (std::size_t k = 0; k < 1000; ++k) kept &= w.bytes()[k] == static_cast<std::byte>((i * 31 + k) & 0xFF);
    }
    CHECK(kept);
    // Retired after frame 7, freed once frame 7 has finished.
    const vk::DeviceSize used = h.stats().used[static_cast<std::size_t>(scene::HeapKind::walls)];
    for (std::size_t i = 0; i < 100; ++i) h.retire(ranges[i], 7);
    h.bound(8);
    h.collect(6);
    CHECK(h.stats().used[static_cast<std::size_t>(scene::HeapKind::walls)] == used);
    h.collect(7);
    CHECK(h.stats().used[static_cast<std::size_t>(scene::HeapKind::walls)] == used - (vk::DeviceSize{100} * 1000));
    CHECK(h.stats().retired == 0);
    // The budget holds: a range the heaps cannot grow to is refused, saying why.
    auto huge = h.allocate(scene::HeapKind::points, std::uint32_t{4} << 20U, 16);
    CHECK_FALSE(huge.has_value());
    if (!huge) CHECK(huge.error().what.find("cannot grow") != std::string::npos);
    (void)session->take_messages();
}

TEST_CASE("a heap whose budget ended at its buffer, as a growth the device refuses ends it, places nothing beyond it "
          "and grows no more, its free bytes and its largest piece the buffer's") {
    auto session = test::open_session();
    if (!session) return;
    scene::HeapBudget budget;
    budget.initial = vk::DeviceSize{64} << 10U;
    budget.total = vk::DeviceSize{1} << 20U;
    budget.within_device = true;
    auto heaps = scene::Heaps::create(*session->device, budget);
    ATLAS_REQUIRE(heaps.has_value(), heaps.error().text());
    scene::Heaps& h = **heaps;
    // 100 KB in the 64 KB buffer: it doubles once, to 128 KB, within the device's budget
    for (std::size_t i = 0; i < 100; ++i) {
        auto r = h.allocate(scene::HeapKind::ground, 1000, 16);
        ATLAS_REQUIRE(r.has_value(), r.error().text());
    }
    const vk::DeviceSize buffer = vk::DeviceSize{128} << 10U;
    CHECK(h.capacity() == buffer);
    CHECK(h.total() == vk::DeviceSize{1} << 20U);
    CHECK(h.largest_free(scene::HeapKind::ground) > buffer);
    h.end_budget();
    CHECK(h.total() == buffer);
    CHECK(h.free_bytes() == buffer - 100'000);
    CHECK(h.largest_free(scene::HeapKind::ground) <= buffer - 100'000);
    // what the buffer holds is placed in it; a range beyond finds no room, and the buffer is as it was
    auto fits = h.allocate(scene::HeapKind::ground, 20'000, 16);
    CHECK(fits.has_value());
    auto beyond = h.allocate(scene::HeapKind::ground, 20'000, 16);
    CHECK_FALSE(beyond.has_value());
    CHECK(h.capacity() == buffer);
    CHECK(h.stats().growths == 1);
    (void)session->take_messages();
}

TEST_CASE("a heap's free pieces by offset, and those there would be with ranges let go of and the retired ones freed, "
          "each joined to the pieces beside it (the room of a world tile in parts); its free bytes cut into small "
          "pieces for a test") {
    auto session = test::open_session();
    if (!session) return;
    scene::HeapBudget budget;
    budget.initial = vk::DeviceSize{64} << 10U;
    budget.total = vk::DeviceSize{64} << 10U;
    auto heaps = scene::Heaps::create(*session->device, budget);
    ATLAS_REQUIRE(heaps.has_value(), heaps.error().text());
    scene::Heaps& h = **heaps;
    using Sizes = std::vector<vk::DeviceSize>;
    constexpr vk::DeviceSize tail = vk::DeviceSize{48} << 10U;
    // four ranges of 4 KB from the start: the 48 KB after them free in one piece
    std::array<scene::HeapRange, 4> r{};
    for (scene::HeapRange& range : r) {
        auto placed = h.allocate(scene::HeapKind::ground, 4096, 16);
        ATLAS_REQUIRE(placed.has_value(), placed.error().text());
        range = *placed;
    }
    CHECK(h.free_pieces(scene::HeapKind::ground) == Sizes{tail});
    // the second given back is a piece of its own; with the third retired, the two would join, with the first too
    // where it went, and with the fourth as well the whole heap would be one piece
    h.give_back(r[1]);
    CHECK(h.free_pieces(scene::HeapKind::ground) == Sizes{4096, tail});
    h.retire(r[2], 1);
    CHECK(h.free_pieces(scene::HeapKind::ground) == Sizes{4096, tail});
    CHECK(h.pieces_with({}, scene::HeapKind::ground) == Sizes{8192, tail});
    const std::array<scene::HeapRange, 1> first{r[0]};
    CHECK(h.pieces_with(first, scene::HeapKind::ground) == Sizes{12'288, tail});
    const std::array<scene::HeapRange, 2> both{r[0], r[3]};
    CHECK(h.pieces_with(both, scene::HeapKind::ground) == Sizes{vk::DeviceSize{64} << 10U});
    h.collect(1);
    CHECK(h.free_pieces(scene::HeapKind::ground) == Sizes{8192, tail});
    // cut into pieces of 1,008 bytes 16 apart: 8 and 48 of them, and the gaps' bytes taken
    h.fragment_for_tests(scene::HeapKind::ground, 1008, 16);
    CHECK(h.free_pieces(scene::HeapKind::ground) == Sizes(56, 1008));
    CHECK(h.free_bytes() == 56 * 1008);
    CHECK(h.largest_free(scene::HeapKind::ground) == 1008);
    CHECK(h.pieces_with(first, scene::HeapKind::ground).front() == 4096 + 1008);
    auto fits = h.allocate(scene::HeapKind::ground, 1008, 16);
    CHECK(fits.has_value());
    auto larger = h.allocate(scene::HeapKind::ground, 1009, 16);
    CHECK_FALSE(larger.has_value());
    (void)session->take_messages();
}

TEST_CASE("a range takes the free piece of the heaps nearest its end that holds it, a larger piece beyond left whole "
          "for its own") {
    auto session = test::open_session();
    if (!session) return;
    scene::HeapBudget budget;
    budget.initial = vk::DeviceSize{1} << 20U;
    budget.total = vk::DeviceSize{1} << 20U;
    auto heaps = scene::Heaps::create(*session->device, budget);
    ATLAS_REQUIRE(heaps.has_value(), heaps.error().text());
    scene::Heaps& h = **heaps;
    const auto take = [&h](scene::HeapKind kind, std::uint32_t bytes) {
        auto r = h.allocate(kind, bytes, 64);
        ATLAS_REQUIRE_OR_RETURN(scene::HeapRange{}, r.has_value(), r.error().text());
        return *r;
    };
    // The heaps full but for two pieces apart, as tiles let go of leave them: 61,952 bytes, and 256 KiB.
    const scene::HeapRange small = take(scene::HeapKind::lines, 61'952);
    (void)take(scene::HeapKind::points, 4'096);
    const scene::HeapRange large = take(scene::HeapKind::ground, 262'144);
    (void)take(scene::HeapKind::points, 4'096);
    (void)take(scene::HeapKind::walls, (std::uint32_t{1} << 20U) - 61'952 - 4'096 - 262'144 - 4'096);
    ATLAS_REQUIRE(small && large);
    h.retire(small, 1);
    h.retire(large, 1);
    h.bound(2);
    h.collect(1);
    // A range a little smaller than the small piece takes it, nearer the low end, and the large piece holds a range its
    // size: VMA's default took the large piece for the first, a piece of a larger size first, and the second found
    // none (the Westerkerk's densest far tile's 14.6 MB of ground, 56 MB of the 128 free).
    const scene::HeapRange first = take(scene::HeapKind::lines, 61'440);
    CHECK(first.offset == small.offset);
    auto second = h.allocate(scene::HeapKind::ground, 262'144, 64);
    CHECK(second.has_value());
    if (second) CHECK(second->offset == large.offset);
    (void)session->take_messages();
}

TEST_CASE("a window's ranges are placed from the heaps' low offsets and a level's from the high, each in the piece "
          "nearest its end that holds it: the levels gone leave their bytes one piece beside the windows'") {
    auto session = test::open_session();
    if (!session) return;
    scene::HeapBudget budget;
    budget.initial = vk::DeviceSize{1} << 20U;
    budget.total = vk::DeviceSize{1} << 20U;
    auto heaps = scene::Heaps::create(*session->device, budget);
    ATLAS_REQUIRE(heaps.has_value(), heaps.error().text());
    scene::Heaps& h = **heaps;
    constexpr std::uint32_t total = std::uint32_t{1} << 20U;
    const auto take = [&h](std::uint32_t bytes, scene::HeapEnd from) {
        auto r = h.allocate(scene::HeapKind::walls, bytes, 64, from);
        ATLAS_REQUIRE_OR_RETURN(scene::HeapRange{}, r.has_value(), r.error().text());
        return *r;
    };
    // windows and levels in turn, as a pinch out and back builds them
    std::vector<scene::HeapRange> windows;
    std::vector<scene::HeapRange> levels;
    for (int i = 0; i < 3; ++i) {
        windows.push_back(take(150'016, scene::HeapEnd::low));
        levels.push_back(take(100'032, scene::HeapEnd::high));
    }
    CHECK(windows[0].offset == 0);
    CHECK(windows[1].offset == windows[0].offset + windows[0].size);
    CHECK(windows[2].offset == windows[1].offset + windows[1].size);
    CHECK(levels[0].offset + levels[0].size == total);
    CHECK(levels[1].offset + levels[1].size == levels[0].offset);
    CHECK(levels[2].offset + levels[2].size == levels[1].offset);
    // a window gone leaves a piece among the windows, which the next window its size takes, nearer the low end than the
    // larger one between the two ends
    h.retire(windows[1], 1);
    h.bound(2);
    h.collect(1);
    windows[1] = take(150'016, scene::HeapEnd::low);
    CHECK(windows[1].offset == windows[0].size);
    // what the levels' going would make: one piece with the bytes between the ends, and with the nearest one alone
    const vk::DeviceSize between = levels[2].offset - (windows[2].offset + windows[2].size);
    CHECK(h.largest_free() == between);
    CHECK(h.largest_with(levels) == between + (vk::DeviceSize{3} * levels[0].size));
    CHECK(h.joined_with(std::span(levels).subspan(2)) == between + levels[2].size);
    CHECK(h.joined_with(std::span(levels).first(1)) == levels[0].size);
    // a piece held for a tile tried again: no range placed meanwhile takes it, and its build claims it
    const std::optional<scene::HeapRange> held = h.reserve(scene::HeapKind::ground, 64'000, 64, scene::HeapEnd::low);
    ATLAS_REQUIRE(held.has_value());
    const scene::HeapRange beside = take(64'000, scene::HeapEnd::low);
    CHECK(beside.offset != held->offset);
    auto claimed = h.claim(*held);
    REQUIRE(claimed.has_value());
    CHECK(claimed->offset == held->offset);
    h.give_back(beside);
    h.give_back(*claimed);
    // the levels gone (the camera back within 4.7 km of their places): their bytes one piece beside the windows', a
    // window's walls that size placed in it; placed among the windows they left pieces too small for one (Alkmaar after
    // a pinch out to 12 km and back: 37.7 MB free, no piece of 6.05 MB)
    for (const scene::HeapRange& r : levels) h.retire(r, 3);
    h.bound(4);
    h.collect(3);
    CHECK(h.largest_free() == h.free_bytes());
    auto big = h.allocate(scene::HeapKind::walls, static_cast<std::uint32_t>(h.free_bytes()), 64, scene::HeapEnd::low);
    REQUIRE(big.has_value());
    CHECK(big->offset == windows[2].offset + windows[2].size);
    CHECK(h.free_bytes() == 0);
    // full, a level's range finds no piece: none is placed over another range
    CHECK_FALSE(h.allocate(scene::HeapKind::ground, 64, 64, scene::HeapEnd::high).has_value());
    (void)session->take_messages();
}

TEST_CASE("the heaps' second buffer: the windows go on into it once the first is full, the levels fill it from its end "
          "and go on into the first, the points kind in the first alone") {
    // ENGINE.md, one pack per country, step 7: a storage buffer binds at most 128 MB on the user's PowerVR, so the
    // budget is two buffers, the second's offsets from heap_high_base
    auto session = test::open_session();
    if (!session) return;
    scene::HeapBudget budget;
    budget.initial = vk::DeviceSize{64} << 10U;
    budget.total = vk::DeviceSize{2} << 20U;
    budget.binding = vk::DeviceSize{1} << 20U;
    auto heaps = scene::Heaps::create(*session->device, budget);
    ATLAS_REQUIRE(heaps.has_value(), heaps.error().text());
    scene::Heaps& h = **heaps;
    constexpr std::uint32_t part = std::uint32_t{1} << 20U;
    CHECK(h.budget().total == 2 * part);
    CHECK(h.free_bytes() == 2 * part);
    CHECK(h.largest_free() == part); // no piece lies across the two
    const scene::HeapBuffers two = h.buffers();
    CHECK(two.low != two.high);
    const auto take = [&h](scene::HeapKind kind, std::uint32_t bytes, scene::HeapEnd from) {
        auto r = h.allocate(kind, bytes, 64, from);
        ATLAS_REQUIRE_OR_RETURN(scene::HeapRange{}, r.has_value(), r.error().text());
        return *r;
    };
    // a level's walls at the second buffer's end, its trees at the first's; a window's from the first's start
    const scene::HeapRange level = take(scene::HeapKind::walls, 200'000, scene::HeapEnd::high);
    CHECK(level.offset + level.size == scene::heap_high_base + part);
    const scene::HeapRange trees = take(scene::HeapKind::points, 100'032, scene::HeapEnd::high);
    CHECK(trees.offset + trees.size == part);
    const scene::HeapRange window = take(scene::HeapKind::ground, 300'032, scene::HeapEnd::low);
    CHECK(window.offset == 0);
    // the first full but for 4 KB: a window's walls go on into the second, from its start; its trees find no piece
    const scene::HeapRange filler =
        take(scene::HeapKind::lines, part - window.size - trees.size - 4'096, scene::HeapEnd::low);
    CHECK(filler.offset == window.size);
    const scene::HeapRange spilled = take(scene::HeapKind::walls, 150'016, scene::HeapEnd::low);
    CHECK(spilled.offset == scene::heap_high_base);
    CHECK_FALSE(h.allocate(scene::HeapKind::points, 8'192, 64, scene::HeapEnd::low).has_value());
    CHECK(h.largest_free(scene::HeapKind::points) == 4'096);
    CHECK(h.largest_free(scene::HeapKind::walls) == part - spilled.size - level.size);
    // what the first's ranges' going makes for the points kind: the first's bytes alone, however large the second's
    const std::array<scene::HeapRange, 1> going{filler};
    CHECK(h.largest_with(going, scene::HeapKind::points) == filler.size + 4'096);
    // each range's bytes in its own buffer, kept through the second's growths
    std::vector<std::byte> pattern(150'016);
    for (std::size_t k = 0; k < pattern.size(); ++k) pattern[k] = static_cast<std::byte>((k * 7) & 0xFF);
    h.write(spilled, pattern);
    h.write(window, std::span(pattern).first(1000));
    const scene::HeapRange more = take(scene::HeapKind::ground, 400'000, scene::HeapEnd::low);
    CHECK(more.offset == spilled.offset + spilled.size);
    bool kept = true;
    {
        const scene::Heaps::Writer w = h.writer(spilled);
        for (std::size_t k = 0; k < pattern.size(); ++k) kept &= w.bytes()[k] == pattern[k];
        const scene::Heaps::Writer v = h.writer(window);
        for (std::size_t k = 0; k < 1000; ++k) kept &= v.bytes()[k] == pattern[k];
    }
    CHECK(kept);
    CHECK(h.capacity() == 2 * part);
    // one buffer where the budget is one buffer's: the frame binds it at heap_high too
    scene::HeapBudget one;
    one.initial = vk::DeviceSize{64} << 10U;
    one.total = vk::DeviceSize{1} << 20U;
    one.binding = vk::DeviceSize{1} << 20U;
    auto single = scene::Heaps::create(*session->device, one);
    ATLAS_REQUIRE(single.has_value(), single.error().text());
    CHECK((*single)->buffers().high == (*single)->buffers().low);
    auto top = (*single)->allocate(scene::HeapKind::walls, 1024, 64, scene::HeapEnd::high);
    REQUIRE(top.has_value());
    CHECK(top->offset + top->size == part);
    (void)session->take_messages();
}

TEST_CASE("a frame binds the heaps' buffer with the marking of what a growth replaced (gain 16)") {
    auto session = test::open_session();
    if (!session) return;
    scene::HeapBudget budget;
    budget.initial = vk::DeviceSize{64} << 10U;
    budget.total = vk::DeviceSize{1} << 20U;
    auto heaps = scene::Heaps::create(*session->device, budget);
    ATLAS_REQUIRE(heaps.has_value(), heaps.error().text());
    scene::Heaps& h = **heaps;
    // Frame 5 binds the first buffer; a worker's growth follows (100 KB in a 64 KB heap).
    const scene::HeapBuffers first = h.bind(5);
    CHECK(first == h.buffers());
    CHECK(first.high == first.low); // one buffer holds the budget
    for (std::size_t i = 0; i < 100; ++i) {
        auto r = h.allocate(scene::HeapKind::walls, 1000, 64);
        ATLAS_REQUIRE(r.has_value(), r.error().text());
    }
    CHECK(h.buffers() != first);
    CHECK(h.stats().old_buffers == 1);
    CHECK(h.capacity() == h.stats().capacity);
    CHECK(h.capacity() >= 100'000);
    // Frame 6 binds the new buffer: frame 5, which bound the old one, is the last that may read it.
    CHECK(h.bind(6) == h.buffers());
    h.collect(4);
    CHECK(h.stats().old_buffers == 1);
    h.collect(5);
    CHECK(h.stats().old_buffers == 0);
    (void)session->take_messages();
}

TEST_CASE("a tile that finds no room in the heaps is not built again until they have the bytes it asked for free and a "
          "piece for its range that found none") {
    // Built again with less, it would find no room again: the Westerkerk's windows from 9 km, alpha 23's view, built
    // ten waiting tiles 29 times in a pinch in to 5 km, four of them four times. The bytes it asked for may be free in
    // pieces too small for its ranges: the Westerkerk's L12 12/2103/1346 from 12 km, 10.1 MB of ground in one range,
    // was built again and found none three times with 11 to 16 MB free, each time a range had gone back to them.
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    constexpr std::array<std::string_view, 1> buildings{"buildings"};
    auto builder = frame::FrameBuilder::create(*session->device, *cache, frame::make_passes(buildings));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    frame::FrameBuilder& fb = **builder;
    const std::string path =
        test::building::write_pack(test::building::tile(), test::building::tile_features, "no-room-test");
    style::CameraState camera = home();
    camera.latitude = 52.37422;
    camera.longitude = 4.88486;
    camera.distance = 260.0;
    // A world of heaps of `total` bytes, the synthetic tile in its store.
    const auto make = [&](std::uint64_t total) -> std::unique_ptr<scene::World> {
        auto world = scene::World::create(
            *session->device, fb.passes(),
            {.workers = 1, .heaps = {.initial = total, .total = total}, .sun = {.enabled = false}});
        ATLAS_REQUIRE_OR_RETURN(nullptr, world.has_value(), world.error().text());
        auto added = (*world)->store().add({.id = "synthetic", .kind = tiles::PackKind::bundled, .path = path});
        ATLAS_REQUIRE_OR_RETURN(nullptr, added.has_value(), tiles::describe(added.error()));
        return std::move(*world);
    };
    const auto frames = [&](scene::World& w, std::uint64_t first, std::uint64_t last) {
        fb.set_inputs({.camera = camera, .scene = &w});
        for (std::uint64_t n = first; n <= last; ++n) {
            ATLAS_REQUIRE(fb.derive(n, 0, nullptr));
            w.update(fb.state());
            w.residency().wait_idle();
        }
    };
    // In heaps of 1 KiB its walls do not fit: what it asked for.
    std::uint64_t need = 0;
    {
        const std::unique_ptr<scene::World> small = make(1024);
        ATLAS_REQUIRE(small != nullptr);
        frames(*small, 1, 3);
        ATLAS_REQUIRE(small->residency().stats().failed >= 1);
        ATLAS_REQUIRE(small->cover() != nullptr);
        for (const scene::Residency::Wait& wait : small->residency().waits(small->cover()->requests())) {
            need = std::max(need, wait.need);
        }
        ATLAS_REQUIRE(need > 1024);
    }
    // In heaps of four times that, three of them held by a range of the test's own: it finds no room, and is not built
    // again frame after frame.
    const std::uint64_t total = (4 * need) + 65'536;
    const std::unique_ptr<scene::World> world = make(total);
    ATLAS_REQUIRE(world != nullptr);
    scene::World& w = *world;
    auto blocker = w.heaps()->allocate(scene::HeapKind::points, static_cast<std::uint32_t>(total - (need / 2)));
    ATLAS_REQUIRE(blocker.has_value(), blocker.error().text());
    frames(w, 1, 3);
    const scene::ResidencyStats tried = w.residency().stats();
    CHECK(tried.failed >= 1);
    CHECK(tried.waiting >= 1);
    CHECK(tried.resident == 0);
    frames(w, 4, 20);
    CHECK(w.residency().stats().failed == tried.failed);
    // A range back to the heaps, the bytes it asked for still not free: not built again.
    auto range = w.heaps()->allocate(scene::HeapKind::points, 16);
    ATLAS_REQUIRE(range.has_value(), range.error().text());
    w.heaps()->retire(*range, 0);
    w.heaps()->collect(0);
    frames(w, 21, 24);
    CHECK(w.residency().stats().failed == tried.failed);
    CHECK(w.residency().stats().resident == 0);
    // The test's range back too: built once more, and resident.
    w.heaps()->retire(*blocker, 0);
    w.heaps()->collect(0);
    frames(w, 25, 28);
    CHECK(w.residency().stats().failed == tried.failed);
    CHECK(w.residency().stats().resident == 1);
    CHECK(w.residency().stats().waiting == 0);
    // Its ranges, and the largest of them: in heaps whose bytes free are as many as all of them but in pieces smaller
    // than the largest, it is not built again, nor when a range goes back that leaves them as small, and it is built
    // once the pieces join.
    std::uint32_t largest = 0;
    std::uint64_t all = 0;
    for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
        for (const scene::PassTile& p : t->passes) {
            for (const scene::HeapRange& r : p.ranges) {
                largest = std::max(largest, r.size);
                all += r.size;
            }
        }
    }
    ATLAS_REQUIRE(largest > 64);
    const std::uint32_t piece = largest - 32;
    const std::uint64_t pieces = (all / piece) + 2;
    const std::uint64_t split_total = (pieces * (piece + 64)) + 4096;
    const std::unique_ptr<scene::World> split = make(split_total);
    ATLAS_REQUIRE(split != nullptr);
    scene::World& v = *split;
    // the heaps from their start: a piece, a range of 64 bytes, ..., the rest held; then the pieces back
    std::vector<scene::HeapRange> held;
    std::vector<scene::HeapRange> gaps;
    for (std::uint64_t i = 0; i < pieces; ++i) {
        auto a = v.heaps()->allocate(scene::HeapKind::points, piece);
        auto b = v.heaps()->allocate(scene::HeapKind::points, 64);
        ATLAS_REQUIRE(a.has_value() && b.has_value());
        gaps.push_back(*a);
        held.push_back(*b);
    }
    auto rest = v.heaps()->allocate(scene::HeapKind::points, static_cast<std::uint32_t>(v.heaps()->free_bytes()));
    ATLAS_REQUIRE(rest.has_value(), rest.error().text());
    for (const scene::HeapRange& r : gaps) v.heaps()->retire(r, 0);
    v.heaps()->collect(0);
    ATLAS_REQUIRE(v.heaps()->free_bytes() >= all);
    CHECK(v.heaps()->largest_free() == piece);
    frames(v, 1, 20);
    CHECK(v.residency().stats().failed == 1);
    CHECK(v.residency().stats().resident == 0);
    auto back = v.heaps()->allocate(scene::HeapKind::points, 16);
    ATLAS_REQUIRE(back.has_value(), back.error().text());
    v.heaps()->retire(*back, 0);
    v.heaps()->collect(0);
    frames(v, 21, 40);
    CHECK(v.residency().stats().failed == 1);
    CHECK(v.residency().stats().resident == 0);
    for (const scene::HeapRange& r : held) v.heaps()->retire(r, 0);
    v.heaps()->retire(*rest, 0);
    v.heaps()->collect(0);
    CHECK(v.heaps()->largest_free() >= largest);
    frames(v, 41, 44);
    CHECK(v.residency().stats().failed == 1);
    CHECK(v.residency().stats().resident == 1);
    MESSAGE("the tile asked for " << need << " bytes; its ranges " << all << ", the largest " << largest << "; "
                                  << w.tiles_line() << "; in pieces of " << piece << ": " << v.tiles_line());
    for (const std::string& m : session->take_messages()) {
        if (m.find("the heaps cannot grow") == std::string::npos) CHECK_MESSAGE(false, m);
    }
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

TEST_CASE("a tile that finds no room after a pass placed its range is not built again for that range's going back") {
    // The probe's pass first, its range within the heaps' 1 KiB, then the buildings', whose walls do not fit: the tile
    // fails with the probe's range placed, which goes back to the heaps at once and not as a free. Retired as a tile
    // let go of, its going back was the room the tile was tried again for, and it was built again and again (Alkmaar's
    // L13 tile 13/4205/2681 from 5 km, its 17.8 MB of walls, every other frame at rest).
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    constexpr std::array<std::string_view, 1> buildings{"buildings"};
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<BuildProbe>());
    for (std::unique_ptr<frame::Pass>& p : frame::make_passes(buildings)) passes.push_back(std::move(p));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    frame::FrameBuilder& fb = **builder;
    auto world =
        scene::World::create(*session->device, fb.passes(),
                             {.workers = 1, .heaps = {.initial = 1024, .total = 1024}, .sun = {.enabled = false}});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    const std::string path =
        test::building::write_pack(test::building::tile(), test::building::tile_features, "no-room-placed-test");
    auto added = w.store().add({.id = "synthetic", .kind = tiles::PackKind::bundled, .path = path});
    ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    style::CameraState camera = home();
    camera.latitude = 52.37422;
    camera.longitude = 4.88486;
    camera.distance = 260.0;
    fb.set_inputs({.camera = camera, .scene = &w});
    // each frame's retired ranges freed after it, as the heaps' globals do as a frame is recorded
    const auto frames = [&](std::uint64_t first, std::uint64_t last) {
        for (std::uint64_t n = first; n <= last; ++n) {
            ATLAS_REQUIRE(fb.derive(n, 0, nullptr));
            w.update(fb.state());
            w.residency().wait_idle();
            w.heaps()->bound(n);
            w.heaps()->collect(n);
        }
    };
    frames(1, 3);
    const scene::ResidencyStats tried = w.residency().stats();
    CHECK(tried.waiting >= 1);
    // each built once (retired, the probe's range was taken for a free and the tile built again)
    CHECK(tried.failed == tried.waiting);
    CHECK(tried.resident == 0);
    CHECK(w.heaps()->stats().total_used() == 0);
    frames(4, 20);
    CHECK(w.residency().stats().failed == tried.failed); // not built again, frame after frame
    for (const std::string& m : session->take_messages()) CHECK_MESSAGE(false, m);
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

TEST_CASE("the sun's scene of each pack marches to that pack's own tallest solid, though no pack has an identity") {
    // The APK's packs come with no identity (all zeros): two of them at one level are still two packs to the sun, so
    // the lower pack's tallest solid is never the taller pack's march (sun::Grid holds a scene to its tallest).
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    constexpr std::array<std::string_view, 1> buildings{"buildings"};
    auto builder = frame::FrameBuilder::create(*session->device, *cache, frame::make_passes(buildings));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    frame::FrameBuilder& fb = **builder;
    std::atomic<double> now{0}; // the world's clock, read on its workers' threads too
    auto world = scene::World::create(*session->device, fb.passes(),
                                      {.workers = 1, .sun = {.threads = 2}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    const std::string low =
        test::building::write_pack(test::building::tile(), test::building::tile_features, "sun-low");
    const std::string tall =
        test::building::write_pack(test::building::melt_tile(), test::building::melt_features, "sun-tall");
    style::CameraState camera = home();
    camera.latitude = 52.37422;
    camera.longitude = 4.88486;
    camera.distance = 260.0;
    fb.set_inputs({.camera = camera, .scene = &w});
    std::uint64_t n = 0;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            ++n;
            now = static_cast<double>(n) * 0.016;
            ATLAS_REQUIRE(fb.derive(n, 0, nullptr));
            w.update(fb.state());
            w.residency().wait_idle();
            if (w.sun() != nullptr) w.sun()->wait_idle();
        }
    };
    // The lower pack's scene first, then the taller one's in its place, both with the zero identity.
    ATLAS_REQUIRE(w.sun() != nullptr);
    auto added = w.store().add({.id = "low", .kind = tiles::PackKind::bundled, .path = low});
    ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    frames(6);
    const std::uint64_t first = w.sun()->stats().scenes;
    CHECK(first >= 1);
    CHECK(w.store().remove("low"));
    added = w.store().add({.id = "tall", .kind = tiles::PackKind::bundled, .path = tall});
    ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    frames(6);
    CHECK(w.sun()->stats().scenes > first); // the taller pack's scene built, its grid held to its own tower
    for (const std::string& m : session->take_messages()) CHECK_MESSAGE(false, m);
    std::error_code ignored;
    std::filesystem::remove(low, ignored);
    std::filesystem::remove(tall, ignored);
}

TEST_CASE("the world builds the cover's tiles on its workers, draws their visible cells and lets them go") {
    const std::string dir = environment("ATLAS_TILES_DIR");
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the world is not checked over the bundled packs here");
        return;
    }
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    auto owned = std::make_unique<BuildProbe>();
    const BuildProbe* probe = owned.get();
    passes.push_back(std::move(owned));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0}; // the world's clock, read on its workers' threads too
    std::atomic<int> wakes{0};  // before the world: its threads call the wake until it is gone
    auto world = scene::World::create(*session->device, (*builder)->passes(),
                                      {.workers = 3, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    w.set_wake([&wakes] { wakes.fetch_add(1); });
    for (const char* name : {"amsterdam", "grachten"}) {
        const std::filesystem::path path = std::filesystem::path(dir) / (std::string(name) + ".atlas");
        // set, the folder must hold the pack (CI sets it only where it does): one missing fails, not skips
        ATLAS_REQUIRE(std::filesystem::exists(path), "ATLAS_TILES_DIR has no " << path.string());
        auto added = w.store().add({.id = name, .kind = tiles::PackKind::bundled, .path = path.string()});
        ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    }
    (*builder)->set_inputs({.camera = home(), .scene = &w});

    // A few frames: the first asks, the workers build, the next ones take and draw.
    std::size_t drawn = 0;
    for (std::uint64_t n = 1; n <= 40 && drawn == 0; ++n) {
        now = static_cast<double>(n) * 0.016;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
        w.residency().wait_idle();
        drawn = w.cover()->tiles().size();
    }
    ATLAS_REQUIRE(w.active() != nullptr, "no pack holds the Westerkerk home's target");
    CHECK(w.active()->id == "amsterdam"); // the store's order: the bundled Westerkerk before the canal ring
    const frame::FrameState& state = (*builder)->state();
    ATLAS_REQUIRE(state.placed.has_value());
    CHECK_MESSAGE(state.placed->view().has_value(), "the home view snaps onto the living map's view");
    if (state.placed->view()) MESSAGE("snapped onto " << std::string(*state.placed->view()));
    CHECK(drawn > 0);
    CHECK(probe->built.load() > 0);
    // Each tile published woke the frame loop (and each tile's sun bits), and the frame that first draws them fades
    // them in.
    CHECK(wakes.load() >= probe->built.load());
    CHECK(w.animating());
    CHECK(w.items()->live() > 0);
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        CHECK(t.drawn != nullptr);
        CHECK(t.cells != 0);
        CHECK(t.drawn->passes.size() == 1);
        CHECK(t.drawn->passes[0].ranges[0].size > 0);
        CHECK(t.fade >= 0.0F);
    }
    // The pass's CPU-side data, as its stage T kept it: a first vertex per item, counted in the tile's native bytes.
    std::size_t native = 0;
    std::weak_ptr<const void> one_kept;
    for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
        const scene::PassTile& p = t->passes[0];
        const auto* kept = p.cpu_as<FirstVertices>();
        ATLAS_REQUIRE(kept != nullptr, "the probe kept its tile's first vertices");
        CHECK(kept->xz.size() == 2 * t->items.size());
        for (std::size_t i = 0; i < t->items.size(); ++i) CHECK(kept->xz[2 * i] == t->items[i].x);
        CHECK(p.cpu_bytes >= kept->xz.size() * sizeof(double));
        CHECK(t->native_bytes >= p.cpu_bytes + (t->items.size() * sizeof(scene::ItemSpec)));
        native += t->native_bytes;
        one_kept = p.cpu;
    }
    CHECK(w.residency().stats().native_bytes == native);
    MESSAGE(w.residency().resident().size() << " resident tiles hold " << native << " native bytes");
    // The workers are woken by a want that queued a tile, and by no other (ENGINE.md's audit, B1: every frame woke them
    // all before): the frames' wants at the same camera, once its tiles are built, wake none.
    {
        const scene::ResidencyStats first = w.residency().stats();
        CHECK(first.wakes >= 1);
        CHECK(first.wakes <= first.requested);
        scene::ResidencyStats before = first;
        for (std::uint64_t n = 41; n <= 60; ++n) {
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
            w.residency().wait_idle();
            const scene::ResidencyStats after = w.residency().stats();
            // a want woke them only where it asked for a tile (top-ups and the stand-ins' passes among them)
            CHECK(after.wakes - before.wakes <= after.requested - before.requested);
            before = after;
        }
        const scene::ResidencyStats still = w.residency().stats();
        MESSAGE(std::format("{} wants woke the workers for {} tiles asked; {} more over 20 frames at the same camera",
                            first.wakes, first.requested, still.wakes - first.wakes));
        CHECK(still.wakes - first.wakes <= still.requested - first.requested);
    }

    // The sun: its scene the resident tiles and their halo, its bits published, every drawn tile's texels in the frame
    // slot's half of its buffer, as BitTiles gives them. The tiles were drawn before their first bits, by day, so the
    // bits fade in from by day over 300 ms from their publication: at the time they came (the clock has stood still
    // since), every sample lit in G, the bits in R, at weight 0.
    REQUIRE(w.sun() != nullptr);
    w.sun()->wait_idle();
    ATLAS_REQUIRE((*builder)->derive(61, 0, nullptr));
    w.update((*builder)->state());
    // a tile's texels in the frame slot's half: its bits at weight 0 from by day
    const auto from_day = [&w](const scene::CoverTile& t) {
        std::vector<std::uint32_t> want;
        sun::texels_of({.now = t.sun->now,
                        .before = std::make_shared<const sun::TileBits>(sun::by_day(*t.sun->now)),
                        .weight = 0.0},
                       want);
        const std::span<const std::byte> bytes = w.sun()->buffer().bytes();
        return bytes.size() >= (std::size_t{t.sun_base} * 8) + (want.size() * 4) &&
               std::memcmp(bytes.data() + (std::size_t{t.sun_base} * 8), want.data(), want.size() * 4) == 0;
    };
    std::size_t first_light = 0;
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        if (t.drawn->key.z != t.key.z || !t.sun || t.sun_weight >= 1.0F) continue;
        CHECK(t.sun_weight == 0.0F);
        REQUIRE(t.sun_base != scene::no_sun);
        CHECK(from_day(t));
        ++first_light;
    }
    CHECK(first_light > 0);
    // Bits lost mid-fade (the sun off, or held) and back a second on fade in anew from their return, drawn by day
    // meanwhile: at weight 0 again, not whole at once as the fade they cut short would have them.
    w.sun()->hold(true);
    ATLAS_REQUIRE((*builder)->derive(61, 1, nullptr));
    w.update((*builder)->state());
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        if (t.drawn->key.z == t.key.z) CHECK_FALSE(t.sun.has_value());
    }
    now += 1.0;
    w.sun()->hold(false);
    ATLAS_REQUIRE((*builder)->derive(61, 0, nullptr));
    w.update((*builder)->state());
    std::size_t again = 0;
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        if (t.drawn->key.z != t.key.z) continue;
        REQUIRE(t.sun.has_value());
        CHECK(t.sun_weight == 0.0F);
        REQUIRE(t.sun_base != scene::no_sun);
        CHECK(from_day(t));
        ++again;
    }
    CHECK(again >= first_light);
    now += 1.0; // past every fade
    ATLAS_REQUIRE((*builder)->derive(61, 1, nullptr));
    w.update((*builder)->state());
    const scene::SunStats sun_stats = w.sun()->stats();
    CHECK(sun_stats.scenes >= 1);
    CHECK(sun_stats.runs >= 1);
    CHECK(sun_stats.tiles >= w.residency().resident().size());
    std::size_t lit_tiles = 0;
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        if (t.drawn->key.z != t.key.z) continue; // a stand-in ancestor has no bits
        if (!t.sun) {
            FAIL("a drawn tile without its sun bits after the sun went idle");
            continue;
        }
        REQUIRE(t.sun_base != scene::no_sun);
        CHECK(t.sun_weight == 1.0F);
        std::vector<std::uint32_t> want;
        REQUIRE(w.sun()->bits().texels(t.drawn->key, now, want).has_value());
        const std::span<const std::byte> bytes = w.sun()->buffer().bytes();
        REQUIRE(bytes.size() >= (std::size_t{t.sun_base} * 8) + (want.size() * 4));
        // Frame slot 1: the second half.
        CHECK(t.sun_base >= w.sun()->capacity());
        CHECK(std::memcmp(bytes.data() + (std::size_t{t.sun_base} * 8), want.data(), want.size() * 4) == 0);
        CHECK(want.size() == 2 * ((std::size_t{t.sun->now->count} + 31) / 32)); // a texel per 32 samples
        ++lit_tiles;
    }
    CHECK(lit_tiles > 0);
    MESSAGE("the sun: " << sun_stats.scenes << " scene(s) of " << sun_stats.tiles << " tiles (" << sun_stats.resident
                        << " resident) in " << sun_stats.scene_ms << " ms, " << sun_stats.runs << " run(s), "
                        << w.sun()->stats().texels << " texels this frame for " << lit_tiles << " drawn tiles, "
                        << first_light << " of them faded in from by day, " << again << " again after a hold");
    // Later frames: the fade completes, nothing more is asked for the same view.
    for (std::uint64_t n = 41; n <= 60; ++n) {
        now = static_cast<double>(n) * 0.016;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
        w.residency().wait_idle();
    }
    for (const scene::CoverTile& t : w.cover()->tiles()) CHECK(t.fade == 1.0F);
    CHECK(w.cover()->missing() == 0);
    CHECK_FALSE(w.animating()); // the fades are over: the frame loop may rest
    // These frames are at rest, so the item table has room for one and a half times the rows the view's plan holds
    // at the least (World::reserve_items makes room for twice them when it has less: a tile's rows arriving in a pinch
    // from here grow no column), and frames at rest with the room there make none. This view's few rows may have room
    // enough from the adds' own doublings, and then no reserve is made at all.
    CHECK(2 * w.items()->capacity() >= 3 * w.items()->live());
    {
        const std::uint64_t made = w.items_reserves();
        const std::uint64_t growths = w.items()->growths();
        for (std::uint64_t n = 0; n < 3; ++n) {
            ATLAS_REQUIRE((*builder)->derive(61, n % 2, nullptr));
            w.update((*builder)->state());
            CHECK(w.items_reserve_ms() == 0.0);
        }
        CHECK(w.items_reserves() == made);
        CHECK(w.items()->growths() == growths);
        MESSAGE("the item table: " << w.items()->live() << " rows live, room for " << w.items()->capacity()
                                   << ", made in " << made << " reserve(s) at rest, " << growths << " growths in all");
    }
    const auto sun = w.residency().sun_tiles("amsterdam");
    CHECK(sun.size() >= w.residency().resident().size() / 2);
    MESSAGE(w.tiles_line() << "; " << w.cover()->tiles().size() << " drawn, " << w.items()->live()
                           << " items, the sun's scene " << sun.size() << " tiles");

    // The camera leaves for nowhere (mid-Atlantic): no pack holds it, and after the forget time every tile goes.
    style::CameraState away = home();
    away.latitude = 40.0;
    away.longitude = -30.0;
    (*builder)->set_inputs({.camera = away, .scene = &w});
    for (std::uint64_t n = 62; n <= 65; ++n) {
        now = 100.0 + static_cast<double>(n);
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
    }
    CHECK(w.active() == nullptr);
    CHECK(w.cover()->tiles().empty());
    // Every tile went, and its CPU-side data with it.
    CHECK(w.residency().resident().empty());
    CHECK(w.residency().stats().native_bytes == 0);
    CHECK(one_kept.expired());
    (void)session->take_messages();
}

TEST_CASE("a tile of the sun's halo that comes resident gets its bits, though the sun's scene keeps its tiles") {
    const std::string dir = environment("ATLAS_TILES_DIR");
    const std::filesystem::path path = std::filesystem::path(dir) / "amsterdam.atlas";
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR has no Westerkerk: the sun's halo is not checked over the bundled packs here");
        return;
    }
    // set, the folder must hold the pack (CI sets it only where it does): one missing fails, not skips
    ATLAS_REQUIRE(std::filesystem::exists(path), "ATLAS_TILES_DIR has no " << path.string());
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<BuildProbe>());
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0}; // the world's clock, read on its workers' threads too
    auto world = scene::World::create(*session->device, (*builder)->passes(),
                                      {.workers = 3, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    auto added = w.store().add({.id = "amsterdam", .kind = tiles::PackKind::bundled, .path = path.string()});
    ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));

    // The Westerkerk's tile and the one north of it, of the pack's three (the third west of the Westerkerk's), whose
    // features reach within a few hundred metres of the Westerkerk, so each lies in the halo of every other.
    const tiles::TileKey alone{14, 8414, 5384};
    const tiles::TileKey beside{14, 8414, 5383};
    auto pack = test::open_pack(path.string());
    ATLAS_REQUIRE(pack.has_value(), tiles::describe(pack.error()));
    const std::size_t tiles_of_pack = pack->chunks().chunks().size();
    REQUIRE(pack->chunks().find(alone) != nullptr);
    REQUIRE(pack->chunks().find(beside) != nullptr);
    // straight down from 300 m, the ground in view a few hundred metres across, at 4.888° E: 620 m south of the two
    // tiles' edge, the Westerkerk's tile alone in view, then on the edge, the two of them
    const double edge = 1e-7 * tiles::row_edge(beside.z, beside.y + 1);
    const auto above = [](double latitude, double longitude) {
        style::CameraState c = home();
        c.latitude = latitude;
        c.longitude = longitude;
        c.bearing = 0.0;
        c.pitch = 0.0;
        c.distance = 300.0;
        return c;
    };
    std::uint64_t n = 0;
    const auto settle = [&](const style::CameraState& camera) {
        (*builder)->set_inputs({.camera = camera, .scene = &w});
        for (int i = 0; i < 20; ++i) {
            now = static_cast<double>(++n) * 0.016;
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
            w.residency().wait_idle();
            if (w.sun() != nullptr) w.sun()->wait_idle();
        }
        // the frame after the sun went idle takes what it published
        now = static_cast<double>(++n) * 0.016;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
    };
    const auto drawn = [&w](const tiles::TileKey& key) {
        return std::ranges::any_of(w.cover()->tiles(), [&](const scene::CoverTile& t) { return t.drawn->key == key; });
    };
    const auto resident = [&w] {
        std::vector<tiles::TileKey> out;
        for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) out.push_back(t->key);
        return out;
    };

    // The Westerkerk's tile alone, resident with its bits; the others in its halo, its scene's tiles, but no bits made
    // for them, as none is resident.
    settle(above(edge - (620.0 / 110540.0), 4.888));
    REQUIRE(w.sun() != nullptr);
    REQUIRE(drawn(alone));
    CHECK_FALSE(drawn(beside));
    const std::vector<tiles::TileKey> first = resident();
    CHECK(std::ranges::find(first, beside) == first.end());
    CHECK(w.residency().sun_tiles("amsterdam").size() == tiles_of_pack);
    CHECK(w.sun()->bits().view(alone, now).has_value());
    CHECK_FALSE(w.sun()->bits().view(beside, now).has_value());
    const scene::SunStats asked = w.sun()->stats();
    CHECK(asked.tiles == tiles_of_pack);

    // Then the edge it shares with the tile north of it: that tile resident at the level its halo took it at, so the
    // sun's scene keeps its tiles (not built again), and its bits made all the same, as for every tile drawn.
    settle(above(edge, 4.888));
    REQUIRE(drawn(alone));
    REQUIRE(drawn(beside));
    const std::vector<tiles::TileKey> second = resident();
    CHECK(std::ranges::find(second, beside) != second.end());
    const scene::SunStats again = w.sun()->stats();
    CHECK(again.scenes == asked.scenes);
    CHECK(again.runs > asked.runs);
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        if (t.drawn->key.z != t.key.z) continue; // a stand-in ancestor has no bits
        CHECK_MESSAGE(t.sun.has_value(), std::format("{}/{}/{} drawn without its sun bits after the sun went idle",
                                                     t.key.z, t.key.x, t.key.y));
    }
    // The tile made whole as it came resident (its solids alone while it was the halo's) has the bits a scene built
    // with it resident from the start gives it, to the bit, and so has the other: the sun left out and drawn again
    // builds that scene.
    CHECK(again.wholes == asked.wholes + 1);
    const auto words = [&w, &now](const tiles::TileKey& k) {
        const auto v = w.sun()->bits().view(k, now.load());
        return v ? v->now->words : std::vector<std::uint64_t>{};
    };
    const std::vector<std::uint64_t> made_whole = words(beside);
    const std::vector<std::uint64_t> alone_bits = words(alone);
    REQUIRE(!made_whole.empty());
    REQUIRE(!alone_bits.empty());
    style::CameraState out = above(edge, 4.888);
    out.parts = style::camera_part::sun;
    settle(out);
    CHECK_FALSE(w.sun()->bits().view(beside, now).has_value());
    settle(above(edge, 4.888));
    CHECK(w.sun()->stats().scenes > again.scenes);
    CHECK(words(beside) == made_whole);
    CHECK(words(alone) == alone_bits);
    MESSAGE(std::format("the sun's scene {} tiles, built {} time(s), {} then {} run(s); {} then {} resident",
                        again.tiles, again.scenes, asked.runs, again.runs, first.size(), second.size()));
    (void)session->take_messages();
}

TEST_CASE("a fling's landing asks for its tiles after the frame's own, in the prefetch lane (gain 26)") {
    const std::string dir = environment("ATLAS_TILES_DIR");
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR has no canal ring: the landing is not checked over the bundled packs here");
        return;
    }
    // set, the folder must hold the pack (CI sets it only where it does): one missing fails, not skips
    ATLAS_REQUIRE(std::filesystem::exists(std::filesystem::path(dir) / "grachten.atlas"),
                  "ATLAS_TILES_DIR has no " << (std::filesystem::path(dir) / "grachten.atlas").string());
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<BuildProbe>());
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0};
    auto world =
        scene::World::create(*session->device, (*builder)->passes(),
                             {.workers = 3, .sun = {.enabled = false}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    auto added = w.store().add({.id = "grachten",
                                .kind = tiles::PackKind::bundled,
                                .path = (std::filesystem::path(dir) / "grachten.atlas").string()});
    ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    w.set_active("grachten");
    style::CameraState camera = home();
    camera.flags = 0; // moving: a fling under way
    (*builder)->set_inputs({.camera = camera, .scene = &w});
    const auto frame = [&](std::uint64_t n) {
        now = static_cast<double>(n) * 0.016;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
    };
    std::uint64_t n = 1;
    for (; n <= 40 && w.cover()->tiles().empty(); ++n) {
        frame(n);
        w.residency().wait_idle();
    }
    ATLAS_REQUIRE(!w.cover()->tiles().empty(), "the canal ring drew nothing at the home");
    const std::vector<scene::Request> own(w.asked().begin(), w.asked().end());
    // The landing a tile's width east (an L14 tile is about 1.5 km across here), the same bearing, pitch and distance.
    const double kx = 111320.0 * pymath::cos(pymath::radians(camera.latitude));
    w.set_landing(scene::World::Landing{.latitude = camera.latitude,
                                        .longitude = camera.longitude + (1600.0 / kx),
                                        .bearing = camera.bearing,
                                        .pitch = camera.pitch,
                                        .distance = camera.distance});
    frame(n++);
    const std::span<const scene::Request> wanted = w.asked();
    REQUIRE(wanted.size() >= own.size());
    // the frame's own first, as before
    bool same = true;
    for (std::size_t i = 0; i < own.size(); ++i)
        same = same && wanted[i].key == own[i].key && wanted[i].lane == own[i].lane;
    CHECK(same);
    std::vector<tiles::TileKey> landing;
    for (std::size_t i = own.size(); i < wanted.size(); ++i) {
        CHECK(wanted[i].lane == scene::Lane::prefetch);
        CHECK(wanted[i].priority > 2.0);
        landing.push_back(wanted[i].key);
    }
    MESSAGE(std::format("the home wants {} tiles; the landing adds {}", own.size(), landing.size()));
    REQUIRE_MESSAGE(!landing.empty(), "the landing's view sees no tile the home's does not");
    w.residency().wait_idle();
    frame(n++);
    std::size_t built = 0;
    for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
        if (std::ranges::find(landing, t->key) != landing.end()) ++built;
    }
    CHECK(built == landing.size()); // built ahead, though no frame has drawn them yet
    // The fling over: no more landing, nothing more asked beyond the frame's own.
    w.set_landing(std::nullopt);
    frame(n++);
    for (const scene::Request& r : w.asked()) CHECK_FALSE((r.lane == scene::Lane::prefetch && r.priority > 2.0));
    (void)session->take_messages();
}

TEST_CASE("a coarser pack is drawn around the active one, its items in the frame drawn and masked inside its box") {
    const std::string dir = environment("ATLAS_TILES_DIR");
    const std::filesystem::path westerkerk = std::filesystem::path(dir) / "amsterdam.atlas";
    const std::filesystem::path canals = std::filesystem::path(dir) / "grachten.atlas";
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR has no canal ring's pack: the coarser pack is not checked here");
        return;
    }
    // set, the folder must hold the pack (CI sets it only where it does): one missing fails, not skips
    ATLAS_REQUIRE(std::filesystem::exists(canals), "ATLAS_TILES_DIR has no " << canals.string());
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<BuildProbe>());
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0}; // the world's clock, read on its workers' threads too
    auto world = scene::World::create(
        *session->device, (*builder)->passes(),
        {.workers = 3, .clock = [&now] { return now.load(); }}); // the sun on: the canal ring's lane too
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    for (const auto& [id, path] : {std::pair{"amsterdam", westerkerk}, std::pair{"grachten", canals}}) {
        auto added = w.store().add({.id = id, .kind = tiles::PackKind::bundled, .path = path.string()});
        ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    }
    // The Westerkerk active, the canal ring around it the world's own choice (the smallest pack whose box holds the
    // Westerkerk's, as the app's map has it), from higher up so both packs' tiles are in view.
    w.set_active("amsterdam");
    w.set_coarser_enclosing(true);
    style::CameraState c = home();
    c.distance = 1600.0;
    c.flags = 0;
    (*builder)->set_inputs({.camera = c, .scene = &w});
    for (std::uint64_t n = 1; n <= 60; ++n) {
        now = static_cast<double>(n) * 0.016;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
        w.residency().wait_idle();
    }
    ATLAS_REQUIRE(w.active() != nullptr);
    ATLAS_REQUIRE(w.coarser() != nullptr);
    CHECK(w.coarser()->id == "grachten");
    // A pack named comes first: the active one itself is none, the canal ring named is the canal ring.
    const auto one_frame = [&](std::uint64_t n) {
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
    };
    w.set_coarser("amsterdam");
    one_frame(61);
    CHECK(w.coarser() == nullptr);
    w.set_coarser("grachten");
    one_frame(62);
    ATLAS_REQUIRE(w.coarser() != nullptr);
    CHECK(w.coarser()->id == "grachten");
    ATLAS_REQUIRE(w.mask().has_value());
    const tiles::GridBox mask = *w.mask();
    // Both packs' tiles are drawn; none of the canal ring's lies wholly inside the Westerkerk's box.
    std::size_t active_tiles = 0;
    std::size_t coarser_tiles = 0;
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        if (t.drawn->pack == "amsterdam") {
            ++active_tiles;
            continue;
        }
        ++coarser_tiles;
        const tiles::GridBox& b = t.drawn->reach.box;
        CHECK_FALSE((b.south >= mask.south && b.north <= mask.north && b.west >= mask.west && b.east <= mask.east));
    }
    CHECK(active_tiles > 0);
    CHECK(coarser_tiles > 0);
    // The canal ring's items: their points their tiles' own, their place mapping them into the frame drawn (the
    // Westerkerk's) as view::convert does, to rounding; masked where their reference point is inside.
    const view::GroundFrame drawn = w.frames().current().value_or(view::GroundFrame{});
    const tiles::Frame& cf = w.coarser()->pack.head()->frame;
    const std::span<const scene::ItemPlace> places = w.items()->places();
    const std::span<const std::uint32_t> place = w.items()->place();
    std::size_t masked = 0;
    std::size_t shown = 0;
    std::size_t converted = 0;
    for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
        for (std::size_t i = 0; i < t->rows.size(); ++i) {
            const scene::ItemSpec& spec = t->items[i];
            const std::uint32_t row = t->rows[i];
            const bool is_masked = (w.items()->flags()[row] & scene::item_flag::masked) != 0;
            const scene::ItemPlace& at = places[place[row]];
            CHECK(w.items()->x()[row] == spec.x);
            CHECK(w.items()->z()[row] == spec.z);
            if (t->pack == "amsterdam") {
                CHECK_FALSE(is_masked);
                CHECK(at.x(spec.x) == spec.x); // the frame drawn's place moves nothing
                CHECK(at.z(spec.z) == spec.z);
                continue;
            }
            const bool inside = spec.cut_x >= cf.x(mask.west) && spec.cut_x <= cf.x(mask.east) &&
                                spec.cut_z >= cf.z(mask.north) && spec.cut_z <= cf.z(mask.south);
            CHECK(is_masked == inside);
            (inside ? masked : shown) += 1;
            const view::Vec3 p = view::convert(t->frame, drawn, {spec.x, spec.y, spec.z});
            CHECK(std::abs(at.x(spec.x) - p.x) < 1e-6);
            CHECK(std::abs(at.z(spec.z) - p.z) < 1e-6);
            converted += (at.x(spec.x) != spec.x) ? 1U : 0U;
        }
    }
    CHECK(masked > 0);
    CHECK(shown > 0);
    CHECK(converted > 0); // the two packs' frames differ
    // The ranks never draw a masked item.
    const std::optional<view::View>& frame_view = (*builder)->state().view;
    if (!frame_view) {
        FAIL("the frame has no view");
        return;
    }
    frame::Selectors selectors;
    frame::Ranks ranks;
    ranks.update(*w.items(), frame_view->camera(), selectors);
    std::size_t drawn_masked = 0;
    for (std::uint32_t row = 0; row < w.items()->rows(); ++row) {
        if (w.items()->alive(row) && (w.items()->flags()[row] & scene::item_flag::masked) != 0 &&
            ranks.first_slot()[row] != frame::Ranks::none) {
            ++drawn_masked;
        }
    }
    CHECK(drawn_masked == 0);
    MESSAGE(active_tiles << " of the Westerkerk's tiles and " << coarser_tiles << " of the canal ring's drawn; of the "
                         << "canal ring's items " << masked << " masked inside the Westerkerk's box, " << shown
                         << " drawn, every one in the Westerkerk's frame");
    // The canal ring has its own sun lane: once its scene is built and its bucket run, every tile of it the cover draws
    // at its finest zoom has its bits, as the Westerkerk's do.
    REQUIRE(w.sun() != nullptr);
    w.sun()->wait_idle();
    one_frame(63);
    std::size_t ring_lit = 0;
    std::size_t ring_drawn = 0;
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        if (t.drawn->pack != "grachten" || t.drawn->key.z != w.coarser()->pack.head()->levels[0]) continue;
        ++ring_drawn;
        if (t.sun && t.sun_base != scene::no_sun) ++ring_lit;
    }
    MESSAGE(ring_lit << " of the canal ring's " << ring_drawn << " drawn tiles have their sun bits");
    CHECK(ring_drawn > 0);
    CHECK(ring_lit == ring_drawn);
    // Without the coarser pack (none named, none chosen), its tiles go from the cover and its items' masks with them.
    w.set_coarser({});
    w.set_coarser_enclosing(false);
    ATLAS_REQUIRE((*builder)->derive(61, 0, nullptr));
    w.update((*builder)->state());
    for (const scene::CoverTile& t : w.cover()->tiles()) CHECK(t.drawn->pack == "amsterdam");
    for (std::uint32_t row = 0; row < w.items()->rows(); ++row) {
        if (w.items()->alive(row)) CHECK((w.items()->flags()[row] & scene::item_flag::masked) == 0);
    }
    (void)session->take_messages();
}

TEST_CASE("a pass whose parts are all left out builds nothing of a tile, and is built onto the resident tiles drawn as "
          "one comes back, each drawn throughout under its handle (ENGINE.md's parts)") {
    const std::string dir = environment("ATLAS_TILES_DIR");
    const std::filesystem::path westerkerk = std::filesystem::path(dir) / "amsterdam.atlas";
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR has no Westerkerk's pack: the parts' stage T is not checked here");
        return;
    }
    // set, the folder must hold the pack (CI sets it only where it does): one missing fails, not skips
    ATLAS_REQUIRE(std::filesystem::exists(westerkerk), "ATLAS_TILES_DIR has no " << westerkerk.string());
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    // the ground's stand-in (every part: always built) and the trees' (built only while the trees are drawn)
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<BuildProbe>());
    auto owned = std::make_unique<BuildProbe>(style::camera_part::trees, "tree probe");
    const BuildProbe* trees = owned.get();
    passes.push_back(std::move(owned));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0}; // the world's clock, read on its workers' threads too
    auto world =
        scene::World::create(*session->device, (*builder)->passes(),
                             {.workers = 3, .sun = {.enabled = false}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    auto added = w.store().add({.id = "amsterdam", .kind = tiles::PackKind::bundled, .path = westerkerk.string()});
    ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    style::CameraState c = home();
    c.parts = style::camera_part::trees;
    (*builder)->set_inputs({.camera = c, .scene = &w});
    std::uint64_t n = 0;
    const auto frame = [&] {
        ++n;
        now = static_cast<double>(n) * 0.016;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
    };
    for (int k = 0; k < 40 && w.cover()->tiles().empty(); ++k) {
        frame();
        w.residency().wait_idle();
    }
    for (int k = 0; k < 20; ++k) { // nothing more asked
        frame();
        w.residency().wait_idle();
    }
    now = now + 1.0; // past every fade
    frame();
    ATLAS_REQUIRE(!w.cover()->tiles().empty(), "the Westerkerk home drew no tile");
    CHECK(w.cover()->missing() == 0);

    // The trees left out: their pass ran for no tile, holds no range, data or item of any; the ground's did for each.
    const auto runs = [&w](std::size_t pass) { return w.residency().pass_times().at(pass + 1).second; };
    CHECK(runs(0) > 0);
    CHECK(runs(1) == 0);
    CHECK(trees->built.load() == 0);
    CHECK(w.residency().wanted() == 1U);
    std::size_t ground_items = 0;
    for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
        CHECK(scene::Residency::among(t->built, 0));
        CHECK_FALSE(scene::Residency::among(t->built, 1));
        CHECK(std::ranges::none_of(t->passes[1].ranges, [](const scene::HeapRange& r) { return r.size > 0; }));
        CHECK(t->passes[1].cpu == nullptr);
        REQUIRE(t->item_runs.size() == 2);
        CHECK(t->item_runs[1].second == 0U);
        CHECK(t->items.size() == t->item_runs[0].second);
        ground_items += t->items.size();
    }
    CHECK(ground_items > 0);
    CHECK(w.items()->live() == ground_items);
    // what the cover draws: each tile's key, handle and ground range
    struct Drawn {
        std::uint64_t key = 0;
        std::uint32_t handle = 0;
        scene::HeapRange ground;
    };
    std::vector<Drawn> drawn;
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        drawn.push_back(
            {.key = t.drawn->key.packed(), .handle = t.drawn->handle, .ground = t.drawn->passes[0].ranges[0]});
    }
    const std::size_t resident = w.residency().resident().size();

    // The trees back: each tile drawn is built for them alone, onto it, and every frame meanwhile draws each tile it
    // drew, under its handle, whole (its fade over), its ground's range the same, none missing. Each tile's trees fade
    // in on it from nothing from the first frame that draws them, over the tile's fade time, never at once: none of
    // them at that frame, never more than their fade since, all of them at its end; the tile's own range of the dither
    // and its ground's as they were (ENGINE.md's parts).
    constexpr double fade_seconds = 0.18; // the world's tiles' (CoverInputs::fade_seconds)
    struct Back {
        int frames = 0;        // until no tile drawn lacks them nor fades them in
        int first = 0;         // the frame that first drew a tile's trees
        std::size_t faded = 0; // tiles drawn whose trees faded in from nothing to all of their range
        float first_most = 0;  // the most of a tile's range its trees took at their first frame
        std::size_t ahead = 0; // draws of a tile's trees at more than their fade since their first frame
    };
    const auto back_on = [&] {
        Back out;
        c.parts = 0;
        (*builder)->set_inputs({.camera = c, .scene = &w});
        std::unordered_map<std::uint32_t, double> first; // by handle: when its trees were first drawn
        std::unordered_map<std::uint32_t, float> last;   // and how much of its range they took the frame before
        bool busy = true;
        for (int k = 0; k < 80 && busy; ++k) {
            frame();
            ++out.frames;
            const double t = now.load();
            CHECK(w.cover()->missing() == 0);
            bool topped = false;
            for (const Drawn& d : drawn) {
                const auto it = std::ranges::find_if(w.cover()->tiles(), [&d](const scene::CoverTile& e) {
                    return e.drawn->key.packed() == d.key && e.drawn->handle == d.handle;
                });
                if (it == w.cover()->tiles().end()) {
                    FAIL("a tile drawn before left the frame while its trees were built");
                    continue;
                }
                CHECK(it->fade == 1.0F);
                CHECK(it->drawn->passes[0].ranges[0].offset == d.ground.offset);
                CHECK(it->drawn->passes[0].ranges[0].size == d.ground.size);
                CHECK(it->place.offset.w == 0.0F);
                CHECK(it->place.scale.w == 1.0F);
                CHECK(w.cover()->dither(*it, 0) == std::array{0.0F, 1.0F});
                if (!scene::Residency::among(it->drawn->built, 1)) continue; // its top-up not taken yet
                topped = topped || it->topped != 0U;
                const std::array<float, 2> range = w.cover()->dither(*it, 1);
                CHECK(range[0] == 0.0F);
                const auto [at, came] = first.try_emplace(d.handle, t);
                if (came) {
                    if (out.first == 0) out.first = out.frames;
                    out.first_most = std::max(out.first_most, range[1]);
                    CHECK(range[1] == 0.0F); // none of them at their first frame
                    CHECK(((it->topped >> 1U) & 1U) != 0U);
                } else {
                    CHECK(range[1] >= last[d.handle]); // never back
                }
                const auto most = static_cast<float>((t - at->second) / fade_seconds) + 1e-5F;
                if (range[1] > most) ++out.ahead;
                CHECK(range[1] <= most);
                if (range[1] == 1.0F && last[d.handle] < 1.0F && !came) ++out.faded;
                last[d.handle] = range[1];
            }
            if (topped) {
                CHECK(w.cover()->dithers());
                CHECK(w.cover()->fading());
            }
            w.residency().wait_idle();
            busy = std::ranges::any_of(w.cover()->tiles(), [&w](const scene::CoverTile& e) {
                return w.residency().lacks(*e.drawn) || e.topped != 0U;
            });
        }
        CHECK_FALSE(busy);
        CHECK(out.faded == drawn.size());
        CHECK(out.ahead == 0U);
        CHECK_FALSE(w.cover()->dithers());
        CHECK_FALSE(w.cover()->fading());
        return out;
    };
    const Back once = back_on();
    CHECK(w.residency().wanted() == 3U);
    CHECK(trees->built.load() > 0);
    CHECK(runs(1) == static_cast<std::uint64_t>(trees->built.load()));
    CHECK(w.residency().stats().topped == static_cast<std::uint64_t>(trees->built.load()));
    CHECK(w.residency().resident().size() == resident);
    std::size_t tree_items = 0; // the tiles drawn's
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        const scene::ResidentTile& r = *t.drawn;
        CHECK(scene::Residency::among(r.built, 1));
        CHECK(r.passes[1].ranges[0].size > 0);
        REQUIRE(r.item_runs.size() == 2);
        // the trees' items after the ground's, as many as the ground's (the probe adds one per building), each with a
        // row of its own, of the tile's handle, in the frame drawn as the ground's are
        const auto [first, count] = r.item_runs[1];
        CHECK(first == r.item_runs[0].second);
        CHECK(count == r.item_runs[0].second);
        // a pass's first row from its run, never the first item of its kind (both probes' items are of kind 0): each
        // frame's finders, which read every item from the first to find it before
        CHECK(scene::first_of(r, 1, 0) == first);
        CHECK(scene::first_of(r, 0, 0) == 0U);
        REQUIRE(r.rows.size() == r.items.size());
        for (std::uint32_t i = first; i < first + count; ++i) {
            CHECK(w.items()->alive(r.rows[i]));
            CHECK(w.items()->tile()[r.rows[i]] == r.handle);
            CHECK(w.items()->x()[r.rows[i]] == w.items()->x()[r.rows[i - first]]);
        }
        tree_items += count;
    }
    // every resident tile's (those around the view the frame asks for were built for the trees too)
    std::size_t resident_tree_items = 0;
    std::size_t native = 0;
    for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
        resident_tree_items += t->item_runs.size() == 2 ? t->item_runs[1].second : 0U;
        native += t->native_bytes;
    }
    CHECK(tree_items > 0);
    CHECK(w.items()->live() == ground_items + resident_tree_items);
    CHECK(w.residency().stats().native_bytes == native);
    MESSAGE(drawn.size() << " tiles drawn, " << resident << " resident: with the trees left out none of their stage T, "
                         << "then " << trees->built.load() << " built onto the tiles with " << tree_items
                         << " items, the tiles drawn throughout; the first drawn at frame " << once.first << " of "
                         << once.frames << ", each at 0 of its range, faded in over " << fade_seconds << " s");

    // Left out again: every resident tile lets go of its trees at that frame's fence (their ranges back to the heaps
    // once the frame is done, their data and items gone, their bit cleared), each under its handle, its ground as it
    // was; nothing more built.
    const int built = trees->built.load();
    std::size_t with_trees = 0;
    std::uint64_t tree_bytes = 0;
    for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
        if (!scene::Residency::among(t->built, 1)) continue;
        ++with_trees;
        for (const scene::HeapRange& r : t->passes[1].ranges) tree_bytes += r ? r.size : 0U;
    }
    const std::uint64_t retired_before = w.residency().stats().retired;
    c.parts = style::camera_part::trees;
    (*builder)->set_inputs({.camera = c, .scene = &w});
    frame();
    const std::uint64_t off_frame = n;
    CHECK(w.residency().stats().retired - retired_before == with_trees);
    std::size_t ground_now = 0;
    native = 0;
    for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
        CHECK_FALSE(scene::Residency::among(t->built, 1));
        CHECK(std::ranges::none_of(t->passes[1].ranges, [](const scene::HeapRange& r) { return r.size > 0; }));
        CHECK(t->passes[1].cpu == nullptr);
        REQUIRE(t->item_runs.size() == 2);
        CHECK(t->item_runs[1].second == 0U);
        CHECK(t->item_runs[0].first == 0U);
        CHECK(t->items.size() == t->item_runs[0].second);
        REQUIRE(t->rows.size() == t->items.size());
        for (const std::uint32_t row : t->rows) {
            CHECK(w.items()->alive(row));
            CHECK(w.items()->tile()[row] == t->handle);
        }
        ground_now += t->items.size();
        native += t->native_bytes;
    }
    CHECK(ground_now == ground_items);
    CHECK(w.items()->live() == ground_now);
    CHECK(w.residency().stats().native_bytes == native);
    for (const Drawn& d : drawn) {
        const scene::ResidentTile* r = nullptr;
        for (const scene::CoverTile& t : w.cover()->tiles()) {
            if (t.drawn->key.packed() == d.key) r = t.drawn;
        }
        REQUIRE(r != nullptr);
        CHECK(r->handle == d.handle);
        CHECK(r->passes[0].ranges[0].offset == d.ground.offset);
    }
    // the ranges held until that frame is done (the last that may draw them), then free
    REQUIRE(w.heaps() != nullptr);
    w.heaps()->collect(off_frame - 1);
    const scene::HeapStats held = w.heaps()->stats();
    CHECK(held.retired_bytes >= tree_bytes);
    w.heaps()->collect(off_frame);
    const scene::HeapStats freed = w.heaps()->stats();
    CHECK(held.total_used() - freed.total_used() == tree_bytes);
    for (int k = 0; k < 5; ++k) {
        frame();
        w.residency().wait_idle();
    }
    CHECK(trees->built.load() == built);
    CHECK(w.items()->live() == ground_items);
    MESSAGE(with_trees << " resident tiles let go of their trees, " << tree_bytes << " heap bytes, at frame "
                       << off_frame << "'s fence");

    // Back again: built anew onto each tile drawn, which fade in from nothing as the first time.
    const Back again = back_on();
    CHECK(trees->built.load() > built);
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        CHECK(scene::Residency::among(t.drawn->built, 1));
        CHECK(t.drawn->passes[1].ranges[0].size > 0);
    }
    MESSAGE("built again onto " << trees->built.load() - built << " tiles; the first drawn at frame " << again.first
                                << " of " << again.frames);
    (void)session->take_messages();
}

TEST_CASE("a part left out while another's top-ups are under way: they are taken onto the tiles as they are now, "
          "and the passes after those let go of keep their items (ENGINE.md's parts)") {
    const std::string dir = environment("ATLAS_TILES_DIR");
    const std::filesystem::path westerkerk = std::filesystem::path(dir) / "amsterdam.atlas";
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR has no Westerkerk's pack: the parts' top-ups are not checked here");
        return;
    }
    // set, the folder must hold the pack (CI sets it only where it does): one missing fails, not skips
    ATLAS_REQUIRE(std::filesystem::exists(westerkerk), "ATLAS_TILES_DIR has no " << westerkerk.string());
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    // the ground's stand-in (always built), the trees' and the furniture's, each pass's items of a kind of its own
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<BuildProbe>());
    auto owned_trees = std::make_unique<BuildProbe>(style::camera_part::trees, "tree probe", std::uint16_t{1});
    auto owned_things = std::make_unique<BuildProbe>(style::camera_part::furniture, "thing probe", std::uint16_t{2});
    BuildProbe& trees = *owned_trees;
    const BuildProbe& things = *owned_things;
    passes.push_back(std::move(owned_trees));
    passes.push_back(std::move(owned_things));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0};
    auto world =
        scene::World::create(*session->device, (*builder)->passes(),
                             {.workers = 3, .sun = {.enabled = false}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    const Release release(trees); // after the world, so its builds go on before the world stops its workers
    auto added = w.store().add({.id = "amsterdam", .kind = tiles::PackKind::bundled, .path = westerkerk.string()});
    ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    style::CameraState c = home();
    std::uint64_t n = 0;
    const auto frame = [&](std::uint64_t parts) {
        c.parts = parts;
        (*builder)->set_inputs({.camera = c, .scene = &w});
        ++n;
        now = static_cast<double>(n) * 0.016;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
    };
    // (twenty frames at least: nothing more asked after them)
    const auto settle = [&](std::uint64_t parts) {
        for (int k = 0; k < 80; ++k) {
            frame(parts);
            w.residency().wait_idle();
            if (k >= 20 && !w.cover()->tiles().empty() && w.cover()->missing() == 0 && w.cover()->lacking() == 0 &&
                !w.cover()->fading())
                break;
        }
        ATLAS_REQUIRE(!w.cover()->tiles().empty(), "the Westerkerk home drew no tile");
        CHECK(w.cover()->lacking() == 0);
    };
    // each pass's run of items: all of its kind, as many as the ground's (each probe adds one per building)
    const auto runs_hold = [&w](const scene::ResidentTile& r, std::uint64_t built) {
        REQUIRE(r.item_runs.size() == 3);
        std::size_t items = 0;
        for (std::size_t p = 0; p < 3; ++p) {
            const auto [first, count] = r.item_runs[p];
            if (!scene::Residency::among(built, p)) {
                CHECK(count == 0U);
                continue;
            }
            CHECK(count == r.item_runs[0].second);
            CHECK(scene::first_of(r, p, static_cast<std::uint16_t>(p)) == (count > 0 ? first : r.items.size()));
            for (std::uint32_t i = first; i < first + count && i < r.items.size(); ++i) {
                CHECK(r.items[i].kind == p);
                CHECK(w.items()->kind()[r.rows[i]] == p);
            }
            items += count;
        }
        CHECK(r.items.size() == items);
    };

    // The trees left out: the ground and the furniture built, their runs one after the other.
    settle(style::camera_part::trees);
    for (const scene::CoverTile& t : w.cover()->tiles()) runs_hold(*t.drawn, 5U);
    const std::size_t drawn = w.cover()->tiles().size();

    // The trees drawn: their top-ups begun and held under way; meanwhile the furniture left out, its passes let go of
    // (each tile in its place anew). Let go, the top-ups are taken onto the tiles as they are then, every one: none is
    // thrown away and built again.
    trees.held = true;
    const int entered = trees.entered.load();
    const std::uint64_t topped = w.residency().stats().topped;
    frame(0);
    for (int k = 0; k < 5000 && trees.entered.load() == entered; ++k) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(trees.entered.load() > entered);
    frame(style::camera_part::furniture);
    for (const scene::CoverTile& t : w.cover()->tiles()) runs_hold(*t.drawn, 1U);
    trees.held = false;
    settle(style::camera_part::furniture);
    const int trees_built = trees.built.load();
    CHECK(trees_built > 0);
    CHECK(w.residency().stats().topped - topped == static_cast<std::uint64_t>(trees_built));
    for (const scene::CoverTile& t : w.cover()->tiles()) runs_hold(*t.drawn, 3U);

    // The furniture back (built onto them after the trees), then the trees left out: the furniture's items move up
    // where the trees' were, its run with them.
    settle(0);
    CHECK(things.built.load() > 0);
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        runs_hold(*t.drawn, 7U);
        CHECK(t.drawn->item_runs[2].first == 2 * t.drawn->item_runs[0].second); // after the trees' this time
    }
    frame(style::camera_part::trees);
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        runs_hold(*t.drawn, 5U);
        CHECK(t.drawn->item_runs[2].first == t.drawn->item_runs[0].second);
    }
    MESSAGE(drawn << " tiles drawn: " << trees_built << " trees' top-ups, " << trees.entered.load() - entered
                  << " begun, every one taken onto its tile though the furniture was let go of meanwhile");
    (void)session->take_messages();
}

TEST_CASE("the cover reckons each tile with every pass, whatever the parts drawn: with a pass left out and its tiles "
          "built without it, the plan takes the room they take with it; a pass never built, none (ENGINE.md's parts)") {
    const std::string dir = environment("ATLAS_TILES_DIR");
    const std::filesystem::path westerkerk = std::filesystem::path(dir) / "amsterdam.atlas";
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR has no Westerkerk's pack: the cover's sizes are not checked here");
        return;
    }
    // set, the folder must hold the pack (CI sets it only where it does): one missing fails, not skips
    ATLAS_REQUIRE(std::filesystem::exists(westerkerk), "ATLAS_TILES_DIR has no " << westerkerk.string());
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    // the ground's stand-in and the trees', each a tile's 16 bytes and 4 a cell (the trees' half of every tile's)
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<BuildProbe>());
    passes.push_back(std::make_unique<BuildProbe>(style::camera_part::trees, "tree probe"));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0};
    // a tile not drawn for half a second goes, whatever the heaps hold
    auto world = scene::World::create(
        *session->device, (*builder)->passes(),
        {.workers = 3, .forget_seconds = 0.5, .sun = {.enabled = false}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    auto added = w.store().add({.id = "amsterdam", .kind = tiles::PackKind::bundled, .path = westerkerk.string()});
    ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    std::uint64_t n = 0;
    const auto frames = [&](const style::CameraState& camera, int count) {
        (*builder)->set_inputs({.camera = camera, .scene = &w});
        for (int k = 0; k < count; ++k) {
            ++n;
            now = now.load() + 0.05;
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
            w.residency().wait_idle();
        }
    };
    // the heaps' bytes the resident tiles hold
    const auto held = [&w] {
        std::uint64_t bytes = 0;
        for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
            for (const scene::PassTile& p : t->passes) {
                for (const scene::HeapRange& r : p.ranges) bytes += r.size;
            }
        }
        return bytes;
    };
    // Every part drawn: the plan of the Westerkerk's home, its tiles built with both passes.
    style::CameraState c = home();
    frames(c, 30);
    ATLAS_REQUIRE(!w.cover()->tiles().empty());
    CHECK(w.cover()->missing() == 0);
    const std::uint64_t every = w.cover()->planned();
    const std::uint64_t whole = held();
    // Away from the pack until every tile has gone, then back with the trees left out: the same places, their tiles
    // built without the trees' pass, holding half the bytes; the plan reckons each as with it.
    style::CameraState away = c;
    away.longitude += 0.045;
    frames(away, 30);
    CHECK(w.residency().resident().empty());
    c.parts = style::camera_part::trees;
    frames(c, 30);
    ATLAS_REQUIRE(!w.cover()->tiles().empty());
    CHECK(w.cover()->missing() == 0);
    for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
        CHECK_FALSE(scene::Residency::among(t->built, 1));
    }
    const std::uint64_t left_out = w.cover()->planned();
    const std::uint64_t half = held();
    MESSAGE("the plan: " << every << " bytes with every part (the tiles holding " << whole << "), " << left_out
                         << " with the trees left out (the tiles holding " << half << ")");
    // the trees' pass about half of every tile's bytes here; the plan's tiles reckoned at their own ground's bytes and
    // the trees' share of their chunks' raw bytes, learnt from the tiles built with them (each its own spread)
    CHECK(every > 0);
    CHECK(half * 4 < whole * 3);
    CHECK(left_out * 4 >= every * 3);
    CHECK(left_out * 4 <= every * 5);

    // A world begun with the trees left out knows nothing of their pass: it plans the tiles as built, the ground's
    // bytes, never the first guess for a whole tile (16 bytes a raw byte, which would plan coarser tiles with a part
    // left out than with it drawn); with the trees drawn its plan takes them once their top-ups are resident.
    std::vector<std::unique_ptr<frame::Pass>> fresh_passes;
    fresh_passes.push_back(std::make_unique<BuildProbe>());
    fresh_passes.push_back(std::make_unique<BuildProbe>(style::camera_part::trees, "tree probe"));
    auto fresh_builder = frame::FrameBuilder::create(*session->device, *cache, std::move(fresh_passes));
    ATLAS_REQUIRE(fresh_builder.has_value(), fresh_builder.error().text());
    auto fresh_world = scene::World::create(
        *session->device, (*fresh_builder)->passes(),
        {.workers = 3, .forget_seconds = 0.5, .sun = {.enabled = false}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(fresh_world.has_value(), fresh_world.error().text());
    scene::World& f = **fresh_world;
    auto fresh_added =
        f.store().add({.id = "amsterdam", .kind = tiles::PackKind::bundled, .path = westerkerk.string()});
    ATLAS_REQUIRE(fresh_added.has_value(), tiles::describe(fresh_added.error()));
    const auto fresh_frames = [&](const style::CameraState& camera, int count) {
        (*fresh_builder)->set_inputs({.camera = camera, .scene = &f});
        for (int k = 0; k < count; ++k) {
            ++n;
            now = now.load() + 0.05;
            ATLAS_REQUIRE((*fresh_builder)->derive(n, 0, nullptr));
            f.update((*fresh_builder)->state());
            f.residency().wait_idle();
        }
    };
    fresh_frames(c, 30); // c leaves the trees out
    ATLAS_REQUIRE(!f.cover()->tiles().empty());
    CHECK(f.cover()->missing() == 0);
    const std::uint64_t unknown = f.cover()->planned();
    style::CameraState drawn = c;
    drawn.parts = 0;
    fresh_frames(drawn, 30);
    const std::uint64_t learnt = f.cover()->planned();
    MESSAGE("begun with the trees left out: " << unknown << " bytes planned, " << learnt << " once they are drawn");
    CHECK(unknown * 4 >= half * 3);
    CHECK(unknown * 4 <= half * 5);
    CHECK(learnt * 4 >= every * 3);
    CHECK(learnt * 4 <= every * 5);
    (void)session->take_messages();
}

TEST_CASE("an item kind whose parts are all left out is not placed: its items go with its passes, and come back placed "
          "under the mask drawn in the frame that takes their top-ups") {
    const std::string dir = environment("ATLAS_TILES_DIR");
    const std::filesystem::path westerkerk = std::filesystem::path(dir) / "amsterdam.atlas";
    const std::filesystem::path canals = std::filesystem::path(dir) / "grachten.atlas";
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR has no canal ring's pack: the items' placing by parts is not checked here");
        return;
    }
    // set, the folder must hold the pack (CI sets it only where it does): one missing fails, not skips
    ATLAS_REQUIRE(std::filesystem::exists(canals), "ATLAS_TILES_DIR has no " << canals.string());
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<BuildProbe>());
    passes.push_back(std::make_unique<BuildProbe>(style::camera_part::trees, "tree probe"));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0}; // the world's clock, read on its workers' threads too
    auto world =
        scene::World::create(*session->device, (*builder)->passes(),
                             {.workers = 3, .sun = {.enabled = false}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    for (const auto& [id, path] : {std::pair{"amsterdam", westerkerk}, std::pair{"grachten", canals}}) {
        auto added = w.store().add({.id = id, .kind = tiles::PackKind::bundled, .path = path.string()});
        ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    }
    // the canal ring around the Westerkerk (scene_vk_test's coarser pack), every part drawn: both probes' items
    w.set_active("amsterdam");
    w.set_coarser("grachten");
    style::CameraState c = home();
    c.distance = 1600.0;
    c.flags = 0;
    (*builder)->set_inputs({.camera = c, .scene = &w});
    std::uint64_t n = 0;
    const auto frame = [&] {
        ++n;
        now = static_cast<double>(n) * 0.016;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
    };
    for (int k = 0; k < 60; ++k) {
        frame();
        w.residency().wait_idle();
    }
    ATLAS_REQUIRE(w.coarser() != nullptr);
    ATLAS_REQUIRE(w.mask().has_value());
    const tiles::GridBox mask = *w.mask();
    const tiles::Frame& cf = w.coarser()->pack.head()->frame;
    const auto inside = [&cf](const scene::ItemSpec& s, const tiles::GridBox& m) {
        return s.cut_x >= cf.x(m.west) && s.cut_x <= cf.x(m.east) && s.cut_z >= cf.z(m.north) &&
               s.cut_z <= cf.z(m.south);
    };
    // each canal ring item's mask, of the probes' passes (0 the ground's stand-in, 1 the trees')
    const auto each = [&w](const auto& f) {
        for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
            if (t->pack != "grachten") continue;
            REQUIRE(t->item_runs.size() == 2);
            for (std::size_t p = 0; p < 2; ++p) {
                const auto [first, count] = t->item_runs[p];
                for (std::uint32_t i = first; i < first + count; ++i) {
                    f(p, t->items[i], (w.items()->flags()[t->rows[i]] & scene::item_flag::masked) != 0);
                }
            }
        }
    };
    std::array<std::size_t, 2> masked{};
    each([&](std::size_t p, const scene::ItemSpec& s, bool m) {
        CHECK(m == inside(s, mask));
        if (m) ++masked.at(p);
    });
    CHECK(masked[0] > 0);
    CHECK(masked[1] > 0);
    // The trees left out, then a mask that holds none of the canal ring: the ground's stand-in's items placed again,
    // none masked; the trees' let go of with their pass (ENGINE.md's parts), none left to place.
    c.parts = style::camera_part::trees;
    (*builder)->set_inputs({.camera = c, .scene = &w});
    frame();
    const tiles::GridBox none{.south = mask.south, .west = mask.west, .north = mask.south, .east = mask.west};
    w.set_coarser("grachten", none);
    frame();
    ATLAS_REQUIRE(w.mask() == none);
    std::array<std::size_t, 2> left{};
    std::array<std::size_t, 2> waiting{};
    each([&](std::size_t p, const scene::ItemSpec& s, bool m) {
        CHECK(m == inside(s, none));
        ++left.at(p);
        if (m) ++waiting.at(p);
    });
    CHECK(left[0] > 0);
    CHECK(waiting[0] == 0);
    CHECK(left[1] == 0);
    // The mask as it was, the trees still left out: the ground's stand-in's items masked again, as they lie.
    w.set_coarser("grachten", mask);
    frame();
    ATLAS_REQUIRE(w.mask() == mask);
    // The trees back: built onto the canal ring's tiles drawn (their top-ups), their items placed in the frame that
    // takes them, under the mask drawn: after every frame each item there is masked as it lies (a top-up's items not
    // placed would keep their builder's flags, none masked).
    c.parts = 0;
    (*builder)->set_inputs({.camera = c, .scene = &w});
    std::array<std::size_t, 2> back{};
    std::array<std::size_t, 2> back_masked{};
    int frames = 0;
    for (int k = 0; k < 60; ++k) {
        frame();
        ++frames;
        back = {};
        back_masked = {};
        each([&](std::size_t p, const scene::ItemSpec& s, bool m) {
            CHECK(m == inside(s, mask));
            ++back.at(p);
            if (m) ++back_masked.at(p);
        });
        w.residency().wait_idle();
        if (k >= 2 && back[1] > 0 && w.cover()->lacking() == 0) break;
    }
    CHECK(back[1] > 0);
    CHECK(back_masked[1] > 0);
    MESSAGE(masked[0] << " and " << masked[1] << " of the canal ring's items of the two passes masked; with the trees "
                      << "left out, " << left[1] << " of theirs left; back, " << back[1] << " built onto its tiles in "
                      << frames << " frames, " << back_masked[1] << " of them masked in the frame that took them");
    (void)session->take_messages();
}

TEST_CASE("the sun left out, or every part that reads its bits: no scene, no bucket, every tile drawn without bits; "
          "drawn again, its scenes and runs come again") {
    const std::string dir = environment("ATLAS_TILES_DIR");
    const std::filesystem::path westerkerk = std::filesystem::path(dir) / "amsterdam.atlas";
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR has no Westerkerk's pack: the sun's switch is not checked here");
        return;
    }
    // set, the folder must hold the pack (CI sets it only where it does): one missing fails, not skips
    ATLAS_REQUIRE(std::filesystem::exists(westerkerk), "ATLAS_TILES_DIR has no " << westerkerk.string());
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<BuildProbe>());
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0}; // the world's clock, read on its workers' threads too
    auto world = scene::World::create(*session->device, (*builder)->passes(),
                                      {.workers = 3, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    auto added = w.store().add({.id = "amsterdam", .kind = tiles::PackKind::bundled, .path = westerkerk.string()});
    ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    REQUIRE(w.sun() != nullptr);
    style::CameraState c = home();
    std::uint64_t n = 0;
    const auto settle = [&](const style::CameraState& at, int frames) {
        (*builder)->set_inputs({.camera = at, .scene = &w});
        for (int k = 0; k < frames; ++k) {
            ++n;
            now = static_cast<double>(n) * 0.016;
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
            w.residency().wait_idle();
            w.sun()->wait_idle();
        }
        now = now + 1.0; // past every fade
        ++n;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
    };
    const auto lit = [&w] {
        return std::ranges::count_if(w.cover()->tiles(), [](const scene::CoverTile& t) {
            return t.drawn->key.z == t.key.z && t.sun && t.sun_base != scene::no_sun;
        });
    };
    settle(c, 40);
    const scene::SunStats on = w.sun()->stats();
    CHECK(on.on);
    CHECK(on.scenes >= 1);
    CHECK(on.runs >= 1);
    CHECK(on.runs_ms > 0.0);
    CHECK(on.scenes_ms > 0.0);
    CHECK(on.run_tiles >= 1);
    CHECK(lit() > 0);
    CHECK(w.tiles_line().find(" sun on scenes ") != std::string::npos);
    // Left out, the sun itself, then every part that reads its bits, the camera moving between (a scene and a bucket
    // the sun on would ask for): no lane works, no texel is written, every tile drawn without bits, none kept.
    style::CameraState moved = c;
    moved.latitude += 0.002;
    moved.bearing += 20.0;
    for (const std::uint64_t off : {style::camera_part::sun, style::camera_part::sun_readers}) {
        CAPTURE(off);
        style::CameraState there = c;
        there.parts = off;
        settle(there, 3);
        there = moved;
        there.parts = off;
        settle(there, 10);
        const scene::SunStats s = w.sun()->stats();
        CHECK_FALSE(s.on);
        CHECK(s.scenes == on.scenes);
        CHECK(s.runs == on.runs);
        CHECK(s.texels == 0U);
        CHECK(w.sun()->bits().size() == 0U);
        CHECK_FALSE(w.sun()->fading());
        CHECK_FALSE(w.cover()->tiles().empty());
        for (const scene::CoverTile& t : w.cover()->tiles()) {
            CHECK_FALSE(t.sun.has_value());
            CHECK(t.sun_base == scene::no_sun);
        }
        CHECK(w.tiles_line().find(" sun off scenes ") != std::string::npos);
    }
    // Drawn again, the camera held where it was left out: its scenes made again and their buckets run, and once the
    // sun is idle every tile drawn at its finest zoom lit, though the scenes' tiles and the tiles resident are those
    // of before (the rest let go of every lane's pack and bucket, so each lane asks again as a new one does).
    settle(moved, 40);
    const scene::SunStats back = w.sun()->stats();
    CHECK(back.on);
    CHECK(back.scenes > on.scenes);
    CHECK(back.runs > on.runs);
    CHECK(lit() > 0);
    const std::vector<std::string> unlit = drawn_without_bits(w);
    CHECK_MESSAGE(unlit.empty(), std::format("{} tile(s) drawn without their sun bits after the sun went idle, the "
                                             "first {}",
                                             unlit.size(), unlit.empty() ? std::string() : unlit.front()));
    MESSAGE("the sun: " << on.scenes << " scene(s) in " << on.scenes_ms << " ms and " << on.runs << " run(s) of "
                        << on.run_tiles << " tiles in " << on.runs_ms << " ms; none while left out; then "
                        << back.scenes << " and " << back.runs << " with it drawn again; " << w.tiles_line());
    (void)session->take_messages();
}

namespace {

/// Whether the world session's by-day path is merged in (standcheck, which lands before this: sun::by_day, and
/// FirstLight in SunGlobals::prepare): a tile without bits drawn by day, its faces as they face the sun and its crowns
/// lit, and its first bits faded in from by day. Without it a tile without bits draws its faces in the shade and its
/// first bits show at once, and the sun's return below is not checked.
template <class Bits>
concept ByDayPath = requires(const Bits& b) { by_day(b); };

} // namespace

TEST_CASE("the sun left out and drawn again: every tile drawn without bits, by day, while it is out; as it comes "
          "back, its first bits faded in from by day, no sample's light falling faster than a fade's, though it was "
          "left out again mid-fade (ENGINE.md's parts)") {
    const std::string dir = environment("ATLAS_TILES_DIR");
    const std::filesystem::path westerkerk = std::filesystem::path(dir) / "amsterdam.atlas";
    if constexpr (!ByDayPath<sun::TileBits>) {
        MESSAGE("the by-day path (standcheck) is not merged in: the sun's return is not checked here");
    } else if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR has no Westerkerk's pack: the sun's return is not checked here");
    } else {
        // set, the folder must hold the pack (CI sets it only where it does): one missing fails, not skips
        ATLAS_REQUIRE(std::filesystem::exists(westerkerk), "ATLAS_TILES_DIR has no " << westerkerk.string());
        auto session = test::open_session();
        if (!session) return;
        auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
        ATLAS_REQUIRE(cache.has_value(), cache.error().text());
        std::vector<std::unique_ptr<frame::Pass>> passes;
        passes.push_back(std::make_unique<BuildProbe>());
        auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
        ATLAS_REQUIRE(builder.has_value(), builder.error().text());
        std::atomic<double> now{0}; // the world's clock, read on its workers' threads too
        auto world = scene::World::create(*session->device, (*builder)->passes(),
                                          {.workers = 3, .clock = [&now] { return now.load(); }});
        ATLAS_REQUIRE(world.has_value(), world.error().text());
        scene::World& w = **world;
        auto added = w.store().add({.id = "amsterdam", .kind = tiles::PackKind::bundled, .path = westerkerk.string()});
        ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
        REQUIRE(w.sun() != nullptr);
        std::uint64_t n = 0;
        // a frame 50 ms after the last, so that a fade's 300 ms take six, the workers and the sun waited for after it
        const auto frame = [&](const style::CameraState& at) {
            (*builder)->set_inputs({.camera = at, .scene = &w});
            ++n;
            now = now.load() + 0.05;
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
            w.residency().wait_idle();
            w.sun()->wait_idle();
        };
        // Each drawn tile's samples' light this frame, as the faces' and crowns' shaders take it from its texels: the
        // new bit and the old at its fade's weight (sun::lit_amount); a tile without bits by day (an empty list: every
        // sample lit).
        using Lights = std::map<std::uint64_t, std::vector<double>>;
        const auto lights = [&w] {
            Lights out;
            const std::span<const std::byte> bytes = w.sun()->buffer().bytes();
            for (const scene::CoverTile& t : w.cover()->tiles()) {
                if (t.drawn->key.z != t.key.z) continue; // a stand-in ancestor's: not its own bits
                std::vector<double>& l = out[t.drawn->key.packed()];
                if (!t.sun || t.sun_base == scene::no_sun) continue;
                const std::uint32_t count = t.sun->now->count;
                REQUIRE(bytes.size() >= (std::size_t{t.sun_base} + ((count + 31) / 32)) * 8);
                l.resize(count);
                for (std::uint32_t i = 0; i < count; ++i) {
                    std::array<std::uint32_t, 2> texel{};
                    std::memcpy(texel.data(), bytes.data() + ((std::size_t{t.sun_base} + (i / 32)) * 8), sizeof texel);
                    const bool lit_now = ((texel[0] >> (i % 32)) & 1U) != 0U;
                    const bool lit_before = ((texel[1] >> (i % 32)) & 1U) != 0U;
                    l[i] = sun::lit_amount(lit_before, lit_now, static_cast<double>(t.sun_weight));
                }
            }
            return out;
        };
        const auto lit = [&w] {
            return std::ranges::count_if(w.cover()->tiles(), [](const scene::CoverTile& t) {
                return t.drawn->key.z == t.key.z && t.sun && t.sun_base != scene::no_sun;
            });
        };
        const auto fading = [&w] {
            return std::ranges::any_of(w.cover()->tiles(), [](const scene::CoverTile& t) {
                return t.drawn->key.z == t.key.z && t.sun && t.sun_weight < 1.0F;
            });
        };
        const auto settled = [&] { return lit() > 0 && !w.sun()->fading() && !fading(); };
        // From frame to frame no sample's light falls by more than a fade's step (50 ms of its 300): a face going into
        // the shade fades into it. Its light may rise at once (the sun left out: every tile by day).
        const double step = 0.05 / sun::fade_seconds;
        std::size_t fell = 0; // samples whose light went below half over the frames checked
        double most = 0;      // the most a sample's light fell in a frame
        const auto check = [&](const Lights& before, const Lights& after) {
            for (const auto& [key, l] : after) {
                const auto was = before.find(key);
                if (was == before.end()) continue; // a tile new to the frame: the cover's own fade
                const std::vector<double>& b = was->second;
                for (std::size_t i = 0; i < std::max(l.size(), b.size()); ++i) {
                    const double from = i < b.size() ? b[i] : 1.0;
                    const double to = i < l.size() ? l[i] : 1.0;
                    most = std::max(most, from - to);
                    if (from - to > step + 1e-3) {
                        FAIL_CHECK("tile " << key << "'s sample " << i << " fell from " << from << " to " << to);
                        return;
                    }
                    if (from >= 0.5 && to < 0.5) ++fell;
                }
            }
        };
        const auto drawn_again = [&] {
            Lights last = lights();
            int frames = 0;
            for (; frames < 200 && (frames <= 0 || !settled()); ++frames) {
                frame(home());
                const Lights l = lights();
                check(last, l);
                last = l;
            }
            CHECK(settled());
            // the camera held all along: once the sun is idle and its fades are over, every tile drawn has its bits,
            // not only some, though the scenes' tiles and the tiles resident are those of before (only the rest's
            // letting go of every lane's pack and bucket asks for them again)
            const std::vector<std::string> unlit = drawn_without_bits(w);
            CHECK_MESSAGE(unlit.empty(), std::format("{} tile(s) drawn without their sun bits after the sun went "
                                                     "idle, the first {}",
                                                     unlit.size(), unlit.empty() ? std::string() : unlit.front()));
            return frames;
        };
        for (int k = 0; k < 200 && (k <= 10 || !settled()); ++k) frame(home());
        REQUIRE(settled());
        // Left out: every tile without bits, so by day, at once.
        style::CameraState off = home();
        off.parts = style::camera_part::sun;
        for (int k = 0; k < 3; ++k) frame(off);
        CHECK_FALSE(w.cover()->tiles().empty());
        for (const scene::CoverTile& t : w.cover()->tiles()) {
            CHECK_FALSE(t.sun.has_value());
            CHECK(t.sun_base == scene::no_sun);
        }
        // Drawn again: its bits made anew (the rest dropped every tile's, BitTiles::clear, with the time of its first
        // bits), so they cross-fade from by day from their publication, no face shaded at once.
        const int frames = drawn_again();
        const std::size_t fell_back = fell;
        CHECK(fell_back > 0); // shadows fell, faded in
        // Left out again mid-fade, then drawn again: the fade from by day begins again, never the bits at once.
        for (int k = 0; k < 3; ++k) frame(off);
        Lights last = lights();
        for (int k = 0; k < 200 && !fading(); ++k) {
            frame(home());
            const Lights l = lights();
            check(last, l);
            last = l;
        }
        CHECK(fading());
        for (int k = 0; k < 2; ++k) frame(off);
        drawn_again();
        CHECK(fell > fell_back);
        MESSAGE("the sun drawn again: its bits in " << frames << " frames, " << fell_back << " samples into the shade, "
                                                    << "at most " << most << " of their light a frame (a fade's step "
                                                    << step << "); " << w.tiles_line());
        (void)session->take_messages();
    }
}

TEST_CASE("a frame cell's windows are drawn beside the active pack, where it has no tile, with their own sun") {
    const std::string dir = environment("ATLAS_TILES_DIR");
    const std::string regions = environment("ATLAS_REGIONS_DIR");
    const std::filesystem::path westerkerk = std::filesystem::path(dir) / "amsterdam.atlas";
    if (dir.empty() || regions.empty()) {
        MESSAGE("ATLAS_TILES_DIR or ATLAS_REGIONS_DIR is not set: no windows are drawn here");
        return;
    }
    // set, the folder must hold the pack (CI sets it only where it does): one missing fails, not skips
    ATLAS_REQUIRE(std::filesystem::exists(westerkerk), "ATLAS_TILES_DIR has no " << westerkerk.string());
    // The nine windows of the canal ring around the Westerkerk's (its own tiles among them), built anywhere's way from
    // the canal ring's raw.json and written to files.
    std::ifstream in(std::filesystem::path(regions) / "grachten" / "raw.json", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    ATLAS_REQUIRE(!text.empty());
    const auto doc = osm::read_overpass(std::as_bytes(std::span(text.data(), text.size())));
    ATLAS_REQUIRE(doc.has_value());
    auto own = test::open_pack(westerkerk.string());
    ATLAS_REQUIRE(own.has_value(), tiles::describe(own.error()));
    const tiles::TileKey w0 = tiles::tile_of(14, 523'746'000, 48'840'000);
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-windows";
    std::filesystem::create_directories(folder);
    std::vector<std::pair<std::string, std::filesystem::path>> windows;
    std::size_t taken = 0;
    std::optional<tiles::TileKey> free_key; // a window where the Westerkerk has no tile, north-east, in the view
    for (std::uint32_t dy = 0; dy < 3; ++dy) {
        for (std::uint32_t dx = 0; dx < 3; ++dx) {
            const tiles::TileKey k(14, w0.x - 1 + dx, w0.y - 1 + dy);
            if (own->chunks().find(k) == nullptr && dx >= 1 && dy <= 1 && !free_key) free_key = k;
            if (own->chunks().find(k) != nullptr) ++taken;
            const auto built =
                load::build_window(test::query(*doc, load::window_box(k)), tiles::Sha256Digest{}, k, load::place_of(k));
            ATLAS_REQUIRE(built.has_value(), built.error().what);
            const std::filesystem::path file = folder / (std::to_string(k.x) + "-" + std::to_string(k.y) + ".atlas");
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(built->pack.data()), // NOLINT: the pack's bytes as chars
                      static_cast<std::streamsize>(built->pack.size()));
            windows.emplace_back("window/" + load::place_of(k).name, file);
        }
    }
    ATLAS_REQUIRE(taken > 0); // some of them where the Westerkerk has its tiles
    ATLAS_REQUIRE(free_key.has_value());
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<BuildProbe>());
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0};
    auto world = scene::World::create(*session->device, (*builder)->passes(),
                                      {.workers = 3, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    auto added = w.store().add({.id = "amsterdam", .kind = tiles::PackKind::bundled, .path = westerkerk.string()});
    ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    for (const auto& [id, file] : windows) {
        const auto joined = w.store().add({.id = id, .kind = tiles::PackKind::window, .path = file.string()});
        ATLAS_REQUIRE(joined.has_value(), tiles::describe(joined.error()));
    }
    // The Westerkerk active (the first pack holding the target), the cell's windows its neighbour; no enclosing pack
    // (a cell's windows never are one).
    w.set_coarser_enclosing(true);
    style::CameraState c = home();
    c.distance = 1600.0;
    c.flags = 0;
    (*builder)->set_inputs({.camera = c, .scene = &w});
    for (std::uint64_t n = 1; n <= 60; ++n) {
        now = static_cast<double>(n) * 0.016;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
        w.residency().wait_idle();
    }
    ATLAS_REQUIRE(w.active() != nullptr);
    CHECK(w.active()->id == "amsterdam");
    CHECK(w.coarser() == nullptr);
    ATLAS_REQUIRE(w.neighbour() != nullptr);
    CHECK(w.neighbour()->kind == tiles::PackKind::window);
    // Both packs' tiles are drawn, none of the windows' where the Westerkerk has a tile.
    std::size_t own_tiles = 0;
    std::size_t window_tiles = 0;
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        if (t.drawn->pack == "amsterdam") {
            ++own_tiles;
            continue;
        }
        CHECK(t.drawn->pack == w.neighbour()->id);
        CHECK(own->chunks().find(t.drawn->key) == nullptr);
        ++window_tiles;
    }
    CHECK(own_tiles > 0);
    CHECK(window_tiles > 0);
    // Every place the frustum sees within the finest level's reach has its tile here: no window is wanted.
    CHECK(w.wanted_windows().empty());
    // The windows' own sun lane lights every tile of theirs the cover draws.
    REQUIRE(w.sun() != nullptr);
    w.sun()->wait_idle();
    ATLAS_REQUIRE((*builder)->derive(61, 0, nullptr));
    w.update((*builder)->state());
    std::size_t lit = 0;
    std::size_t drawn = 0;
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        if (t.drawn->pack == "amsterdam") continue;
        ++drawn;
        if (t.sun && t.sun_base != scene::no_sun) ++lit;
    }
    MESSAGE(own_tiles << " of the Westerkerk's tiles and " << window_tiles << " of the windows' drawn (" << taken
                      << " windows where the Westerkerk has its tiles left out); " << lit << " of " << drawn
                      << " lit by the windows' lane");
    CHECK(lit == drawn);
    // With the target among the windows, outside the Westerkerk's tiles, the cell's windows are the active pack and the
    // Westerkerk their neighbour.
    style::CameraState away = c;
    const std::array<std::int32_t, 4> box = tiles::tile_box(*free_key);
    away.latitude = (static_cast<double>(box[0]) + static_cast<double>(box[2])) / 2e7;
    away.longitude = (static_cast<double>(box[1]) + static_cast<double>(box[3])) / 2e7;
    (*builder)->set_inputs({.camera = away, .scene = &w});
    for (std::uint64_t n = 62; n <= 70; ++n) {
        now = static_cast<double>(n) * 0.016;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
        w.residency().wait_idle();
    }
    ATLAS_REQUIRE(w.active() != nullptr);
    CHECK(w.active()->kind == tiles::PackKind::window);
    ATLAS_REQUIRE(w.neighbour() != nullptr);
    CHECK(w.neighbour()->id == "amsterdam");
    // The cell's windows, in the Netherlands, draw the New looks and light with TONE, and so does the living Westerkerk
    // they stand around, whose own profile has none.
    {
        const style::ThemeBlock plain{};
        CHECK((frame::with_pack(plain, *w.active()).flags & style::theme_flag::tone) != 0U);
        CHECK((frame::with_pack(plain, *w.neighbour()).flags & style::theme_flag::tone) != 0U);
        CHECK((frame::with_profile(plain, tiles::Profile::living).flags & style::theme_flag::tone) == 0U);
    }
    // Away from every pack (3 km east) nothing is drawn, but the places in view are the windows wanted, nearest first,
    // none where a pack has a tile.
    style::CameraState high = c;
    high.longitude += 0.045;
    (*builder)->set_inputs({.camera = high, .scene = &w});
    for (std::uint64_t n = 71; n <= 110; ++n) {
        now = static_cast<double>(n) * 0.016;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
    }
    const std::vector<tiles::TileKey> wanted = w.wanted_windows();
    ATLAS_REQUIRE(!wanted.empty());
    for (const tiles::TileKey& k : wanted) {
        CHECK(k.z == 14);
        CHECK(w.store().find(k).empty());
    }
    CHECK(w.active() == nullptr);
    MESSAGE(wanted.size() << " windows wanted 3 km east, the nearest " << wanted.front().x << "/" << wanted.front().y);
    // Panning east there at 200 m a second: the places in view come first, then the ones the motion brings into view
    // (prefetched), each east of where the target stands; held still, the list is the places in view alone again.
    style::CameraState pan = high;
    const double per_second = 200.0 / (111'320.0 * atlas::pymath::cos(atlas::pymath::radians(pan.latitude)));
    std::uint64_t n = 111;
    for (; n <= 190; ++n) {
        now = static_cast<double>(n) * 0.016;
        pan.longitude += per_second * 0.016;
        (*builder)->set_inputs({.camera = pan, .scene = &w});
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
    }
    const std::vector<tiles::TileKey> moving = w.wanted_windows();
    const std::size_t ahead = w.windows_ahead();
    ATLAS_REQUIRE(ahead >= 1 && ahead <= scene::window_ahead_max && ahead < moving.size());
    const auto first_ahead = moving.end() - static_cast<std::ptrdiff_t>(ahead);
    double in_view_x = 0;
    double ahead_x = 0;
    for (auto k = moving.begin(); k != moving.end(); ++k) {
        CHECK(w.store().find(*k).empty());
        if (k < first_ahead) {
            in_view_x += static_cast<double>(k->x) / static_cast<double>(moving.size() - ahead);
        } else {
            CHECK(std::find(moving.begin(), first_ahead, *k) == first_ahead); // not one in view
            ahead_x += static_cast<double>(k->x) / static_cast<double>(ahead);
        }
    }
    CHECK(ahead_x > in_view_x); // ahead of an eastward pan: east of what is in view
    for (; n <= 300; ++n) {     // 1.8 s still: looks without motion
        now = static_cast<double>(n) * 0.016;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
    }
    CHECK(w.windows_ahead() == 0);
    CHECK(!w.wanted_windows().empty());
    MESSAGE((moving.size() - ahead) << " windows wanted in view while panning east, " << ahead << " ahead of it");
    (void)session->take_messages();
}

TEST_CASE("every cell in view is drawn: where four frame cells meet, the three around the active one beside it, each "
          "with its own sun") {
    // A building in each of the four windows around a corner of four frame cells (tests/load/corner.hpp), the camera's
    // target a metre inside the south-east one, 1.6 km away, the world as the app's map has it (MapFrame: the window
    // under the target named, the enclosing pack its own choice). One neighbour drew two of the four.
    const auto made = test::corner_windows(std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-corner");
    ATLAS_REQUIRE(made.has_value(), made.error());
    const test::CornerWindows& m = *made;
    std::vector<std::string> distinct = m.cells; // each window's frame cell, the target's last
    std::ranges::sort(distinct);
    ATLAS_REQUIRE(std::ranges::adjacent_find(distinct) == distinct.end()); // four cells
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<BuildProbe>());
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0};
    auto world = scene::World::create(*session->device, (*builder)->passes(),
                                      {.workers = 3, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    for (const auto& [name, file] : m.windows) {
        const auto joined = w.store().add({.id = name, .kind = tiles::PackKind::window, .path = file.string()});
        ATLAS_REQUIRE(joined.has_value(), tiles::describe(joined.error()));
    }
    w.set_coarser_enclosing(true);
    style::CameraState c = home();
    c.latitude = m.lat0 - (1.0 / 110540.0);
    c.longitude = m.lon0 + (1.0 / m.kx);
    c.distance = 1600.0;
    c.flags = 0;
    (*builder)->set_inputs({.camera = c, .scene = &w});
    std::uint64_t n = 0;
    const auto frames = [&](std::uint64_t count) {
        for (std::uint64_t k = 0; k < count; ++k) {
            ++n;
            now = now.load() + 0.016;
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
            w.residency().wait_idle();
        }
    };
    // No window's tile reaches the corner (each holds one building 120 m off), so the world's own choice, a pack whose
    // tiles reach over the target, finds none; the app names the window whose box holds the target (PackList.choose),
    // and the world draws its frame cell's pack.
    frames(2);
    CHECK(w.active() == nullptr);
    w.set_active(m.windows.back().first);
    frames(58);
    ATLAS_REQUIRE(w.active() != nullptr);
    CHECK(w.active()->kind == tiles::PackKind::window);
    CHECK(w.active()->id == m.cells.back());
    CHECK(w.coarser() == nullptr); // a cell's windows are never one
    // The other three cells' windows beside it, each once.
    const auto beside = [&w] {
        std::vector<std::string> ids;
        for (const tiles::StorePack* p : w.neighbours()) {
            if (p == nullptr) continue;
            CHECK(p->kind == tiles::PackKind::window);
            ids.push_back(p->id);
        }
        return ids;
    };
    std::vector<std::string> sorted = beside();
    std::ranges::sort(sorted);
    std::vector<std::string> others(m.cells.begin(), m.cells.end() - 1);
    std::ranges::sort(others);
    CHECK(sorted == others);
    // Every cell's building drawn: a tile of each of the four packs in the cover.
    std::vector<std::string> drawn;
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        if (std::ranges::find(drawn, t.drawn->pack) == drawn.end()) drawn.push_back(t.drawn->pack);
    }
    std::ranges::sort(drawn);
    CHECK(drawn == distinct);
    // Each cell's own sun: once the lanes' scenes are built and their buckets run, every tile the cover draws at its
    // finest zoom has its bits, the neighbours' from their own lanes. The south-west window's tile lies under the eye
    // (1 km west and 0.8 km south of the target), in another cell's frame than the one drawn, which is 24 km off: its
    // windows are tested too, the eye taken into its own cell's frame.
    ATLAS_REQUIRE(w.sun() != nullptr);
    const tiles::TileKey under_eye = m.places[2];
    const auto lit = [&] {
        std::size_t count = 0;
        bool windows_tested = false;
        for (const scene::CoverTile& t : w.cover()->tiles()) {
            CHECK(t.drawn->key.z == 14); // a window's one level: no stand-in
            const bool has = t.sun && t.sun_base != scene::no_sun;
            CHECK_MESSAGE(has, t.drawn->pack << " drew " << t.drawn->key.x << "/" << t.drawn->key.y << " without sun");
            if (!has) continue;
            ++count;
            CHECK(t.sun_weight == 1.0F);
            if (t.drawn->key == under_eye) windows_tested = t.sun->now->windows;
        }
        CHECK(windows_tested);
        return count;
    };
    w.sun()->wait_idle();
    now = now + 1.0; // past every fade
    frames(1);
    CHECK(lit() == w.cover()->tiles().size());
    // The neighbours' order changes as the target moves (nearest first), but each keeps its sun's lane: no scene is
    // built again and no bucket run again, every tile's bits still there.
    // the target `south` and `east` metres of the corner, the window under it named (as the app names it) where given
    const auto move = [&](double south, double east, std::string_view named = {}) {
        c.latitude = m.lat0 - (south / 110540.0);
        c.longitude = m.lon0 + (east / m.kx);
        (*builder)->set_inputs({.camera = c, .scene = &w});
        if (!named.empty()) w.set_active(std::string(named));
        frames(10);
        w.sun()->wait_idle();
        frames(1);
    };
    move(1.0, 60.0); // the north-east cell's building nearest
    const std::vector<std::string> east_first = beside();
    ATLAS_REQUIRE(east_first.size() == 3);
    CHECK(east_first.front() == m.cells[1]);
    const scene::SunStats before = w.sun()->stats();
    move(60.0, 1.0); // the south-west cell's
    const std::vector<std::string> south_first = beside();
    ATLAS_REQUIRE(south_first.size() == 3);
    CHECK(south_first.front() == m.cells[2]);
    const scene::SunStats after = w.sun()->stats();
    CHECK(after.scenes == before.scenes);
    CHECK(after.runs == before.runs);
    CHECK(lit() == w.cover()->tiles().size());
    // Crossing the cell's edge: the target 60 m into the north-east window, named, so that cell's windows are the
    // active pack and the south-east cell's a neighbour. Each pack keeps its lane and only the active role moves: no
    // scene is built and no bucket run again, every tile's bits still there, and the active role's bits the north-east
    // cell's.
    move(-60.0, 60.0, m.windows[1].first);
    ATLAS_REQUIRE(w.active() != nullptr);
    CHECK(w.active()->id == m.cells[1]);
    std::vector<std::string> crossed = beside();
    std::ranges::sort(crossed);
    std::vector<std::string> others_now{m.cells[0], m.cells[2], m.cells[3]};
    std::ranges::sort(others_now);
    CHECK(crossed == others_now);
    const scene::SunStats across = w.sun()->stats();
    CHECK(across.scenes == before.scenes);
    CHECK(across.runs == before.runs);
    CHECK(lit() == w.cover()->tiles().size());
    CHECK(w.sun()->bits().view(m.places[1], now.load()).has_value());
    // and back
    move(1.0, 1.0, m.windows.back().first);
    CHECK(w.active()->id == m.cells.back());
    CHECK(w.sun()->stats().scenes == before.scenes);
    CHECK(w.sun()->stats().runs == before.runs);
    CHECK(lit() == w.cover()->tiles().size());
    MESSAGE(w.cover()->tiles().size() << " tiles drawn from " << drawn.size()
                                      << " cells' windows at the corner, each lit by its cell's sun; "
                                      << w.residency().resident().size() << " resident, " << across.scenes
                                      << " scenes, " << across.runs << " runs, after the neighbours' order changed and "
                                      << "the target crossed into the north-east cell and back; " << w.tiles_line());
    (void)session->take_messages();
}

namespace {

/// A live moment with the sun at `azimuth` and `elevation` degrees (sun::bucket_of's live bucket).
[[nodiscard]] style::ThemeBlock sun_at(double azimuth, double elevation) {
    style::ThemeBlock t{};
    t.moment = style::MomentName::other;
    const sun::Sun s = sun::sun_vector(azimuth, elevation);
    t.sun_vector = {s.x, s.y, s.z};
    t.sun_azimuth = azimuth;
    t.sun_elevation = elevation;
    return t;
}

/// The lit samples of the drawn tile `key` (its newest bits), or nothing where it is not drawn with bits.
[[nodiscard]] std::optional<std::size_t> lit_samples(const scene::World& w, const tiles::TileKey& key) {
    for (const scene::CoverTile& t : w.cover()->tiles()) {
        if (t.drawn->key != key || !t.sun) continue;
        const sun::TileBits& b = *t.sun->now;
        std::size_t n = 0;
        for (std::uint32_t i = 0; i < b.count; ++i) n += b.bit(i) ? 1U : 0U;
        return n;
    }
    return std::nullopt;
}

} // namespace

TEST_CASE(
    "a building's shadow crosses a frame cell's edge: the next cell's walls in its shade, and its own in the next "
    "cell's, as within one cell") {
    // The windows either side of the edge between cells 525/337 and 526/337 (tests/load/corner.hpp's south-west and
    // south-east): in each a tower 60 m tall 10 m from the edge, and across the edge from it a house 8 m tall 10 m from
    // the edge. The sun low in the west puts the south-west tower's shadow over the south-east house; low in the east,
    // the south-east tower's over the south-west house. The camera's target 250 m south of the corner, by the edge.
    const auto made =
        test::corner_windows(std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-edge",
                             [](std::size_t window, std::int64_t& id, const test::CornerWindows& c) -> std::string {
                                 constexpr std::string_view tower = R"("building":"yes","height":"60")";
                                 constexpr std::string_view house = R"("building":"house","height":"8")";
                                 if (window == 2) {
                                     return test::made_building(id, tower, -40, -130, -10, -100, c) + "," +
                                            test::made_building(id, house, -30, -430, -10, -410, c);
                                 }
                                 if (window == 3) {
                                     return test::made_building(id, house, 10, -125, 30, -105, c) + "," +
                                            test::made_building(id, tower, 10, -435, 40, -405, c);
                                 }
                                 return {};
                             });
    ATLAS_REQUIRE(made.has_value(), made.error());
    const test::CornerWindows& m = *made;
    const tiles::TileKey west_place = m.places[2];
    const tiles::TileKey east_place = m.places[3];
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<BuildProbe>());
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0};
    auto world = scene::World::create(*session->device, (*builder)->passes(),
                                      {.workers = 3, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    w.set_coarser_enclosing(true);
    const auto add = [&](std::size_t i) {
        const auto joined = w.store().add(
            {.id = m.windows[i].first, .kind = tiles::PackKind::window, .path = m.windows[i].second.string()});
        ATLAS_REQUIRE(joined.has_value(), tiles::describe(joined.error()));
    };
    style::CameraState c = home();
    c.latitude = m.at(1.0, -250.0)[0];
    c.longitude = m.at(1.0, -250.0)[1];
    c.distance = 900.0;
    c.flags = 0;
    std::uint64_t n = 0;
    // frames until the tiles are in and the sun has made their bits, then one to draw them
    const auto settle = [&](const style::ThemeBlock& theme) {
        (*builder)->set_inputs({.camera = c, .theme = theme, .scene = &w});
        for (int k = 0; k < 30; ++k) {
            ++n;
            now = now.load() + 0.016;
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
            w.residency().wait_idle();
            w.pack_stage().wait_idle();
        }
        w.sun()->wait_idle();
        now = now.load() + 1.0;
        ++n;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
    };
    ATLAS_REQUIRE(w.sun() != nullptr);
    const style::ThemeBlock west_sun = sun_at(270.0, 15.0);
    const style::ThemeBlock east_sun = sun_at(90.0, 15.0);

    // The south-east window alone: its house in the sun.
    add(3);
    w.set_active(m.windows[3].first);
    settle(west_sun);
    const auto east_alone = lit_samples(w, east_place);
    ATLAS_REQUIRE(east_alone.has_value());
    CHECK(w.sun()->stats().others == 0);
    // The south-west window joins (the app lists it), its cell beside the active one: the south-east lane's scene
    // takes its tiles' solids, and the house's bits are made again, in the tower's shadow.
    add(2);
    settle(west_sun);
    ATLAS_REQUIRE(w.neighbour() != nullptr);
    CHECK(w.neighbour()->id == m.cells[2]);
    const auto east_shaded = lit_samples(w, east_place);
    ATLAS_REQUIRE(east_shaded.has_value());
    CHECK(*east_shaded < *east_alone);
    CHECK(w.sun()->stats().others == 1);
    // The sun in the east: the south-west lane's scene holds the south-east tower, whose shadow falls on its house.
    settle(east_sun);
    const auto west_shaded = lit_samples(w, west_place);
    ATLAS_REQUIRE(west_shaded.has_value());
    // Without the south-east window (the app's list without it), the south-west house is in the sun again.
    CHECK(w.store().remove(m.windows[3].first));
    w.set_active(m.windows[2].first);
    settle(east_sun);
    ATLAS_REQUIRE(w.active() != nullptr);
    CHECK(w.active()->id == m.cells[2]);
    const auto west_alone = lit_samples(w, west_place);
    ATLAS_REQUIRE(west_alone.has_value());
    CHECK(*west_shaded < *west_alone);
    MESSAGE("the south-east window's lit samples: " << *east_alone << " alone, " << *east_shaded
                                                    << " with the south-west tower across the edge; the south-west "
                                                    << "window's: " << *west_alone << " alone, " << *west_shaded
                                                    << " with the south-east tower");
    (void)session->take_messages();
}

TEST_CASE("the cover asks for a frame cell's levels within the heaps' budget: the near place at L14, one 7 km off at "
          "L13 while it fits, else at L12") {
    // Two windows of cell 525/336, 6 km apart from south to north, a hall of four floors 40 m square in the middle of
    // each, and their cell's levels (load::build_levels: an L13 and an L12 tile each, the hall large enough for the
    // far level's), all in the store as the phone keeps them; the camera 1.6 km from the south window's middle,
    // looking north 70° from down, so the north place lies 7.5 km from the eye, in the coarse level's reach (4.7 to
    // 12 km).
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-levels";
    std::error_code ignored;
    std::filesystem::create_directories(folder, ignored);
    const tiles::TileKey south = tiles::tile_of(14, 523'000'000, 47'500'000);
    const tiles::TileKey north = tiles::tile_of(14, 523'542'800, 47'500'000);
    ATLAS_REQUIRE((south.x >> 4U) == (north.x >> 4U));
    ATLAS_REQUIRE((south.y >> 4U) == (north.y >> 4U));
    const tiles::TileKey north_coarse(13, north.x >> 1U, north.y >> 1U);
    const tiles::TileKey north_far(12, north.x >> 2U, north.y >> 2U);
    ATLAS_REQUIRE(north_far != tiles::TileKey(12, south.x >> 2U, south.y >> 2U));
    const auto middle = [](const tiles::TileKey& k) {
        const std::array<std::int32_t, 4> b = tiles::tile_box(k);
        return std::array<double, 2>{(b[0] + b[2]) / 2e7, (b[1] + b[3]) / 2e7};
    };
    std::vector<std::pair<std::string, std::vector<std::byte>>> packs;
    std::vector<std::span<const std::byte>> windows;
    for (const tiles::TileKey& k : {south, north}) {
        const auto [lat, lon] = middle(k);
        const double dlat = 40.0 / 110540.0;
        const double dlon = 40.0 / (111320.0 * pymath::cos(pymath::radians(lat)));
        std::string geometry;
        for (const auto& [a, o] : {std::pair{0.0, 0.0}, {0.0, dlon}, {dlat, dlon}, {dlat, 0.0}, {0.0, 0.0}}) {
            geometry +=
                std::format(R"({}{{"lat":{:.7f},"lon":{:.7f}}})", geometry.empty() ? "" : ",", lat + a, lon + o);
        }
        const std::string json = std::format(
            R"({{"version":0.6,"elements":[{{"type":"way","id":{},"nodes":[1,2,3,4,1],"tags":{{"building":"yes",)"
            R"("building:levels":"4"}},"geometry":[{}]}}]}})",
            k.y, geometry);
        auto built = load::build_window(std::as_bytes(std::span(json.data(), json.size())), k, load::place_of(k));
        ATLAS_REQUIRE(built.has_value(), built.error().what);
        ATLAS_REQUIRE(built->features > 0);
        packs.emplace_back(std::format("14/{}/{}", k.x, k.y), std::move(built->pack));
    }
    windows.reserve(packs.size());
    for (const auto& [name, pack] : packs) windows.emplace_back(pack);
    auto levels = load::build_levels(windows);
    ATLAS_REQUIRE(levels.has_value(), levels.error().what);
    ATLAS_REQUIRE(levels->size() == 4); // each window's L13 and L12 tile
    for (load::BuiltLevel& l : *levels) {
        packs.emplace_back(std::format("{}/{}/{}", l.key.z, l.key.x, l.key.y), std::move(l.pack));
    }
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    struct Seen {
        std::vector<std::pair<tiles::TileKey, std::uint64_t>> drawn; // the drawn tiles' own keys, their cells drawn
        std::vector<tiles::TileKey> asked;
        std::vector<tiles::TileKey> kept;   // resident under the places in view, not drawn
        std::vector<tiles::TileKey> levels; // the levels' tiles in view, whose files the app keeps (levels_in_view)
        std::uint64_t planned = 0;
        std::size_t coarser = 0;
    };
    // The cover after a second of frames, its budget plan_fraction of the heaps' 64 MB; or, `out` metres given, of a
    // camera looking straight down from 300 m over the south window, whose view holds none of the south L12's other
    // places, the first frame after it then moved out there at once, before any tile is built.
    const auto look = [&](double plan_fraction, double out = 0.0) -> std::optional<Seen> {
        std::vector<std::unique_ptr<frame::Pass>> passes;
        passes.push_back(std::make_unique<BuildProbe>());
        auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, builder.has_value(), builder.error().text());
        std::atomic<double> now{0};
        // moving out: a tile not drawn for 0.1 s goes whatever the heaps hold, as one of a dense view's would
        auto world = scene::World::create(*session->device, (*builder)->passes(),
                                          {.workers = 3,
                                           .idle_seconds = out > 0 ? 0.1 : 2.0,
                                           .keep_fraction = out > 0 ? 0.0 : 0.75,
                                           .plan_fraction = plan_fraction,
                                           .clock = [&now] { return now.load(); }});
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, world.has_value(), world.error().text());
        scene::World& w = **world;
        for (const auto& [name, pack] : packs) {
            std::string file = name;
            std::ranges::replace(file, '/', '-');
            const std::filesystem::path path = folder / (file + ".atlas");
            std::ofstream o(path, std::ios::binary | std::ios::trunc);
            o.write(reinterpret_cast<const char*>(pack.data()), // NOLINT: the pack's bytes as chars
                    static_cast<std::streamsize>(pack.size()));
            o.close();
            const auto joined =
                w.store().add({.id = "window/" + name, .kind = tiles::PackKind::window, .path = path.string()});
            ATLAS_REQUIRE_OR_RETURN(std::nullopt, joined.has_value(), tiles::describe(joined.error()));
        }
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, w.store().packs().size() == 1);
        style::CameraState c = home();
        const auto [lat, lon] = middle(south);
        c.latitude = lat;
        c.longitude = lon;
        c.bearing = 0.0;
        c.pitch = out > 0 ? 0.0 : 70.0;
        c.distance = out > 0 ? 300.0 : 1600.0;
        c.flags = 0;
        (*builder)->set_inputs({.camera = c, .scene = &w});
        std::uint64_t n = 0;
        const auto frames = [&](std::uint64_t count) {
            for (std::uint64_t k = 0; k < count; ++k) {
                ++n;
                now = now.load() + 0.016;
                ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
                w.update((*builder)->state());
                w.residency().wait_idle();
            }
        };
        frames(2);
        w.set_active(std::format("window/14/{}/{}", south.x, south.y));
        frames(60);
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, w.active() != nullptr);
        if (out > 0) {
            c.distance = out;
            (*builder)->set_inputs({.camera = c, .scene = &w});
            ++n;
            now = now.load() + 0.016;
            ATLAS_REQUIRE_OR_RETURN(std::nullopt, (*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
        }
        Seen seen;
        for (const scene::CoverTile& t : w.cover()->tiles()) seen.drawn.emplace_back(t.drawn->key, t.cells);
        for (const scene::Request& r : w.cover()->requests()) seen.asked.push_back(r.key);
        for (const std::uint32_t handle : w.cover()->kept()) {
            for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
                if (t->handle == handle) seen.kept.push_back(t->key);
            }
        }
        seen.levels = w.levels_in_view();
        seen.planned = w.cover()->planned();
        seen.coarser = w.cover()->coarsened();
        CHECK(w.residency().stats().waiting == 0);
        return seen;
    };
    // whether a tile drew, at any of its cells, or at the north place's cell of the far level's (4 × 4 places)
    const auto drew = [](const Seen& s, const tiles::TileKey& k, std::uint64_t cells = ~std::uint64_t{0}) {
        return std::ranges::any_of(s.drawn, [&](const auto& d) { return d.first == k && (d.second & cells) != 0; });
    };
    const std::uint64_t north_cell = std::uint64_t{1} << (((north.y & 3U) * 4U) + (north.x & 3U));
    // Every tile fits: the south place at L14, the north one at L13; nothing asked for is missing.
    const std::optional<Seen> all = look(1.0);
    ATLAS_REQUIRE(all.has_value());
    CHECK(drew(*all, south));
    CHECK(drew(*all, north_coarse));
    CHECK_FALSE(drew(*all, north_far, north_cell));
    CHECK(all->asked.empty());
    CHECK(all->coarser == 0);
    CHECK(all->planned > 0);
    // Each place's coarsest level kept resident under it, not drawn: the south place's L12 under its L14, the north
    // place's under its L13.
    const tiles::TileKey south_far(12, south.x >> 2U, south.y >> 2U);
    CHECK(std::ranges::find(all->kept, south_far) != all->kept.end());
    CHECK(std::ranges::find(all->kept, north_far) != all->kept.end());
    CHECK_FALSE(drew(*all, south_far));
    // The levels' tiles in view for the app to keep their files: the north L13 drawn, then those kept under the places
    // in view (the two L12 among them), each once, and no window (windows_in_view lists those).
    REQUIRE(!all->levels.empty());
    CHECK(all->levels.front() == north_coarse);
    CHECK(std::ranges::find(all->levels, south_far) != all->levels.end());
    CHECK(std::ranges::find(all->levels, north_far) != all->levels.end());
    CHECK(std::ranges::all_of(all->levels, [](const tiles::TileKey& k) { return k.z == 12 || k.z == 13; }));
    for (const tiles::TileKey& k : all->levels) CHECK(std::ranges::count(all->levels, k) == 1);
    // Over the south window from 300 m, then out to 13 km at once (the place 13 km from the eye, beyond the coarse
    // level's 12 km, at its far level), tiles not drawn let go of after 0.1 s: the first frame draws the south L12,
    // kept under its place, not its L14, which goes as no place draws it. Without it kept, the L12 had gone (built as
    // the L14's ancestor, then idle), the L14 stood in for its place while the L12 was built again, and in the heaps of
    // a dense view held the room the L12 tiles around it waited for, which then showed nothing (the Westerkerk zoomed
    // out from 5 to 20 km).
    const std::optional<Seen> zoomed_out = look(1.0, 13'000.0);
    ATLAS_REQUIRE(zoomed_out.has_value());
    CHECK(drew(*zoomed_out, south_far));
    CHECK_FALSE(drew(*zoomed_out, south));
    // Short of that by half the north L13's bytes (the probe's 80: sixteen cells): the plan gives the north place its
    // coarsest level, which every view asks for first, and asks no more for its L13 (built while its bytes were still
    // guessed, then left undrawn for the world to let go of); the south place keeps its L14.
    const double heaps = static_cast<double>(scene::WorldOptions{}.heaps.total);
    const std::optional<Seen> short_of = look(static_cast<double>(all->planned - 40) / heaps);
    ATLAS_REQUIRE(short_of.has_value());
    CHECK(drew(*short_of, south));
    CHECK(drew(*short_of, north_far, north_cell));
    CHECK_FALSE(drew(*short_of, north_coarse));
    CHECK(std::ranges::find(short_of->asked, north_coarse) == short_of->asked.end());
    CHECK(short_of->coarser >= 1);
    CHECK(short_of->planned < all->planned);
    // With no room at all (a budget of a byte): every place's coarsest level and the south place's L14 all the same,
    // whatever they cost (the near view as before the levels), the north place at L12.
    const std::optional<Seen> none = look(1.0 / heaps);
    ATLAS_REQUIRE(none.has_value());
    CHECK(drew(*none, south));
    CHECK(drew(*none, north_far, north_cell));
    CHECK_FALSE(drew(*none, north_coarse));
    CHECK(none->coarser >= 1);
    MESSAGE("the plan: " << all->planned << " bytes with the north place at L13, " << short_of->planned << " at L12 ("
                         << short_of->coarser << " places coarser)");
    (void)session->take_messages();
}

TEST_CASE("a frame cell's levels from every distance: its windows within 4.7 km of the eye, its L13 to 12 km, its L12 "
          "beyond and kept under every place; zooming in and out with the heaps full, the windows and the levels stand "
          "in for each other, each tile built once, and a level's tile that found no room is built once the room has "
          "come") {
    // Two windows of cell 525/336 side by side from south to north, a hall of four floors 40 m square in the middle of
    // each, and their cell's levels (their L13 tile and their L12 tile), all in the store as the phone keeps them; the
    // camera looking straight down at a point 100 m north of the middle between them, so the north window is the
    // larger on the screen. The heaps hold the probe's two windows (272 bytes each) and the L12 (80 bytes) kept under
    // them, and not the L13 (80 bytes) beside them; one worker builds the tiles in the order asked, so their ranges'
    // places in the heaps are the same each run. From 4 km both places are drawn by their windows, within the finest
    // level's 4.7 km, the L12 kept under them. From 13 km by the L12 at once, beyond the coarse level's 12 km, nothing
    // built. From 8.5 km by their L13 (alpha 24 drew its windows alone within 9 km of its target), the L12 kept under
    // it. Back at 4 km the second window finds no room beside the levels, and the L13, standing in until it comes,
    // goes for it (its places keep the L12), each window built once and none found no room. Out to 8.5 km with the
    // heaps full of the windows and the L12: the windows stand in while the L13 comes, the less seen goes for its
    // room, and the L13 is built once; the other goes as tiles not drawn for 0.1 s do here. Back at 8.5 km from 13 km
    // with the heaps full but for a piece too small for the L13: it finds no room, the L12 standing in and asked for as
    // its places' ancestor though resident, and once the test's ranges are back the L13 is built. No frame leaves a
    // window's place without a tile.
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-levels-reach";
    std::error_code ignored;
    std::filesystem::create_directories(folder, ignored);
    const tiles::TileKey south = tiles::tile_of(14, 523'000'000, 47'500'000);
    const tiles::TileKey north(14, south.x, south.y - 1);
    const tiles::TileKey far(12, south.x >> 2U, south.y >> 2U);
    const tiles::TileKey coarse(13, south.x >> 1U, south.y >> 1U);
    ATLAS_REQUIRE(far == tiles::TileKey(12, north.x >> 2U, north.y >> 2U));
    ATLAS_REQUIRE(coarse == tiles::TileKey(13, north.x >> 1U, north.y >> 1U));
    const auto middle = [](const tiles::TileKey& k) {
        const std::array<std::int32_t, 4> b = tiles::tile_box(k);
        return std::array<double, 2>{(b[0] + b[2]) / 2e7, (b[1] + b[3]) / 2e7};
    };
    std::vector<std::pair<std::string, std::vector<std::byte>>> packs;
    std::vector<std::span<const std::byte>> windows;
    for (const tiles::TileKey& k : {south, north}) {
        const auto [lat, lon] = middle(k);
        const double dlat = 40.0 / 110540.0;
        const double dlon = 40.0 / (111320.0 * pymath::cos(pymath::radians(lat)));
        std::string geometry;
        for (const auto& [a, o] : {std::pair{0.0, 0.0}, {0.0, dlon}, {dlat, dlon}, {dlat, 0.0}, {0.0, 0.0}}) {
            geometry +=
                std::format(R"({}{{"lat":{:.7f},"lon":{:.7f}}})", geometry.empty() ? "" : ",", lat + a, lon + o);
        }
        const std::string json = std::format(
            R"({{"version":0.6,"elements":[{{"type":"way","id":{},"nodes":[1,2,3,4,1],"tags":{{"building":"yes",)"
            R"("building:levels":"4"}},"geometry":[{}]}}]}})",
            k.y, geometry);
        auto built = load::build_window(std::as_bytes(std::span(json.data(), json.size())), k, load::place_of(k));
        ATLAS_REQUIRE(built.has_value(), built.error().what);
        packs.emplace_back(std::format("14/{}/{}", k.x, k.y), std::move(built->pack));
    }
    windows.reserve(packs.size());
    for (const auto& [name, pack] : packs) windows.emplace_back(pack);
    auto levels = load::build_levels(windows);
    ATLAS_REQUIRE(levels.has_value(), levels.error().what);
    ATLAS_REQUIRE(levels->size() == 2); // their L13 and their L12
    for (load::BuiltLevel& l : *levels) {
        packs.emplace_back(std::format("{}/{}/{}", l.key.z, l.key.x, l.key.y), std::move(l.pack));
    }
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    auto owned = std::make_unique<BuildProbe>();
    const BuildProbe* probe = owned.get();
    passes.push_back(std::move(owned));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0};
    // 688 bytes: the windows and the L12 (624), not the L13 beside them (704)
    auto world = scene::World::create(*session->device, (*builder)->passes(),
                                      {.workers = 1,
                                       .idle_seconds = 0.1,
                                       .keep_fraction = 0.0,
                                       .heaps = {.initial = 688, .total = 688},
                                       .sun = {.enabled = false},
                                       .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    for (const auto& [name, pack] : packs) {
        std::string file = name;
        std::ranges::replace(file, '/', '-');
        const std::filesystem::path path = folder / (file + ".atlas");
        std::ofstream o(path, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(pack.data()), // NOLINT: the pack's bytes as chars
                static_cast<std::streamsize>(pack.size()));
        o.close();
        const auto joined =
            w.store().add({.id = "window/" + name, .kind = tiles::PackKind::window, .path = path.string()});
        ATLAS_REQUIRE(joined.has_value(), tiles::describe(joined.error()));
    }
    style::CameraState c = home();
    c.latitude = ((middle(south)[0] + middle(north)[0]) / 2) + (100.0 / 110540.0);
    c.longitude = middle(south)[1];
    c.bearing = 0.0;
    c.pitch = 0.0;
    c.flags = 0;
    std::uint64_t n = 0;
    std::size_t most_holes = 0;
    // `count` frames from `distance`, each frame's retired ranges freed after it (as the heaps' globals do as a frame
    // is recorded), the most places of a window a frame left without a tile among them
    const auto frames = [&](double distance, std::uint64_t count) {
        c.distance = distance;
        (*builder)->set_inputs({.camera = c, .scene = &w});
        most_holes = 0;
        for (std::uint64_t k = 0; k < count; ++k) {
            ++n;
            now = now.load() + 0.016;
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
            w.residency().wait_idle();
            w.heaps()->bound(n);
            w.heaps()->collect(n);
            if (n > 3) most_holes = std::max(most_holes, w.cover()->near_holes());
        }
    };
    const auto drew = [&w](const tiles::TileKey& k) {
        return std::ranges::any_of(w.cover()->tiles(), [&k](const scene::CoverTile& t) { return t.drawn->key == k; });
    };
    const auto resident = [&w](const tiles::TileKey& k) {
        return std::ranges::any_of(w.residency().resident(), [&k](const auto& t) { return t->key == k; });
    };
    const auto kept = [&w](const tiles::TileKey& k) {
        return std::ranges::any_of(w.cover()->kept(), [&w, &k](std::uint32_t handle) {
            return std::ranges::any_of(w.residency().resident(),
                                       [&](const auto& t) { return t->handle == handle && t->key == k; });
        });
    };
    const auto wanted_of_the_phone = [&w](const tiles::TileKey& k) {
        const std::vector<tiles::TileKey> wanted = w.wanted_levels();
        return std::ranges::find(wanted, k) != wanted.end();
    };
    frames(4'000.0, 2);
    w.set_active(std::format("window/14/{}/{}", south.x, south.y));
    frames(4'000.0, 60);
    ATLAS_REQUIRE(w.active() != nullptr);
    // within 4.7 km: the windows, the L12 kept under them
    CHECK(drew(south));
    CHECK(drew(north));
    CHECK_FALSE(drew(far));
    CHECK(kept(far));
    CHECK_FALSE(resident(coarse));
    CHECK(w.residency().resident().size() == 3);
    CHECK(w.levels_in_view() == std::vector<tiles::TileKey>{far}); // its file kept while the places keep it
    CHECK_FALSE(wanted_of_the_phone(far));                         // the store holds it
    CHECK(w.far_of(4'000.0) == scene::WorldOptions{}.far);
    CHECK(w.cover()->holes() == 0);
    CHECK(w.cover()->missing() == 0);
    CHECK(probe->built.load() == 3);
    // beyond 12 km: the L12 at once, the windows not asked for
    frames(13'000.0, 60);
    CHECK(drew(far));
    CHECK_FALSE(drew(coarse));
    CHECK(w.residency().resident().size() == 1);
    CHECK(w.cover()->requests().empty());
    CHECK(w.levels_in_view() == std::vector<tiles::TileKey>{far});
    CHECK(w.far_of(13'000.0) == 26'000.0);
    CHECK(w.cover()->holes() == 0);
    CHECK(most_holes == 0);
    CHECK(probe->built.load() == 3);
    // from 8.5 km: the L13, the L12 kept under it
    frames(8'500.0, 60);
    CHECK(drew(coarse));
    CHECK_FALSE(drew(far));
    CHECK_FALSE(drew(south));
    CHECK_FALSE(drew(north));
    CHECK(kept(far));
    CHECK(w.residency().resident().size() == 2);
    CHECK(w.levels_in_view() == std::vector<tiles::TileKey>{coarse, far});
    CHECK(w.far_of(8'500.0) == 17'000.0);
    CHECK(w.cover()->holes() == 0);
    CHECK(most_holes == 0);
    CHECK(probe->built.load() == 4);
    // back at 4 km: the windows, the second in the L13's room
    frames(4'000.0, 60);
    CHECK(drew(south));
    CHECK(drew(north));
    CHECK_FALSE(drew(coarse));
    CHECK_FALSE(resident(coarse));
    CHECK(kept(far));
    CHECK(w.residency().resident().size() == 3);
    CHECK(w.cover()->holes() == 0);
    CHECK(w.cover()->missing() == 0);
    CHECK(most_holes == 0);
    CHECK(probe->built.load() == 6);
    CHECK(w.residency().stats().failed == 0);
    // out to 8.5 km with the heaps full: the L13 in a window's room
    frames(8'500.0, 60);
    CHECK(drew(coarse));
    CHECK_FALSE(resident(south));
    CHECK_FALSE(resident(north));
    CHECK(kept(far));
    CHECK(w.cover()->holes() == 0);
    CHECK(most_holes == 0);
    CHECK(probe->built.load() == 7);
    CHECK(w.residency().stats().failed == 0);
    // out to 13 km: the L12 drawn, the L13 gone as not drawn
    frames(13'000.0, 60);
    CHECK(drew(far));
    CHECK(w.residency().resident().size() == 1);
    CHECK(w.cover()->holes() == 0);
    CHECK(most_holes == 0);
    CHECK(probe->built.load() == 7);
    // back at 8.5 km, the heaps full but for a piece too small for the L13, then the test's ranges back
    std::vector<scene::HeapRange> blockers; // the heaps' free bytes but 48, in the pieces they are free in
    for (std::uint32_t size = 512; size >= 16 && w.heaps()->free_bytes() > 48;) {
        auto r = w.heaps()->allocate(
            scene::HeapKind::points,
            std::min<std::uint32_t>(size, static_cast<std::uint32_t>(w.heaps()->free_bytes() - 48)));
        if (r) {
            blockers.push_back(*r);
        } else {
            size /= 2;
        }
    }
    ATLAS_REQUIRE(w.heaps()->free_bytes() <= 48);
    frames(8'500.0, 20);
    CHECK(drew(far)); // standing in
    CHECK_FALSE(drew(coarse));
    CHECK(w.residency().stats().failed == 1);
    CHECK(std::ranges::any_of(w.cover()->requests(), [&far](const scene::Request& r) { return r.key == far; }));
    for (const scene::HeapRange& r : blockers) w.heaps()->retire(r, n);
    frames(8'500.0, 20);
    CHECK(drew(coarse));
    CHECK(w.cover()->holes() == 0);
    CHECK(probe->built.load() == 8);
    CHECK(w.residency().stats().failed == 1);
    // In to 4 km with the levels' bytes over the heaps' high end (the L13, the L12, and a far view's other levels, the
    // test's ranges, which go as tiles not drawn do): the windows come back from the low end and the L13 goes, the
    // bytes free one piece between the windows and the L12, which a window's walls that size take. Placed among the
    // windows, the levels left pieces between them too small for one (Alkmaar after a pinch out to 12 km and back:
    // 37.7 MB free and no piece of 6.05 MB).
    std::vector<scene::HeapRange> far_levels;
    for (const std::uint32_t size : {16U, 32U}) {
        auto r = w.heaps()->allocate(scene::HeapKind::ground, size, 16, scene::HeapEnd::high);
        REQUIRE(r.has_value());
        far_levels.push_back(*r);
    }
    frames(4'000.0, 1);
    for (const scene::HeapRange& r : far_levels) w.heaps()->retire(r, n);
    frames(4'000.0, 60);
    CHECK(drew(south));
    CHECK(drew(north));
    CHECK_FALSE(resident(coarse));
    CHECK(kept(far));
    CHECK(w.cover()->holes() == 0);
    CHECK(w.cover()->missing() == 0);
    CHECK(most_holes == 0);
    CHECK(probe->built.load() == 10);
    CHECK(w.heaps()->largest_free() == w.heaps()->free_bytes());
    auto big = w.heaps()->allocate(scene::HeapKind::walls, static_cast<std::uint32_t>(w.heaps()->free_bytes()), 16);
    CHECK(big.has_value());
    if (big) w.heaps()->retire(*big, n);
    MESSAGE(w.tiles_line());
    (void)session->take_messages();
}

namespace {

/// The coarse level's place (the case below, and the sun's kept parts over it): two windows of cell 525/336 side by
/// side from south to north, and their cell's levels, its L13 and its L12. In the south window a tower 60 m tall and
/// 12 m square at its middle and a house 8 m tall 30 m east of it, in the north window a house alike at its middle.
struct LevelsPlace {
    static constexpr std::int64_t tower = 10;
    static constexpr std::int64_t south_house = 11;
    static constexpr std::int64_t north_house = 12;
    tiles::TileKey south;
    tiles::TileKey north;
    tiles::TileKey coarse;
    /// Each pack by its name (its window's id after `window/`), the windows first.
    std::vector<std::pair<std::string, std::vector<std::byte>>> packs;
};

/// The middle of place `k`: {lat, lon}.
[[nodiscard]] std::array<double, 2> middle_of(const tiles::TileKey& k) {
    const std::array<std::int32_t, 4> b = tiles::tile_box(k);
    return {(b[0] + b[2]) / 2e7, (b[1] + b[3]) / 2e7};
}

/// The coarse level's place built, or why it was not.
[[nodiscard]] std::expected<LevelsPlace, std::string> levels_place() {
    LevelsPlace out;
    out.south = tiles::tile_of(14, 523'000'000, 47'500'000);
    out.north = tiles::TileKey(14, out.south.x, out.south.y - 1);
    out.coarse = tiles::TileKey(13, out.south.x >> 1U, out.south.y >> 1U);
    if (out.coarse != tiles::TileKey(13, out.north.x >> 1U, out.north.y >> 1U)) {
        return std::unexpected(std::string("the two places are not of one L13"));
    }
    // a building `side` metres square whose middle lies `east` metres east of the middle of place `k`
    const auto building = [](const tiles::TileKey& k, std::int64_t id, std::string_view tags, double east,
                             double side) {
        const auto [lat, lon] = middle_of(k);
        const double kx = 111320.0 * pymath::cos(pymath::radians(lat));
        const double south_lat = lat - (side / 2 / 110540.0);
        const double west_lon = lon + ((east - (side / 2)) / kx);
        const double dlat = side / 110540.0;
        const double dlon = side / kx;
        std::string geometry;
        for (const auto& [a, o] : {std::pair{0.0, 0.0}, {0.0, dlon}, {dlat, dlon}, {dlat, 0.0}, {0.0, 0.0}}) {
            geometry += std::format(R"({}{{"lat":{:.7f},"lon":{:.7f}}})", geometry.empty() ? "" : ",", south_lat + a,
                                    west_lon + o);
        }
        return std::format(R"({{"type":"way","id":{},"nodes":[1,2,3,4,1],"tags":{{{}}},"geometry":[{}]}})", id, tags,
                           geometry);
    };
    for (const tiles::TileKey& k : {out.south, out.north}) {
        const std::string ways =
            k == out.south ? building(k, LevelsPlace::tower, R"("building":"yes","height":"60")", 0.0, 12.0) + "," +
                                 building(k, LevelsPlace::south_house, R"("building":"house","height":"8")", 30.0, 8.0)
                           : building(k, LevelsPlace::north_house, R"("building":"house","height":"8")", 0.0, 8.0);
        const std::string json = std::format(R"({{"version":0.6,"elements":[{}]}})", ways);
        auto built = load::build_window(std::as_bytes(std::span(json.data(), json.size())), k, load::place_of(k));
        if (!built) return std::unexpected(built.error().what);
        out.packs.emplace_back(std::format("14/{}/{}", k.x, k.y), std::move(built->pack));
    }
    std::vector<std::span<const std::byte>> windows;
    windows.reserve(out.packs.size());
    for (const auto& [name, pack] : out.packs) windows.emplace_back(pack);
    auto levels = load::build_levels(windows);
    if (!levels) return std::unexpected(levels.error().what);
    if (levels->size() != 2) return std::unexpected(std::format("{} levels, not an L13 and an L12", levels->size()));
    for (load::BuiltLevel& l : *levels) {
        out.packs.emplace_back(std::format("{}/{}/{}", l.key.z, l.key.x, l.key.y), std::move(l.pack));
    }
    return out;
}

/// Writes each of `packs` under `folder`, a file of its own, and adds it to the world's store as window
/// `window/<name>`; empty, or why one was not.
[[nodiscard]] std::string join_windows(scene::World& w, const std::filesystem::path& folder,
                                       const std::vector<std::pair<std::string, std::vector<std::byte>>>& packs) {
    std::error_code ignored;
    std::filesystem::create_directories(folder, ignored);
    for (const auto& [name, pack] : packs) {
        std::string file = name;
        std::ranges::replace(file, '/', '-');
        const std::filesystem::path path = folder / (file + ".atlas");
        std::ofstream o(path, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(pack.data()), // NOLINT: the pack's bytes as chars
                static_cast<std::streamsize>(pack.size()));
        o.close();
        if (!o) return std::format("{} not written", path.string());
        const auto joined =
            w.store().add({.id = "window/" + name, .kind = tiles::PackKind::window, .path = path.string()});
        if (!joined) return tiles::describe(joined.error());
    }
    return {};
}

/// A tile's bits as the sun's kept parts are held to a whole build's: every field of sun::TileBits but the bucket's
/// sun, which its key stands for; the quay pieces and the mirrors' first samples by value.
struct HeldBits {
    using Piece =
        std::tuple<std::uint32_t, double, double, double, double, std::uint32_t, std::uint32_t, std::uint32_t>;
    std::vector<std::uint64_t> words;
    std::uint32_t count = 0;
    std::uint32_t windows_from = 0;
    std::uint32_t crowns_from = 0;
    bool windows = false;
    std::uint64_t bucket = 0;
    std::uint64_t context = 0;
    std::vector<Piece> quays;
    std::vector<std::uint32_t> reflections;
    bool operator==(const HeldBits&) const = default;
};

[[nodiscard]] HeldBits held_bits(const sun::TileBits& b) {
    HeldBits out{.words = b.words,
                 .count = b.count,
                 .windows_from = b.windows_from,
                 .crowns_from = b.crowns_from,
                 .windows = b.windows,
                 .bucket = b.bucket,
                 .context = b.context,
                 .quays = {},
                 .reflections = {}};
    if (b.quays) {
        out.quays.reserve(b.quays->size());
        for (const sun::QuayPiece& q : *b.quays) {
            out.quays.emplace_back(q.record, q.ax, q.az, q.bx, q.bz, q.sample, q.bands, q.columns);
        }
    }
    if (b.reflections) out.reflections = *b.reflections;
    return out;
}

/// What differs between bits `a` and `b`, field by field (empty: nothing).
[[nodiscard]] std::string held_difference(const HeldBits& a, const HeldBits& b) {
    std::string out;
    const auto note = [&out](bool differs, std::string_view what) {
        if (differs) out += std::format("{}{}", out.empty() ? "" : ", ", what);
    };
    note(a.count != b.count, std::format("{} samples against {}", a.count, b.count));
    std::size_t bits = 0;
    for (std::size_t i = 0; i < std::min(a.words.size(), b.words.size()); ++i) {
        bits += static_cast<std::size_t>(std::popcount(a.words[i] ^ b.words[i]));
    }
    note(a.words != b.words, std::format("{} bits other", bits));
    note(a.windows_from != b.windows_from || a.crowns_from != b.crowns_from || a.windows != b.windows,
         "its groups' starts");
    note(a.bucket != b.bucket, "the bucket");
    note(a.context != b.context, "the context");
    note(a.quays != b.quays, std::format("{} quay pieces against {}", a.quays.size(), b.quays.size()));
    note(a.reflections != b.reflections, "the mirrors' samples");
    return out;
}

/// Each step's bits, by tile (its packed key).
using HeldSteps = std::vector<std::map<std::uint64_t, HeldBits>>;

/// The bits of each tile of pack `pack` resident in the world that has bits in lane `lane` of its sun, drawn or not
/// (a stand-in ancestor has none), added to `out`.
void add_resident_bits(scene::World& w, std::string_view pack, scene::SunGlobals::LaneOf lane, double now,
                       std::map<std::uint64_t, HeldBits>& out) {
    const sun::BitTiles& bits = w.sun()->bits(lane);
    for (const std::shared_ptr<const scene::ResidentTile>& r : w.residency().resident()) {
        if (r->pack != pack) continue;
        const std::optional<sun::TileView> v = bits.view(r->key, now);
        if (v && v->now) out[r->key.packed()] = held_bits(*v->now);
    }
}

/// Holds each step of `kept` to the same step of `whole`: the same tiles with bits, and each one's bits the same; the
/// tiles held, counted.
std::size_t hold_steps(const HeldSteps& kept, const HeldSteps& whole) {
    ATLAS_REQUIRE_OR_RETURN(0, kept.size() == whole.size());
    std::size_t held = 0;
    for (std::size_t s = 0; s < kept.size(); ++s) {
        CAPTURE(s);
        CHECK(!kept[s].empty());
        CHECK(kept[s].size() == whole[s].size());
        for (const auto& [key, bits] : whole[s]) {
            const tiles::TileKey k = tiles::TileKey::unpack(key);
            const auto it = kept[s].find(key);
            CHECK_MESSAGE(it != kept[s].end(), std::format("{}/{}/{} has no bits with parts kept", k.z, k.x, k.y));
            if (it == kept[s].end()) continue;
            CHECK_MESSAGE(it->second == bits, std::format("{}/{}/{}'s bits differ from a whole build's: {}", k.z, k.x,
                                                          k.y, held_difference(it->second, bits)));
            ++held;
        }
    }
    return held;
}

} // namespace

TEST_CASE("a frame cell's coarse level in the sun's scene: each place's buildings from the tile that draws it, a "
          "window whose place its L13 draws out of the scene with its bits kept, and the L13's walls in a tower's "
          "shadow as the window's are") {
    // Two windows of cell 525/336 side by side from south to north (as the levels' test above), and their cell's
    // levels: in the south window a tower 60 m tall and 12 m square at its middle and a house 8 m tall 30 m east of it,
    // in the north window a house alike at its middle. The sun low in the west (270°, 15° up) puts the tower's shadow
    // over the south house's west wall, the north house's in the sun. From 4 km, looking straight down, both places
    // are drawn from their windows: the scene holds the two windows and their three solids, the south house's west
    // wall shaded. From 8.5 km both are drawn from their L13: the scene holds it alone with the same three solids (the
    // windows out of it, their bits kept while they are resident), its south house's west wall shaded as the window's
    // was and the north house's lit. From 5.5 km at 60° of pitch toward the north window's middle, the south place's
    // buildings 4.3 km from the eye are drawn from its window and the north's, 5.5 km off, from the L13, which takes
    // the north place's cells alone: three solids again, no building twice. Then the south window leaves the cell's
    // pack, its levels kept: from 4 km the south place is drawn from the L13, the tower among its solids though no
    // window of the pack holds it, and the march reaches the tower's top (the scene's tallest solid is taken at each
    // zoom its tiles are of, the L13's too), the south house's west wall shaded.
    const auto made = levels_place();
    ATLAS_REQUIRE(made.has_value(), made.error());
    const tiles::TileKey south = made->south;
    const tiles::TileKey north = made->north;
    const tiles::TileKey coarse = made->coarse;
    constexpr std::int64_t south_house = LevelsPlace::south_house;
    constexpr std::int64_t north_house = LevelsPlace::north_house;
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<BuildProbe>());
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0};
    auto world = scene::World::create(*session->device, (*builder)->passes(),
                                      {.workers = 1, .sun = {.threads = 2}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    const std::string joined =
        join_windows(w, std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-levels-sun", made->packs);
    ATLAS_REQUIRE(joined.empty(), joined);
    ATLAS_REQUIRE(w.sun() != nullptr);
    const style::ThemeBlock west_sun = sun_at(270.0, 15.0);
    style::CameraState c = home();
    c.bearing = 0.0;
    c.flags = 0;
    std::uint64_t n = 0;
    // frames until the tiles are in and the sun has made their bits, then one to draw them
    const auto settle = [&](double lat, double lon, double distance, double pitch) {
        c.latitude = lat;
        c.longitude = lon;
        c.distance = distance;
        c.pitch = pitch;
        (*builder)->set_inputs({.camera = c, .theme = west_sun, .scene = &w});
        for (int k = 0; k < 40; ++k) {
            ++n;
            now = now.load() + 0.016;
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
            w.residency().wait_idle();
            w.sun()->wait_idle();
        }
        now = now.load() + 1.0;
        ++n;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
    };
    const auto drew = [&w](const tiles::TileKey& k) {
        return std::ranges::any_of(w.cover()->tiles(), [&k](const scene::CoverTile& t) { return t.drawn->key == k; });
    };
    // the newest bits of the drawn tile `k` (null: not drawn with bits)
    const auto bits_of = [&w](const tiles::TileKey& k) -> const sun::TileBits* {
        for (const scene::CoverTile& t : w.cover()->tiles()) {
            if (t.drawn->key == k && t.sun && t.sun_base != scene::no_sun) return t.sun->now.get();
        }
        return nullptr;
    };
    // the sample of building `id`'s west wall in tile `k`, its walls as one cell each (a window's from 460 m, a level's
    // at any distance), made at the ladder level it is drawn at
    const auto west_wall = [&w](const tiles::TileKey& k, std::int64_t id) -> std::optional<std::uint32_t> {
        const scene::CoverTile* drawn = nullptr;
        for (const scene::CoverTile& t : w.cover()->tiles()) {
            if (t.drawn->key == k) drawn = &t;
        }
        if (drawn == nullptr) return std::nullopt;
        const std::vector<tiles::StoreHit> hits = w.store().find(k);
        if (hits.empty()) return std::nullopt;
        tiles::Zstd zstd;
        tiles::TileDecoder decoder;
        Arena arena(std::size_t{1} << 20U, Growth::grows, "the sun's levels test");
        std::vector<std::byte> raw;
        const auto tile = w.store().decode(hits[0], zstd, decoder, arena, raw);
        if (!tile) return std::nullopt;
        const tiles::Layer* layer = tile->layer(tiles::LayerId::building);
        if (layer == nullptr) return std::nullopt;
        const sun::SunTile st =
            sun::make_tile(*tile, *hits[0].pack->pack.head(), sun::Region{}, drawn->drawn->level, {});
        const sun::TileSamples& s = st.samples;
        for (std::uint32_t i = 0; i < s.size(); ++i) {
            if (s.kind[i] != sun::Kind::wall || s.source[i] != sun::Source::building || s.face[i] == sun::no_face) {
                continue;
            }
            if (layer->integer(tiles::building::id, s.owner[i]) == id && s.nx[s.face[i]] < -0.9) return i;
        }
        return std::nullopt;
    };
    const auto [south_lat, south_lon] = middle_of(south);
    const auto [north_lat, north_lon] = middle_of(north);
    const double between = (south_lat + north_lat) / 2;
    w.set_active(std::format("window/14/{}/{}", south.x, south.y));

    // From 4 km: both places from their windows, the scene the two windows' three solids, the house in the shadow.
    settle(between, south_lon, 4'000.0, 0.0);
    ATLAS_REQUIRE(w.active() != nullptr);
    CHECK(drew(south));
    CHECK(drew(north));
    CHECK_FALSE(drew(coarse));
    CHECK(w.sun()->stats().tiles == 2);
    CHECK(w.sun()->stats().solids == 3);
    const sun::TileBits* window_bits = bits_of(south);
    const std::optional<std::uint32_t> window_wall = west_wall(south, south_house);
    ATLAS_REQUIRE(window_bits != nullptr);
    ATLAS_REQUIRE(window_wall.has_value());
    CHECK_FALSE(window_bits->bit(*window_wall)); // in the tower's shadow
    const std::optional<std::uint32_t> lit_wall = west_wall(north, north_house);
    ATLAS_REQUIRE(lit_wall.has_value());
    ATLAS_REQUIRE(bits_of(north) != nullptr);
    CHECK(bits_of(north)->bit(*lit_wall));

    // From 8.5 km: both from the L13, the scene it alone with the same three solids, the windows' bits kept.
    settle(between, south_lon, 8'500.0, 0.0);
    CHECK(drew(coarse));
    CHECK_FALSE(drew(south));
    CHECK_FALSE(drew(north));
    CHECK(w.sun()->stats().tiles == 1);
    CHECK(w.sun()->stats().solids == 3);
    const sun::TileBits* coarse_bits = bits_of(coarse);
    ATLAS_REQUIRE(coarse_bits != nullptr);
    CHECK(coarse_bits->windows_from == coarse_bits->count); // a level's walls have no windows
    const std::optional<std::uint32_t> shaded = west_wall(coarse, south_house);
    const std::optional<std::uint32_t> sunny = west_wall(coarse, north_house);
    ATLAS_REQUIRE(shaded.has_value());
    ATLAS_REQUIRE(sunny.has_value());
    CHECK_FALSE(coarse_bits->bit(*shaded));
    CHECK(coarse_bits->bit(*sunny));
    CHECK(w.sun()->bits().view(south, now.load()).has_value());
    CHECK(w.sun()->bits().view(north, now.load()).has_value());

    // From 5.5 km at 60° toward the north window's middle: the south place from its window, the north from the L13.
    settle(north_lat, north_lon, 5'500.0, 60.0);
    CHECK(drew(south));
    CHECK_FALSE(drew(north));
    CHECK(drew(coarse));
    CHECK(w.sun()->stats().tiles == 2);
    CHECK(w.sun()->stats().solids == 3);
    ATLAS_REQUIRE(bits_of(coarse) != nullptr);
    ATLAS_REQUIRE(bits_of(south) != nullptr);
    CHECK(bits_of(coarse)->bit(*sunny));
    CHECK_FALSE(bits_of(south)->bit(*window_wall));

    // The south window off the phone (the windows' budget trims it, or it has not come yet: the levels come before the
    // windows), its levels kept: the cell's pack holds the north window, the L13 and the L12. From 4 km the south place
    // is drawn from the L13 standing in for its window, which brings the tower into the scene though no window of the
    // pack holds it, and the march reaches the tower's top: the south house's west wall is in its shadow.
    CHECK(w.store().remove(std::format("window/14/{}/{}", south.x, south.y)));
    w.set_active(std::format("window/14/{}/{}", north.x, north.y));
    settle(between, south_lon, 4'000.0, 0.0);
    CHECK(drew(coarse));
    CHECK(drew(north));
    CHECK_FALSE(drew(south));
    CHECK(w.sun()->stats().tiles == 2);
    CHECK(w.sun()->stats().solids == 3);
    CHECK(w.sun()->stats().failed == 0);
    const std::optional<std::uint32_t> left = west_wall(coarse, south_house);
    ATLAS_REQUIRE(left.has_value());
    ATLAS_REQUIRE(bits_of(coarse) != nullptr);
    CHECK_FALSE(bits_of(coarse)->bit(*left));
    MESSAGE(w.tiles_line());
    (void)session->take_messages();
}

TEST_CASE("the sun's scenes keep each tile's part over a frame cell's levels: over the coarse level's steps (its L13 "
          "taking every place's cells, then the north place's alone, then the south's), and the sun moved after the "
          "last, every resident tile's bits are those of scenes built whole") {
    // The coarse level's place and steps (the case above), run with the sun's scenes taking the last one's parts and
    // built whole. The L13 is in the scene from 8.5 km with every place's cells, from 5.5 km at 60° of pitch with the
    // north place's alone (the south's drawn from its window), and from 4 km once the south window is gone with the
    // south place's alone: its chunk and its ladder level the same each time and its cells other, so no scene takes
    // the last one's L13 (nor its windows, which the scene before held) and every part is made, as built whole. Then
    // the sun moved: every tile's bits of another bucket from the scene as it was.
    const auto made = levels_place();
    ATLAS_REQUIRE(made.has_value(), made.error());
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    const auto [south_lat, south_lon] = middle_of(made->south);
    const auto [north_lat, north_lon] = middle_of(made->north);
    const double between = (south_lat + north_lat) / 2;
    const std::string cell = tiles::Store::cell_id(tiles::TileKey(tiles::Store::cell_level,
                                                                  made->south.x >> (14U - tiles::Store::cell_level),
                                                                  made->south.y >> (14U - tiles::Store::cell_level)));
    struct Run {
        HeldSteps steps; // each step's resident tiles' bits
        scene::SunStats stats;
    };
    // (filling `out`: a failed ATLAS_REQUIRE returns from the lambda)
    const auto run = [&](bool keep, Run& out) {
        std::vector<std::unique_ptr<frame::Pass>> passes;
        passes.push_back(std::make_unique<BuildProbe>());
        auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
        ATLAS_REQUIRE(builder.has_value(), builder.error().text());
        std::atomic<double> now{0};
        auto world =
            scene::World::create(*session->device, (*builder)->passes(),
                                 {.workers = 1, .sun = {.threads = 2}, .clock = [&now] { return now.load(); }});
        ATLAS_REQUIRE(world.has_value(), world.error().text());
        scene::World& w = **world;
        const std::string joined = join_windows(
            w, std::filesystem::path(ATLAS_TEST_SCRATCH) / (keep ? "world-levels-kept" : "world-levels-whole"),
            made->packs);
        ATLAS_REQUIRE(joined.empty(), joined);
        ATLAS_REQUIRE(w.sun() != nullptr);
        w.sun()->keep_parts(keep);
        style::CameraState c = home();
        c.bearing = 0.0;
        c.flags = 0;
        std::uint64_t n = 0;
        const auto settle = [&](double lat, double lon, double distance, double pitch, const style::ThemeBlock& theme) {
            c.latitude = lat;
            c.longitude = lon;
            c.distance = distance;
            c.pitch = pitch;
            (*builder)->set_inputs({.camera = c, .theme = theme, .scene = &w});
            for (int k = 0; k < 40; ++k) {
                ++n;
                now = now.load() + 0.016;
                ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
                w.update((*builder)->state());
                w.residency().wait_idle();
                w.sun()->wait_idle();
            }
            now = now.load() + 1.0;
            ++n;
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
            ATLAS_REQUIRE(w.active() != nullptr);
            CHECK(w.active()->id == cell);
            add_resident_bits(w, cell, scene::SunGlobals::LaneOf::active, now.load(), out.steps.emplace_back());
        };
        const style::ThemeBlock west_sun = sun_at(270.0, 15.0);
        w.set_active(std::format("window/14/{}/{}", made->south.x, made->south.y));
        settle(between, south_lon, 4'000.0, 0.0, west_sun);
        settle(between, south_lon, 8'500.0, 0.0, west_sun);
        settle(north_lat, north_lon, 5'500.0, 60.0, west_sun);
        CHECK(w.store().remove(std::format("window/14/{}/{}", made->south.x, made->south.y)));
        w.set_active(std::format("window/14/{}/{}", made->north.x, made->north.y));
        settle(between, south_lon, 4'000.0, 0.0, west_sun);
        settle(between, south_lon, 4'000.0, 0.0, sun_at(240.0, 22.0));
        out.stats = w.sun()->stats();
    };

    Run kept;
    Run whole;
    run(true, kept);
    run(false, whole);
    const std::size_t tiles = hold_steps(kept.steps, whole.steps);
    // The L13 had bits in the last four steps, made from other cells in the second, third and fourth: a place outside
    // its cells is lit as its faces turn to the sun, with no march (sun::leave_out), so the south house's west wall is
    // in the tower's shadow with every place's cells and with the south's, and lit with the north's alone.
    ATLAS_REQUIRE(whole.steps.size() == 5);
    const std::uint64_t coarse = made->coarse.packed();
    for (std::size_t s = 1; s < whole.steps.size(); ++s) {
        CAPTURE(s);
        CHECK(whole.steps[s].contains(coarse));
    }
    if (whole.steps[1].contains(coarse) && whole.steps[2].contains(coarse) && whole.steps[3].contains(coarse)) {
        CHECK(whole.steps[2].at(coarse).words != whole.steps[1].at(coarse).words);
        CHECK(whole.steps[3].at(coarse).words != whole.steps[2].at(coarse).words);
    }
    CHECK(kept.stats.scenes > 1);
    CHECK(kept.stats.parts_kept == 0); // no scene's L13 taken
    CHECK(kept.stats.parts_made == whole.stats.parts_made);
    CHECK(whole.stats.parts_kept == 0);
    CHECK(kept.stats.failed == 0);
    CHECK(whole.stats.failed == 0);
    MESSAGE(std::format("{} steps, {} resident tiles' bits equal over them; kept: {} scenes, {} parts kept, {} made; "
                        "whole: {} scenes, {} parts made",
                        whole.steps.size(), tiles, kept.stats.scenes, kept.stats.parts_kept, kept.stats.parts_made,
                        whole.stats.scenes, whole.stats.parts_made));
    (void)session->take_messages();
}

TEST_CASE("a place whose pack holds no coarser tile is drawn within the cover's reach before the levels, 12 km") {
    // Two windows of cell 525/336, 6 km apart from south to north, a hall of four floors 40 m square in the middle of
    // each, and no levels (a cell before the phone took them, windows outside the countries); the camera looking north
    // 70° from down at the south window's middle. From 7 km the cover reaches 14 km (twice the distance), but the
    // north place, 12.7 km from the eye, has no coarser tile and is not drawn: drawn with their own tiles out to the
    // levels' 30 km, a cell's windows took the heaps a place apiece. From 6 km it lies 11.8 km off and is drawn.
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-reach";
    std::error_code ignored;
    std::filesystem::create_directories(folder, ignored);
    const tiles::TileKey south = tiles::tile_of(14, 523'000'000, 47'500'000);
    const tiles::TileKey north = tiles::tile_of(14, 523'542'800, 47'500'000);
    ATLAS_REQUIRE((south.x >> 4U) == (north.x >> 4U));
    ATLAS_REQUIRE((south.y >> 4U) == (north.y >> 4U));
    const auto middle = [](const tiles::TileKey& k) {
        const std::array<std::int32_t, 4> b = tiles::tile_box(k);
        return std::array<double, 2>{(b[0] + b[2]) / 2e7, (b[1] + b[3]) / 2e7};
    };
    std::vector<std::pair<std::string, std::vector<std::byte>>> packs;
    for (const tiles::TileKey& k : {south, north}) {
        const auto [lat, lon] = middle(k);
        const double dlat = 40.0 / 110540.0;
        const double dlon = 40.0 / (111320.0 * pymath::cos(pymath::radians(lat)));
        std::string geometry;
        for (const auto& [a, o] : {std::pair{0.0, 0.0}, {0.0, dlon}, {dlat, dlon}, {dlat, 0.0}, {0.0, 0.0}}) {
            geometry +=
                std::format(R"({}{{"lat":{:.7f},"lon":{:.7f}}})", geometry.empty() ? "" : ",", lat + a, lon + o);
        }
        const std::string json = std::format(
            R"({{"version":0.6,"elements":[{{"type":"way","id":{},"nodes":[1,2,3,4,1],"tags":{{"building":"yes",)"
            R"("building:levels":"4"}},"geometry":[{}]}}]}})",
            k.y, geometry);
        auto built = load::build_window(std::as_bytes(std::span(json.data(), json.size())), k, load::place_of(k));
        ATLAS_REQUIRE(built.has_value(), built.error().what);
        ATLAS_REQUIRE(built->features > 0);
        packs.emplace_back(std::format("14/{}/{}", k.x, k.y), std::move(built->pack));
    }
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    // The tiles drawn after a second of frames from `distance`, each with its distance from the eye.
    const auto look = [&](double distance) -> std::optional<std::vector<std::pair<tiles::TileKey, double>>> {
        std::vector<std::unique_ptr<frame::Pass>> passes;
        passes.push_back(std::make_unique<BuildProbe>());
        auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, builder.has_value(), builder.error().text());
        std::atomic<double> now{0};
        auto world = scene::World::create(*session->device, (*builder)->passes(),
                                          {.workers = 3, .clock = [&now] { return now.load(); }});
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, world.has_value(), world.error().text());
        scene::World& w = **world;
        for (const auto& [name, pack] : packs) {
            std::string file = name;
            std::ranges::replace(file, '/', '-');
            const std::filesystem::path path = folder / (file + ".atlas");
            std::ofstream o(path, std::ios::binary | std::ios::trunc);
            o.write(reinterpret_cast<const char*>(pack.data()), // NOLINT: the pack's bytes as chars
                    static_cast<std::streamsize>(pack.size()));
            o.close();
            const auto joined =
                w.store().add({.id = "window/" + name, .kind = tiles::PackKind::window, .path = path.string()});
            ATLAS_REQUIRE_OR_RETURN(std::nullopt, joined.has_value(), tiles::describe(joined.error()));
        }
        style::CameraState c = home();
        const auto [lat, lon] = middle(south);
        c.latitude = lat;
        c.longitude = lon;
        c.bearing = 0.0;
        c.pitch = 70.0;
        c.distance = distance;
        c.flags = 0;
        (*builder)->set_inputs({.camera = c, .scene = &w});
        for (std::uint64_t n = 1; n <= 62; ++n) {
            now = now.load() + 0.016;
            ATLAS_REQUIRE_OR_RETURN(std::nullopt, (*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
            w.residency().wait_idle();
            if (n == 2) w.set_active(std::format("window/14/{}/{}", south.x, south.y));
        }
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, w.active() != nullptr);
        std::vector<std::pair<tiles::TileKey, double>> drawn;
        for (const scene::CoverTile& t : w.cover()->tiles()) drawn.emplace_back(t.drawn->key, t.distance);
        return drawn;
    };
    const auto at = [](const std::vector<std::pair<tiles::TileKey, double>>& drawn, const tiles::TileKey& k) {
        const auto it = std::ranges::find_if(drawn, [&k](const auto& d) { return d.first == k; });
        return it != drawn.end() ? std::optional<double>(it->second) : std::nullopt;
    };
    const auto from6 = look(6'000.0);
    ATLAS_REQUIRE(from6.has_value());
    CHECK(at(*from6, south).has_value());
    const std::optional<double> north6 = at(*from6, north);
    ATLAS_REQUIRE(north6.has_value());
    CHECK(*north6 > scene::WorldOptions{}.fine_reach);
    CHECK(*north6 <= scene::WorldOptions{}.far);
    const auto from7 = look(7'000.0);
    ATLAS_REQUIRE(from7.has_value());
    CHECK(at(*from7, south).has_value());
    const std::optional<double> north7 = at(*from7, north);
    CHECK_FALSE(north7.has_value());
    if (north7) MESSAGE("from 7 km the north place was drawn " << *north7 << " m from the eye");
    MESSAGE("the north place drawn " << *north6 << " m from the eye from 6 km, not from 7 km");
    (void)session->take_messages();
}

TEST_CASE("a place in view none of whose cells is seen keeps its tile, built once, while the heaps are full") {
    // A window with a hall of four floors 40 m square at its south-west and one at its north-east, so its reach spans
    // the window, and a camera looking straight down from 300 m over the window's middle: the place is in view, none of
    // its cells (each hall's is the only one that holds anything). With every tile not drawn for 0.1 s let go of
    // whatever the heaps hold, its tile is kept, not drawn, and built once: let go of as not drawn, it was asked for
    // again the next frame and built again, frame after frame, while the heaps were full (Alkmaar from 5 km).
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-unseen";
    std::error_code ignored;
    std::filesystem::create_directories(folder, ignored);
    const tiles::TileKey k = tiles::tile_of(14, 523'000'000, 47'500'000);
    const std::array<std::int32_t, 4> b = tiles::tile_box(k);
    const double south = b[0] / 1e7;
    const double west = b[1] / 1e7;
    const double north = b[2] / 1e7;
    const double east = b[3] / 1e7;
    const double dlat = 40.0 / 110540.0;
    const double dlon = 40.0 / (111320.0 * pymath::cos(pymath::radians((south + north) / 2)));
    std::string elements;
    for (const auto& [id, lat, lon] :
         {std::tuple{1, south + (3 * dlat), west + (3 * dlon)}, std::tuple{2, north - (4 * dlat), east - (4 * dlon)}}) {
        std::string geometry;
        for (const auto& [a, o] : {std::pair{0.0, 0.0}, {0.0, dlon}, {dlat, dlon}, {dlat, 0.0}, {0.0, 0.0}}) {
            geometry +=
                std::format(R"({}{{"lat":{:.7f},"lon":{:.7f}}})", geometry.empty() ? "" : ",", lat + a, lon + o);
        }
        elements += std::format(R"({}{{"type":"way","id":{},"nodes":[1,2,3,4,1],"tags":{{"building":"yes",)"
                                R"("building:levels":"4"}},"geometry":[{}]}})",
                                elements.empty() ? "" : ",", id, geometry);
    }
    const std::string json = std::format(R"({{"version":0.6,"elements":[{}]}})", elements);
    auto built = load::build_window(std::as_bytes(std::span(json.data(), json.size())), k, load::place_of(k));
    ATLAS_REQUIRE(built.has_value(), built.error().what);
    ATLAS_REQUIRE(built->features >= 2);
    const std::filesystem::path path = folder / std::format("14-{}-{}.atlas", k.x, k.y);
    {
        std::ofstream o(path, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(built->pack.data()), // NOLINT: the pack's bytes as chars
                static_cast<std::streamsize>(built->pack.size()));
    }
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    auto owned = std::make_unique<BuildProbe>();
    const BuildProbe* probe = owned.get();
    passes.push_back(std::move(owned));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0};
    auto world = scene::World::create(
        *session->device, (*builder)->passes(),
        {.workers = 3, .idle_seconds = 0.1, .keep_fraction = 0.0, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    const std::string id = std::format("window/14/{}/{}", k.x, k.y);
    const auto joined = w.store().add({.id = id, .kind = tiles::PackKind::window, .path = path.string()});
    ATLAS_REQUIRE(joined.has_value(), tiles::describe(joined.error()));
    style::CameraState c = home();
    c.latitude = (south + north) / 2;
    c.longitude = (west + east) / 2;
    c.bearing = 0.0;
    c.pitch = 0.0;
    c.distance = 300.0;
    c.flags = 0;
    (*builder)->set_inputs({.camera = c, .scene = &w});
    for (std::uint64_t n = 1; n <= 62; ++n) {
        now = now.load() + 0.016;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
        w.residency().wait_idle();
        if (n == 2) w.set_active(id);
    }
    ATLAS_REQUIRE(w.active() != nullptr);
    CHECK(std::ranges::none_of(w.cover()->tiles(), [&](const scene::CoverTile& t) { return t.drawn->key == k; }));
    const auto resident = std::ranges::find(w.residency().resident(), k, [](const auto& t) { return t->key; });
    ATLAS_REQUIRE(resident != w.residency().resident().end());
    CHECK(std::ranges::find(w.cover()->kept(), (*resident)->handle) != w.cover()->kept().end());
    CHECK(probe->built.load() == 1);
    CHECK(w.cover()->missing() == 0);
    MESSAGE(w.tiles_line() << "; built " << probe->built.load() << " times over 60 frames");
    (void)session->take_messages();
}

TEST_CASE("the march across a frame cell's edge over the zoo's windows: what it costs a frame and a lane") {
    const std::string regions = environment("ATLAS_REGIONS_DIR");
    if (regions.empty()) {
        MESSAGE("ATLAS_REGIONS_DIR is not set: the zoo's windows are not measured here");
        return;
    }
    // The zoo's data (artis' raw.json) either side of the edge between cells 525/336 and 526/336 (lon 4.921875): the
    // windows 14/8415/5384, west of it, and 14/8416/5384, east, built anywhere's way; a sunny afternoon's sun (from the
    // south-west, 25° up); the camera 600 m from a target by the edge. Each window alone, then the other beside it.
    std::ifstream in(std::filesystem::path(regions) / "artis" / "raw.json", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    ATLAS_REQUIRE(!text.empty());
    const auto doc = osm::read_overpass(std::as_bytes(std::span(text.data(), text.size())));
    ATLAS_REQUIRE(doc.has_value());
    const std::array<tiles::TileKey, 2> places{tiles::TileKey(14, 8415, 5384), tiles::TileKey(14, 8416, 5384)};
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-zoo";
    std::filesystem::create_directories(folder);
    std::array<std::pair<std::string, std::filesystem::path>, 2> windows;
    for (std::size_t i = 0; i < places.size(); ++i) {
        const tiles::TileKey k = places.at(i);
        const auto built =
            load::build_window(test::query(*doc, load::window_box(k)), tiles::Sha256Digest{}, k, load::place_of(k));
        ATLAS_REQUIRE(built.has_value(), built.error().what);
        const std::filesystem::path file = folder / (std::to_string(k.x) + "-" + std::to_string(k.y) + ".atlas");
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(built->pack.data()), // NOLINT: the pack's bytes as chars
                  static_cast<std::streamsize>(built->pack.size()));
        windows.at(i) = {"window/" + load::place_of(k).name, file};
    }
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    style::CameraState c = home();
    c.latitude = 52.3685;
    c.longitude = 4.921875 + (1.0 / (111320.0 * pymath::cos(pymath::radians(52.3685))));
    c.distance = 600.0;
    c.flags = 0;
    const style::ThemeBlock afternoon = sun_at(225.0, 25.0);
    struct Measured {
        scene::SunStats alone;
        scene::SunStats beside;
        std::size_t lit_alone = 0;
        std::size_t lit_beside = 0;
        double frame_alone_us = 0;
        double frame_beside_us = 0;
    };
    // `first` alone, then `second` beside it, each settled: the first's lane's scene and lit samples, and the world's
    // update a frame at rest (its sun's prepare among it), the mean of 60.
    const auto measure = [&](std::size_t first, std::size_t second) {
        std::vector<std::unique_ptr<frame::Pass>> passes;
        passes.push_back(std::make_unique<BuildProbe>());
        auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
        ATLAS_REQUIRE_OR_RETURN(Measured{}, builder.has_value());
        std::atomic<double> now{0};
        auto world = scene::World::create(*session->device, (*builder)->passes(),
                                          {.workers = 3, .clock = [&now] { return now.load(); }});
        ATLAS_REQUIRE_OR_RETURN(Measured{}, world.has_value());
        scene::World& w = **world;
        w.set_coarser_enclosing(true);
        (*builder)->set_inputs({.camera = c, .theme = afternoon, .scene = &w});
        std::uint64_t n = 0;
        const auto settle = [&] {
            for (int k = 0; k < 40; ++k) {
                ++n;
                now = now.load() + 0.016;
                ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
                w.update((*builder)->state());
                w.residency().wait_idle();
                w.pack_stage().wait_idle();
            }
            w.sun()->wait_idle();
            now = now.load() + 1.0;
            ++n;
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
        };
        const auto at_rest = [&] {
            double total = 0;
            for (int k = 0; k < 60; ++k) {
                ++n;
                now = now.load() + 0.016;
                ATLAS_REQUIRE_OR_RETURN(0.0, (*builder)->derive(n, 0, nullptr));
                const auto started = std::chrono::steady_clock::now();
                w.update((*builder)->state());
                total += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started).count();
            }
            return total / 60.0;
        };
        Measured out;
        const auto add = [&](std::size_t i) {
            ATLAS_REQUIRE(w.store().add(
                {.id = windows.at(i).first, .kind = tiles::PackKind::window, .path = windows.at(i).second.string()}));
        };
        add(first);
        w.set_active(windows.at(first).first);
        settle();
        out.alone = w.sun()->stats();
        out.lit_alone = lit_samples(w, places.at(first)).value_or(0);
        out.frame_alone_us = at_rest();
        add(second);
        settle();
        out.beside = w.sun()->stats();
        out.lit_beside = lit_samples(w, places.at(first)).value_or(0);
        out.frame_beside_us = at_rest();
        return out;
    };
    for (const auto& [first, second] : {std::pair<std::size_t, std::size_t>{1, 0}, {0, 1}}) {
        const Measured r = measure(first, second);
        CHECK(r.alone.others == 0);
        CHECK(r.beside.others >= 1);
        CHECK(r.lit_beside <= r.lit_alone);
        MESSAGE(std::format(
            "{} (the active pack's lane): alone a scene of {} tiles, {} solids, made in {:.1f} ms, {} "
            "samples lit; beside {}: {} tiles, {} of them its ({} solids of {}), made in {:.1f} ms, {} "
            "lit, the lanes' other tiles worked out in {:.3f} ms; the world's update at rest {:.0f} us a "
            "frame alone, {:.0f} us beside it",
            windows.at(first).first, r.alone.tiles, r.alone.solids, r.alone.scene_ms, r.lit_alone,
            windows.at(second).first, r.beside.tiles, r.beside.others, r.beside.other_solids, r.beside.solids,
            r.beside.scene_ms, r.lit_beside, r.beside.others_ms, r.frame_alone_us, r.frame_beside_us));
    }
    (void)session->take_messages();
}

namespace {

/// A provider of set 1's noise fields (K17a's bindings) that only counts what the frame asks of it.
class CountingGlobals final : public frame::GlobalProvider {
public:
    explicit CountingGlobals(std::array<frame::Global, 1> bindings) noexcept : bindings_(bindings) {}
    [[nodiscard]] std::string_view name() const noexcept override { return "counting"; }
    [[nodiscard]] std::span<const frame::Global> bindings() const noexcept override { return bindings_; }
    void update(const frame::FrameState& state, frame::Globals& globals) override {
        (void)globals;
        last = state.number;
        ++updates;
    }
    void record(const gpu::FrameContext& frame) override {
        (void)frame;
        ++records;
    }
    /// It says its images are bound once `bound` is set.
    [[nodiscard]] std::uint32_t frame_flags(const frame::FrameState& state) const noexcept override {
        (void)state;
        return bound ? shaders::FRAME_FIELDS : 0U;
    }
    bool bound = false;
    std::uint64_t last = 0;
    int updates = 0;
    int records = 0;

private:
    std::array<frame::Global, 1> bindings_;
};

} // namespace

#if !defined(__ANDROID__)
TEST_CASE("the world's providers fill set 1's globals: the heaps and the sun bound once, a provider per binding") {
    const std::string dir = environment("ATLAS_TILES_DIR");
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the world's globals are not checked over the bundled packs here");
        return;
    }
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes = frame::make_passes();
    passes.push_back(std::make_unique<BuildProbe>());
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0}; // the world's clock, read on its workers' threads too
    auto world = scene::World::create(*session->device, (*builder)->passes(),
                                      {.workers = 2, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    const std::filesystem::path path = std::filesystem::path(dir) / "amsterdam.atlas";
    auto added = w.store().add({.id = "amsterdam", .kind = tiles::PackKind::bundled, .path = path.string()});
    ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));

    // A binding has one provider: the sun's is refused to another, a free one taken.
    auto stealing = w.add_globals(std::make_shared<CountingGlobals>(std::array{frame::Global::sun_bits}));
    REQUIRE_FALSE(stealing.has_value());
    MESSAGE(stealing.error().text());
    CHECK(stealing.error().text().find("sun_bits") != std::string::npos);
    auto fields = std::make_shared<CountingGlobals>(std::array{frame::Global::noise_rgba});
    REQUIRE(w.add_globals(fields).has_value());
    CHECK(w.globals().size() == 5); // the heaps', the sun's, the registered text passes' (glyphs, sprites), the fields'

    (*builder)->set_inputs({.camera = home(), .scene = &w});
    auto output = gpu::Offscreen::create(*session->device, {.width = 412, .height = 916}, 2);
    ATLAS_REQUIRE(output.has_value(), output.error().text());
    auto renderer = gpu::Renderer::create(*session->device, **output, **builder, session->device->facts().choice);
    ATLAS_REQUIRE(renderer.has_value(), renderer.error().text());
    auto frame_at = [&](double t) {
        now = t;
        auto report = (*renderer)->draw(0);
        ATLAS_REQUIRE(report.has_value(), report.error().text());
    };
    // Frames until the tiles are drawn and the sun's bits are in, then frames at rest.
    for (int n = 0; n < 40 && w.cover()->tiles().empty(); ++n) {
        frame_at(0.016 * n);
        w.residency().wait_idle();
    }
    REQUIRE_FALSE(w.cover()->tiles().empty());
    w.sun()->wait_idle();
    frame_at(2.0);
    frame_at(2.1);
    const frame::FrameLayout& layout = (*builder)->layout();
    CHECK(layout.bound_buffer(frame::Global::points) == w.heaps()->buffers().low);
    CHECK(layout.bound_buffer(frame::Global::labels) == w.heaps()->buffers().low);
    CHECK(layout.bound_buffer(frame::Global::heap_high) == w.heaps()->buffers().high);
    REQUIRE(w.sun()->buffer());
    CHECK(layout.bound_buffer(frame::Global::sun_bits) == w.sun()->buffer().handle());
    // The frame drawn, as the passes read it: the Westerkerk's.
    REQUIRE((*builder)->state().ground_frame.has_value());
    CHECK((*builder)->state().ground_frame == w.frames().current());
    // Set 1's sprites are a storage buffer (K13 copies its texels whole): its placeholder's until K13 binds its own.
    CHECK(frame::is_buffer(frame::Global::sprites));
    CHECK(layout.bound_buffer(frame::Global::sprites));
    // At rest nothing in set 1 changes: no new version of it, frame after frame.
    const std::uint64_t versions = layout.global_versions();
    for (int n = 0; n < 6; ++n) frame_at(2.2 + 0.016 * n);
    CHECK(layout.global_versions() == versions);
    // The added provider was asked every frame, before its record, after the scene's update.
    CHECK(fields->updates == fields->records);
    CHECK(fields->updates >= 8);
    CHECK(fields->last == (*builder)->state().number);
    // FRAME_FIELDS: once its images are bound, and in full mode alone.
    CHECK(((*builder)->state().block.info.x & shaders::FRAME_FIELDS) == 0U);
    fields->bound = true;
    frame_at(2.5);
    CHECK(((*builder)->state().block.info.x & shaders::FRAME_FIELDS) == 0U); // structural mode
    (*builder)->set_inputs({.camera = home(), .mode = frame::Mode::full, .scene = &w});
    frame_at(2.6);
    CHECK(((*builder)->state().block.info.x & shaders::FRAME_FIELDS) != 0U);
    CHECK(((*builder)->state().block.info.x & shaders::FRAME_FULL) != 0U);
    fields->bound = false;
    frame_at(2.7);
    CHECK(((*builder)->state().block.info.x & shaders::FRAME_FIELDS) == 0U);
    (*renderer)->drain();
    const auto messages = session->take_messages();
    CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
    MESSAGE(fields->updates << " frames; set 1 made " << versions << " times; the sun's buffer "
                            << w.sun()->buffer().size() << " bytes");
    renderer->reset();
}
#endif

namespace {

/// A pass that contributes a provider of set 1's glyph curves, made with the resources it is given (it reads
/// probe.txt), or (`clash`) one of the sun's bits, which the world's sun fills.
class ProviderProbe final : public frame::Pass {
public:
    explicit ProviderProbe(bool clash) noexcept : clash_(clash) {}
    [[nodiscard]] std::string_view name() const noexcept override { return clash_ ? "clash probe" : "provider probe"; }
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
    [[nodiscard]] std::vector<std::shared_ptr<frame::GlobalProvider>>
    providers(const gpu::Device& device, const frame::Resources& resources) const override {
        (void)device;
        if (resources.read) {
            if (auto bytes = resources.read("probe.txt")) {
                read.assign(reinterpret_cast<const char*>(bytes->data()), bytes->size()); // NOLINT
            }
            refused = !resources.read("../probe.txt").has_value() && !resources.read("/probe.txt").has_value();
        }
        made = std::make_shared<CountingGlobals>(
            std::array{clash_ ? frame::Global::sun_bits : frame::Global::glyph_curves});
        return {made};
    }
    mutable std::string read;
    mutable bool refused = false;
    mutable std::shared_ptr<CountingGlobals> made;

private:
    bool clash_;
};

} // namespace

TEST_CASE("a pass's providers come with the world, made with the world's resources; a clash refuses the world") {
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "resources";
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "probe.txt") << "the fonts' folder";
    {
        std::vector<std::unique_ptr<frame::Pass>> passes;
        auto owned = std::make_unique<ProviderProbe>(false);
        const ProviderProbe* probe = owned.get();
        passes.push_back(std::move(owned));
        auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
        ATLAS_REQUIRE(builder.has_value(), builder.error().text());
        auto world = scene::World::create(*session->device, (*builder)->passes(),
                                          {.workers = 1, .resources = frame::files_under(folder.string())});
        ATLAS_REQUIRE(world.has_value(), world.error().text());
        CHECK(probe->read == "the fonts' folder");
        CHECK(probe->refused); // nothing outside the folder
        REQUIRE(probe->made != nullptr);
        const std::span<frame::GlobalProvider* const> globals = (*world)->globals();
        CHECK(std::ranges::find(globals, probe->made.get()) != globals.end());
        CHECK(globals.size() == 3); // the heaps', the sun's, the pass's
    }
    {
        std::vector<std::unique_ptr<frame::Pass>> passes;
        passes.push_back(std::make_unique<ProviderProbe>(true));
        auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
        ATLAS_REQUIRE(builder.has_value(), builder.error().text());
        auto world = scene::World::create(*session->device, (*builder)->passes(), {.workers = 1});
        REQUIRE_FALSE(world.has_value());
        MESSAGE(world.error().text());
        CHECK(world.error().text().find("clash probe") != std::string::npos);
        CHECK(world.error().text().find("sun_bits") != std::string::npos);
    }
    const auto messages = session->take_messages();
    CHECK_MESSAGE(messages.empty(), (messages.empty() ? std::string() : messages.front()));
}

TEST_CASE(
    "a top-up that finds no room, of a tile the cover asks for, is made room for: the spare tiles go (ENGINE.md's "
    "parts)") {
    // Two windows either side of an L13's edge, P east and Q west, each with a house beside the edge, under one L12,
    // the trees' pass left out, P's window not listed yet (its place drawn by its L13): seen from 7 km over the edge
    // (each place at its L13, the L12 kept under them), then from 300 m (Q drawn, its L13 spare). The heaps then hold
    // 1 KB free; P's window comes, and the trees with it: P's place asks for P, and for the L12 as its ancestor while
    // P comes, resident and lacking the trees. P (1.5 KB, reckoned 0.5 KB while no tile's trees are known) finds no
    // room, nor does the L12's top-up (4 KB). With 4 KB more free, P fits and the L12's top-up after it does not, so
    // room is made for it: the spare L13 goes. Reckoned as needing none, nothing went: its range fits the free piece,
    // so it is not stuck, which makes room whatever it needs. (Q's top-up, of a tile its place plans, counts too,
    // after the cover's requests, and the L13's, a stand-in's, does not: the next two cases.)
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-top-up-room";
    std::error_code ignored;
    std::filesystem::create_directories(folder, ignored);
    const tiles::TileKey around = tiles::tile_of(14, 523'000'000, 47'500'000);
    // P the west child of its L13, Q beside it the east child of the L13 west of it, under the same L12
    const tiles::TileKey p(14, (around.x & ~3U) | 2U, around.y);
    const tiles::TileKey q(14, p.x - 1, p.y);
    const tiles::TileKey p13(13, p.x >> 1U, p.y >> 1U);
    const tiles::TileKey q13(13, q.x >> 1U, q.y >> 1U);
    const tiles::TileKey l12(12, p.x >> 2U, p.y >> 2U);
    ATLAS_REQUIRE(p13 != q13 && l12 == tiles::TileKey(12, q.x >> 2U, q.y >> 2U));
    const std::array<std::int32_t, 4> box = tiles::tile_box(p);
    const double lat = (box[0] + box[2]) / 2e7;
    const double edge = box[1] / 1e7; // P's west edge, Q's east
    const double dlat = 40.0 / 110540.0;
    const double metre = 1.0 / (111320.0 * pymath::cos(pymath::radians(lat))); // a metre east, in degrees
    std::vector<std::pair<std::string, std::vector<std::byte>>> packs;
    for (const auto& [place, west] : {std::pair{q, edge - (50 * metre)}, {p, edge + (10 * metre)}}) {
        std::string geometry;
        for (const auto& [a, o] :
             {std::pair{0.0, 0.0}, {0.0, 40 * metre}, {dlat, 40 * metre}, {dlat, 0.0}, {0.0, 0.0}}) {
            geometry +=
                std::format(R"({}{{"lat":{:.7f},"lon":{:.7f}}})", geometry.empty() ? "" : ",", lat + a, west + o);
        }
        const std::string json = std::format(
            R"({{"version":0.6,"elements":[{{"type":"way","id":7,"nodes":[1,2,3,4,1],"tags":{{"building":"yes",)"
            R"("building:levels":"4"}},"geometry":[{}]}}]}})",
            geometry);
        auto built =
            load::build_window(std::as_bytes(std::span(json.data(), json.size())), place, load::place_of(place));
        ATLAS_REQUIRE(built.has_value(), built.error().what);
        packs.emplace_back(std::format("14/{}/{}", place.x, place.y), std::move(built->pack));
    }
    const std::array<std::span<const std::byte>, 2> windows{std::span<const std::byte>(packs[0].second),
                                                            std::span<const std::byte>(packs[1].second)};
    auto levels = load::build_levels(windows);
    ATLAS_REQUIRE(levels.has_value(), levels.error().what);
    ATLAS_REQUIRE(levels->size() == 3); // the two L13 tiles and their L12
    for (load::BuiltLevel& l : *levels) {
        packs.emplace_back(std::format("{}/{}/{}", l.key.z, l.key.x, l.key.y), std::move(l.pack));
    }
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    // the ground's stand-in on every tile, 8 KB on an L13; the trees', two ranges of 4 KB on a level's tile, of 512
    // bytes on a window
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<RoomProbe>(~std::uint64_t{0}, "ground probe", 1,
                                                 std::array<std::uint32_t, 3>{256, 8192, 512}));
    passes.push_back(std::make_unique<RoomProbe>(style::camera_part::trees, "tree probe", 2,
                                                 std::array<std::uint32_t, 3>{4096, 4096, 512}));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0};
    // heaps of 32 KB, and no tile let go of for being idle: the room is make_room's to make
    constexpr std::uint64_t total = 32768;
    auto world = scene::World::create(*session->device, (*builder)->passes(),
                                      {.workers = 1,
                                       .idle_seconds = 1e6,
                                       .forget_seconds = 1e6,
                                       .heaps = {.initial = total, .total = total},
                                       .sun = {.enabled = false},
                                       .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    const auto add = [&](const std::pair<std::string, std::vector<std::byte>>& pack) {
        std::string file = pack.first;
        std::ranges::replace(file, '/', '-');
        const std::filesystem::path path = folder / (file + ".atlas");
        std::ofstream o(path, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(pack.second.data()), // NOLINT: the pack's bytes as chars
                static_cast<std::streamsize>(pack.second.size()));
        o.close();
        const auto joined =
            w.store().add({.id = "window/" + pack.first, .kind = tiles::PackKind::window, .path = path.string()});
        ATLAS_REQUIRE(joined.has_value(), tiles::describe(joined.error()));
    };
    add(packs[0]); // Q's window, and the levels; P's comes later
    for (std::size_t i = 2; i < packs.size(); ++i) add(packs[i]);
    style::CameraState c = home();
    c.latitude = lat + (dlat / 2);
    c.longitude = edge;
    c.bearing = 0.0;
    c.pitch = 0.0;
    c.parts = style::camera_part::trees;
    std::uint64_t n = 0;
    // each frame's retired ranges freed after it, as the heaps' globals do as a frame is recorded
    const auto frames = [&](std::uint64_t count) {
        (*builder)->set_inputs({.camera = c, .scene = &w});
        for (std::uint64_t k = 0; k < count; ++k) {
            ++n;
            now = now.load() + 0.016;
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
            w.residency().wait_idle();
            w.heaps()->bound(n);
            w.heaps()->collect(n);
        }
    };
    const auto resident = [&w](const tiles::TileKey& k) -> std::shared_ptr<const scene::ResidentTile> {
        for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
            if (t->key == k) return t;
        }
        return nullptr;
    };
    // what the residency holds and the cover asks for, said where a step fails
    const auto said = [&]() {
        std::string s = "resident";
        for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
            s += std::format(" {}/{}/{}:{}", t->key.z, t->key.x, t->key.y, t->built);
        }
        s += "; asked";
        for (const auto& r : w.cover()->requests()) s += std::format(" {}/{}/{}", r.key.z, r.key.x, r.key.y);
        s += "; spare";
        for (const auto& t : w.cover()->spare()) s += std::format(" {}/{}/{}", t.key.z, t.key.x, t.key.y);
        return std::format("{}; free {}; {}", s, w.heaps()->free_bytes(), w.tiles_line());
    };
    c.distance = 7000.0;
    frames(2);
    w.set_active(std::format("window/14/{}/{}", q.x, q.y));
    frames(40);
    ATLAS_REQUIRE(resident(p13) != nullptr && resident(q13) != nullptr, "both L13 drawn from 7 km: " + said());
    ATLAS_REQUIRE(resident(l12) != nullptr, "the L12 kept under them: " + said());
    c.distance = 300.0;
    frames(40);
    ATLAS_REQUIRE(resident(q) != nullptr, "Q drawn from 300 m: " + said());
    ATLAS_REQUIRE(std::ranges::any_of(w.cover()->spare(), [&](const auto& s) { return s.key == q13; }),
                  "Q's L13 spare under it: " + said());
    // 1 KB free in one piece, and 4 KB the test lets go of later
    const std::uint64_t free = w.heaps()->free_bytes();
    ATLAS_REQUIRE(w.heaps()->largest_free(scene::HeapKind::points) == free);
    ATLAS_REQUIRE(free > 5120);
    auto blocker = w.heaps()->allocate(scene::HeapKind::points, static_cast<std::uint32_t>(free - 5120));
    ATLAS_REQUIRE(blocker.has_value(), blocker.error().text());
    auto back = w.heaps()->allocate(scene::HeapKind::points, 4096);
    ATLAS_REQUIRE(back.has_value(), back.error().text());
    ATLAS_REQUIRE(w.heaps()->free_bytes() == 1024);
    ATLAS_REQUIRE(w.heaps()->largest_free(scene::HeapKind::points) == 1024);
    // P's window and the trees come: P and the L12's top-up find no room (Q's top-up takes the 1 KB).
    add(packs[1]);
    c.parts = 0;
    const std::uint64_t failed = w.residency().stats().failed;
    frames(1);
    ATLAS_REQUIRE(resident(p) == nullptr, "P found no room: " + said());
    CHECK_MESSAGE(w.residency().stats().failed >= failed + 2, said());
    CHECK((resident(l12)->built & 0b10U) == 0U);
    // 4 KB back: P fits, the L12's top-up after it does not, and the spare L13 goes for it.
    w.heaps()->retire(*back, 0);
    w.heaps()->collect(0);
    ATLAS_REQUIRE(w.heaps()->free_bytes() == 4096, said());
    frames(6);
    CHECK_MESSAGE(resident(q13) == nullptr, "no room was made for the L12's top-up: " << said());
    CHECK_MESSAGE(resident(p) != nullptr, said());
    (void)session->take_messages();
}

TEST_CASE("a top-up that finds no room, of a tile drawn, is made room for: the spare tiles go and it is built "
          "(ENGINE.md's parts)") {
    // A window of cell 525/336 and its levels (an L13 and an L12 tile), the trees' pass left out: seen from 7 km (its
    // place at L13), then from 300 m (at L14, its L12 kept under it, its L13 spare). The heaps then hold 6 KB free in
    // one piece, and the trees come back: their top-up of the window, two ranges of 4 KB, finds no room after its
    // first. Its 8 KB do not fit, so room is made for it: the spare L13 goes (8 KB), and the top-up is built. Until 5
    // November no room was made: make_room counted the cover's requests alone, and the cover asks for no tile it
    // draws, so the top-up waited for the idle tiles to go (2 s after their last frame once the heaps are three
    // quarters full, 30 s else; here none goes for being idle, so it waited for good); reckoned as needing none,
    // likewise.
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-top-up-drawn";
    std::error_code ignored;
    std::filesystem::create_directories(folder, ignored);
    const tiles::TileKey place = tiles::tile_of(14, 523'000'000, 47'500'000);
    const tiles::TileKey coarse(13, place.x >> 1U, place.y >> 1U);
    const std::array<std::int32_t, 4> box = tiles::tile_box(place);
    const double lat = (box[0] + box[2]) / 2e7;
    const double lon = (box[1] + box[3]) / 2e7;
    std::vector<std::pair<std::string, std::vector<std::byte>>> packs;
    {
        const double dlat = 40.0 / 110540.0;
        const double dlon = 40.0 / (111320.0 * pymath::cos(pymath::radians(lat)));
        std::string geometry;
        for (const auto& [a, o] : {std::pair{0.0, 0.0}, {0.0, dlon}, {dlat, dlon}, {dlat, 0.0}, {0.0, 0.0}}) {
            geometry +=
                std::format(R"({}{{"lat":{:.7f},"lon":{:.7f}}})", geometry.empty() ? "" : ",", lat + a, lon + o);
        }
        const std::string json = std::format(
            R"({{"version":0.6,"elements":[{{"type":"way","id":7,"nodes":[1,2,3,4,1],"tags":{{"building":"yes",)"
            R"("building:levels":"4"}},"geometry":[{}]}}]}})",
            geometry);
        auto built =
            load::build_window(std::as_bytes(std::span(json.data(), json.size())), place, load::place_of(place));
        ATLAS_REQUIRE(built.has_value(), built.error().what);
        packs.emplace_back(std::format("14/{}/{}", place.x, place.y), std::move(built->pack));
    }
    const std::array<std::span<const std::byte>, 1> windows{std::span<const std::byte>(packs[0].second)};
    auto levels = load::build_levels(windows);
    ATLAS_REQUIRE(levels.has_value(), levels.error().what);
    ATLAS_REQUIRE(levels->size() == 2); // its L13 and L12 tiles
    for (load::BuiltLevel& l : *levels) {
        packs.emplace_back(std::format("{}/{}/{}", l.key.z, l.key.x, l.key.y), std::move(l.pack));
    }
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    // the ground's stand-in on every tile, 8 KB on an L13; the trees', two ranges of 4 KB
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<RoomProbe>(~std::uint64_t{0}, "ground probe", 1,
                                                 std::array<std::uint32_t, 3>{256, 8192, 512}));
    passes.push_back(std::make_unique<RoomProbe>(style::camera_part::trees, "tree probe", 2,
                                                 std::array<std::uint32_t, 3>{4096, 4096, 4096}));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0};
    // heaps of 32 KB, and no tile let go of for being idle: the room is make_room's to make
    constexpr std::uint64_t total = 32768;
    auto world = scene::World::create(*session->device, (*builder)->passes(),
                                      {.workers = 1,
                                       .idle_seconds = 1e6,
                                       .forget_seconds = 1e6,
                                       .heaps = {.initial = total, .total = total},
                                       .sun = {.enabled = false},
                                       .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    for (const auto& [name, pack] : packs) {
        std::string file = name;
        std::ranges::replace(file, '/', '-');
        const std::filesystem::path path = folder / (file + ".atlas");
        std::ofstream o(path, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(pack.data()), // NOLINT: the pack's bytes as chars
                static_cast<std::streamsize>(pack.size()));
        o.close();
        const auto joined =
            w.store().add({.id = "window/" + name, .kind = tiles::PackKind::window, .path = path.string()});
        ATLAS_REQUIRE(joined.has_value(), tiles::describe(joined.error()));
    }
    style::CameraState c = home();
    c.latitude = lat;
    c.longitude = lon;
    c.bearing = 0.0;
    c.pitch = 0.0;
    c.parts = style::camera_part::trees;
    std::uint64_t n = 0;
    // each frame's retired ranges freed after it, as the heaps' globals do as a frame is recorded
    const auto frames = [&](std::uint64_t count) {
        (*builder)->set_inputs({.camera = c, .scene = &w});
        for (std::uint64_t k = 0; k < count; ++k) {
            ++n;
            now = now.load() + 0.016;
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
            w.residency().wait_idle();
            w.heaps()->bound(n);
            w.heaps()->collect(n);
        }
    };
    const auto resident = [&w](const tiles::TileKey& k) -> std::shared_ptr<const scene::ResidentTile> {
        for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
            if (t->key == k) return t;
        }
        return nullptr;
    };
    c.distance = 7000.0;
    frames(2);
    w.set_active(std::format("window/14/{}/{}", place.x, place.y));
    frames(40);
    ATLAS_REQUIRE(resident(coarse) != nullptr, "the place's L13 drawn from 7 km");
    c.distance = 300.0;
    frames(40);
    ATLAS_REQUIRE(resident(place) != nullptr, "the window drawn from 300 m");
    ATLAS_REQUIRE(std::ranges::any_of(w.cover()->spare(), [&](const auto& s) { return s.key == coarse; }),
                  "the L13 spare under the window");
    CHECK((resident(place)->built & 0b10U) == 0U);
    // 6 KB free in one piece
    const std::uint64_t free = w.heaps()->free_bytes();
    ATLAS_REQUIRE(w.heaps()->largest_free(scene::HeapKind::points) == free);
    ATLAS_REQUIRE(free > 6144);
    auto blocker = w.heaps()->allocate(scene::HeapKind::points, static_cast<std::uint32_t>(free - 6144));
    ATLAS_REQUIRE(blocker.has_value(), blocker.error().text());
    ATLAS_REQUIRE(w.heaps()->free_bytes() == 6144);
    ATLAS_REQUIRE(w.heaps()->largest_free(scene::HeapKind::points) == 6144);
    // The trees back: their top-up of the window finds no room, then room is made for it.
    c.parts = 0;
    const std::uint64_t failed = w.residency().stats().failed;
    bool built = false;
    for (int k = 0; k < 60 && !built; ++k) {
        frames(1);
        built = resident(place) != nullptr && (resident(place)->built & 0b10U) != 0U;
    }
    CHECK(w.residency().stats().failed > failed); // it found no room first
    CHECK_MESSAGE(built, "the window's trees' top-up waited for room that was never made: " << w.tiles_line());
    CHECK(resident(coarse) == nullptr); // the spare L13 went for it
    CHECK(resident(place) != nullptr);
    (void)session->take_messages();
}

TEST_CASE("a top-up of a stand-in that finds no piece makes no room: the stand-in stays drawn, and the frame's own "
          "tiles are asked for meanwhile (ENGINE.md's parts)") {
    // A window P and its levels (an L13 and an L12 tile), the trees' pass left out, seen from 7 km: P's place drawn by
    // its L13, the L12 kept under it as the place's coarsest level. The heaps then hold 1 KB free, and 10.5 KB that the
    // test lets go of later in three pieces of 3.5 KB apart. The trees come back: the L13 lacks them and finds no room
    // (its two ranges of 4 KB, no piece), the L12, kept but not asked for while the L13 is drawn, lacks them too. With
    // the 10.5 KB back, from 300 m: P's place asks for P (5.2 KB reckoned, its chunk's raw bytes at the levels' share,
    // the trees' none yet; 1.5 KB built) and for the L12 as its ancestor, resident and lacking the trees (two ranges of
    // 1 KB), while its L13 stands in for P, drawn and lacking them too. P and the L12's top-up fit, and the L13's finds
    // no piece, the largest free being 3.5 KB. A stand-in's top-up is moot once the tiles of its places come, so it is
    // not one of the frame's own requests and makes no room: the L13 stays drawn while it waits, nothing is held, P and
    // the L12's trees come, and the L13 is not let go of. Counted, in the residency's order (a draft of 5 November), it
    // held back every request after it (its stand-in's bytes reckoned as coming, as the L13 goes once P comes), the
    // L12's top-up among them, until P came.
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-top-up-stand-in";
    std::error_code ignored;
    std::filesystem::create_directories(folder, ignored);
    const tiles::TileKey p = tiles::tile_of(14, 523'000'000, 47'500'000);
    const tiles::TileKey p13(13, p.x >> 1U, p.y >> 1U);
    const tiles::TileKey l12(12, p.x >> 2U, p.y >> 2U);
    const std::array<std::int32_t, 4> box = tiles::tile_box(p);
    const double lat = (box[0] + box[2]) / 2e7;
    const double lon = (box[1] + box[3]) / 2e7;
    std::vector<std::pair<std::string, std::vector<std::byte>>> packs;
    {
        const double dlat = 40.0 / 110540.0;
        const double dlon = 40.0 / (111320.0 * pymath::cos(pymath::radians(lat)));
        std::string geometry;
        for (const auto& [a, o] : {std::pair{0.0, 0.0}, {0.0, dlon}, {dlat, dlon}, {dlat, 0.0}, {0.0, 0.0}}) {
            geometry +=
                std::format(R"({}{{"lat":{:.7f},"lon":{:.7f}}})", geometry.empty() ? "" : ",", lat + a, lon + o);
        }
        const std::string json = std::format(
            R"({{"version":0.6,"elements":[{{"type":"way","id":7,"nodes":[1,2,3,4,1],"tags":{{"building":"yes",)"
            R"("building:levels":"4"}},"geometry":[{}]}}]}})",
            geometry);
        auto built = load::build_window(std::as_bytes(std::span(json.data(), json.size())), p, load::place_of(p));
        ATLAS_REQUIRE(built.has_value(), built.error().what);
        packs.emplace_back(std::format("14/{}/{}", p.x, p.y), std::move(built->pack));
    }
    const std::array<std::span<const std::byte>, 1> windows{std::span<const std::byte>(packs[0].second)};
    auto levels = load::build_levels(windows);
    ATLAS_REQUIRE(levels.has_value(), levels.error().what);
    ATLAS_REQUIRE(levels->size() == 2); // its L13 and L12 tiles
    for (load::BuiltLevel& l : *levels) {
        packs.emplace_back(std::format("{}/{}/{}", l.key.z, l.key.x, l.key.y), std::move(l.pack));
    }
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    // the ground's stand-in on every tile, 8 KB on an L13; the trees', two ranges of 1 KB on an L12, of 4 KB on an
    // L13 and of 512 bytes on a window
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<RoomProbe>(~std::uint64_t{0}, "ground probe", 1,
                                                 std::array<std::uint32_t, 3>{256, 8192, 512}));
    passes.push_back(std::make_unique<RoomProbe>(style::camera_part::trees, "tree probe", 2,
                                                 std::array<std::uint32_t, 3>{1024, 4096, 512}));
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    std::atomic<double> now{0};
    // heaps of 32 KB, and no tile let go of for being idle: the room is make_room's to make
    constexpr std::uint64_t total = 32768;
    auto world = scene::World::create(*session->device, (*builder)->passes(),
                                      {.workers = 1,
                                       .idle_seconds = 1e6,
                                       .forget_seconds = 1e6,
                                       .heaps = {.initial = total, .total = total},
                                       .sun = {.enabled = false},
                                       .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    for (const auto& [name, pack] : packs) {
        std::string file = name;
        std::ranges::replace(file, '/', '-');
        const std::filesystem::path path = folder / (file + ".atlas");
        std::ofstream o(path, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(pack.data()), // NOLINT: the pack's bytes as chars
                static_cast<std::streamsize>(pack.size()));
        o.close();
        const auto joined =
            w.store().add({.id = "window/" + name, .kind = tiles::PackKind::window, .path = path.string()});
        ATLAS_REQUIRE(joined.has_value(), tiles::describe(joined.error()));
    }
    style::CameraState c = home();
    c.latitude = lat;
    c.longitude = lon;
    c.bearing = 0.0;
    c.pitch = 0.0;
    c.parts = style::camera_part::trees;
    std::uint64_t n = 0;
    // each frame's retired ranges freed after it, as the heaps' globals do as a frame is recorded
    const auto frames = [&](std::uint64_t count) {
        (*builder)->set_inputs({.camera = c, .scene = &w});
        for (std::uint64_t k = 0; k < count; ++k) {
            ++n;
            now = now.load() + 0.016;
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
            w.residency().wait_idle();
            w.heaps()->bound(n);
            w.heaps()->collect(n);
        }
    };
    const auto resident = [&w](const tiles::TileKey& k) -> std::shared_ptr<const scene::ResidentTile> {
        for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
            if (t->key == k) return t;
        }
        return nullptr;
    };
    // what the residency holds and the cover asks for, said where a step fails
    const auto said = [&]() {
        std::string s = "resident";
        for (const std::shared_ptr<const scene::ResidentTile>& t : w.residency().resident()) {
            s += std::format(" {}/{}/{}:{}", t->key.z, t->key.x, t->key.y, t->built);
        }
        s += "; asked";
        for (const auto& r : w.cover()->requests()) s += std::format(" {}/{}/{}", r.key.z, r.key.x, r.key.y);
        s += "; standing";
        for (const auto& t : w.cover()->stand_ins()) s += std::format(" {}/{}/{}", t.key.z, t.key.x, t.key.y);
        return std::format("{}; free {} largest {}; {}", s, w.heaps()->free_bytes(),
                           w.heaps()->largest_free(scene::HeapKind::points), w.tiles_line());
    };
    c.distance = 7000.0;
    frames(2);
    w.set_active(std::format("window/14/{}/{}", p.x, p.y));
    frames(40);
    ATLAS_REQUIRE(resident(p13) != nullptr && resident(l12) != nullptr, "P's L13 drawn from 7 km: " + said());
    ATLAS_REQUIRE(resident(p) == nullptr, "P's place at its L13 from 7 km: " + said());
    // 1 KB free in one piece, and three pieces of 3.5 KB apart that the test lets go of later
    const std::uint64_t free = w.heaps()->free_bytes();
    ATLAS_REQUIRE(w.heaps()->largest_free(scene::HeapKind::points) == free);
    constexpr std::uint32_t back_bytes = 3584;
    constexpr std::uint64_t kept_free = 1024;
    constexpr std::uint64_t backs_apart = std::uint64_t{3} * (back_bytes + 512); // the pieces, each with 512 B after it
    ATLAS_REQUIRE(free > backs_apart + kept_free);
    auto blocker =
        w.heaps()->allocate(scene::HeapKind::points, static_cast<std::uint32_t>(free - backs_apart - kept_free));
    ATLAS_REQUIRE(blocker.has_value(), blocker.error().text());
    std::vector<scene::HeapRange> backs;
    for (int k = 0; k < 3; ++k) {
        auto back = w.heaps()->allocate(scene::HeapKind::points, back_bytes);
        ATLAS_REQUIRE(back.has_value(), back.error().text());
        backs.push_back(*back);
        const auto apart = w.heaps()->allocate(scene::HeapKind::points, 512); // kept: the pieces stay apart
        ATLAS_REQUIRE(apart.has_value(), apart.error().text());
    }
    ATLAS_REQUIRE(w.heaps()->free_bytes() == kept_free);
    ATLAS_REQUIRE(w.heaps()->largest_free(scene::HeapKind::points) == kept_free);
    // The trees back from 7 km: the L13 drawn at its place finds no room for them (the L12 under it, kept, is not
    // asked for while the L13 is drawn).
    c.parts = 0;
    const std::uint64_t failed = w.residency().stats().failed;
    frames(1);
    CHECK_MESSAGE(w.residency().stats().failed >= failed + 1, said());
    ATLAS_REQUIRE(resident(p13) != nullptr && resident(l12) != nullptr, "both still drawn: " + said());
    CHECK((resident(p13)->built & 0b10U) == 0U);
    CHECK((resident(l12)->built & 0b10U) == 0U);
    // 10.5 KB back in three pieces, and from 300 m: P and the L12's top-up fit, and the L13's waits for a piece.
    for (const scene::HeapRange& r : backs) w.heaps()->retire(r, 0);
    w.heaps()->collect(0);
    ATLAS_REQUIRE(w.heaps()->free_bytes() == (std::uint64_t{3} * back_bytes) + kept_free, said());
    ATLAS_REQUIRE(w.heaps()->largest_free(scene::HeapKind::points) < 4096, said());
    c.distance = 300.0;
    frames(1);
    ATLAS_REQUIRE(resident(p) == nullptr, "P built, taken the next frame: " + said());
    ATLAS_REQUIRE(std::ranges::any_of(w.cover()->stand_ins(), [&](const auto& s) { return s.key == p13; }),
                  "P's L13 stands in for it: " + said());
    const auto drawn = [&w](const tiles::TileKey& k) {
        return std::ranges::any_of(w.cover()->tiles(), [&k](const scene::CoverTile& t) { return t.key == k; });
    };
    CHECK_MESSAGE(drawn(p13), "P's L13 not drawn while its top-up waits: " << said());
    // nothing held while the L13's top-up waits: P, the L12's top-up and the L13's asked for
    for (const scene::Request& r : w.asked()) {
        CHECK_MESSAGE(!r.held, std::format("{}/{}/{} held: ", r.key.z, r.key.x, r.key.y) << said());
    }
    frames(1); // P and the L12's trees taken, as built the frame before
    CHECK_MESSAGE(resident(p) != nullptr, said());
    CHECK_MESSAGE((resident(l12) != nullptr && (resident(l12)->built & 0b10U) != 0U),
                  "the L12's top-up held back behind the L13's: " << said());
    frames(4);
    CHECK_MESSAGE(resident(p13) != nullptr, "P's L13 went to make room for a top-up: " << said());
    (void)session->take_messages();
}

TEST_CASE("the sun left out while a run is under way: once it is out, no bits of that run come, though the run would "
          "have ended since (ENGINE.md's parts)") {
    // A named moment's run on one thread, its tiles kept on disk as each is done, so the test sees it under way (as
    // buckets_test's cancelled run does): the sun is left out then, and none of the run's bits come after, though its
    // worker would have ended it. Without the rest stopping the run (sun::Worker::cancel), they came as it ended, into
    // the bits of a sun left out.
    const std::string dir = environment("ATLAS_TILES_DIR");
    const std::filesystem::path westerkerk = std::filesystem::path(dir) / "amsterdam.atlas";
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR has no Westerkerk's pack: the sun's rest under a run is not checked here");
        return;
    }
    // set, the folder must hold the pack (CI sets it only where it does): one missing fails, not skips
    ATLAS_REQUIRE(std::filesystem::exists(westerkerk), "ATLAS_TILES_DIR has no " << westerkerk.string());
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<BuildProbe>());
    auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
    ATLAS_REQUIRE(builder.has_value(), builder.error().text());
    const std::filesystem::path disk = std::filesystem::path(ATLAS_TEST_SCRATCH) / "sun-rest-under-way";
    std::error_code ignored;
    std::filesystem::remove_all(disk, ignored);
    std::atomic<double> now{0};
    auto world = scene::World::create(
        *session->device, (*builder)->passes(),
        {.workers = 3, .sun = {.threads = 1, .cache_dir = disk.string()}, .clock = [&now] { return now.load(); }});
    ATLAS_REQUIRE(world.has_value(), world.error().text());
    scene::World& w = **world;
    auto added = w.store().add({.id = "amsterdam", .kind = tiles::PackKind::bundled, .path = westerkerk.string()});
    ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
    ATLAS_REQUIRE(w.sun() != nullptr);
    const auto files = [&disk] {
        std::error_code ec;
        std::size_t count = 0;
        for (auto it = std::filesystem::directory_iterator(disk, ec);
             !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
            ++count;
        }
        return count;
    };
    style::CameraState c = home();
    std::uint64_t n = 0;
    const auto frame = [&](const style::ThemeBlock& theme) {
        (*builder)->set_inputs({.camera = c, .theme = theme, .scene = &w});
        ++n;
        now = now.load() + 0.016;
        ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
        w.update((*builder)->state());
        w.residency().wait_idle();
    };
    // A named moment (a low sun: long marches), its run held at the tests' gate after its first tile
    // (SunGlobals::hold_runs_at), and the sun left out there: a tile of it done and kept, none published, and its other
    // tiles not done once it is out. No tries, and no catching it in time.
    c.distance = 1500.0; // the pack's three tiles in view: a run of several tiles
    style::ThemeBlock theme = sun_at(200.0, 9.0);
    theme.moment = style::MomentName::sunny;
    c.parts = 0;
    w.sun()->hold_runs_at(1);
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(120);
    while (!w.sun()->runs_held() && std::chrono::steady_clock::now() < until) {
        frame(theme);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE_MESSAGE(w.sun()->runs_held(), "no run came to the gate");
    const std::size_t asked = w.sun()->stats().resident; // the run's tiles
    c.parts = style::camera_part::sun;
    frame(theme);
    w.sun()->let_runs_go();
    w.sun()->wait_idle();
    const std::size_t done = files();
    CHECK(done < asked); // its other tiles not done
    for (int k = 0; k < 4; ++k) frame(theme);
    w.sun()->wait_idle();
    CHECK_MESSAGE(w.sun()->bits().size() == 0, "bits of the run under way came after the sun was left out");
    CHECK(drawn_without_bits(w).size() ==
          static_cast<std::size_t>(std::ranges::count_if(
              w.cover()->tiles(), [](const scene::CoverTile& t) { return t.drawn->key.z == t.key.z; })));
    // drawn again, its runs come as before
    c.parts = 0;
    for (int k = 0; k < 4; ++k) frame(theme);
    w.sun()->wait_idle();
    frame(theme);
    CHECK(w.sun()->bits().size() > 0);
    MESSAGE(done << " of the run's " << asked << " tiles done as the sun was left out");
    std::filesystem::remove_all(disk, ignored);
    (void)session->take_messages();
}

TEST_CASE("the sun's scenes keep each tile's part from one scene to the next: over the same steps across the canal "
          "ring, then farther and nearer, every resident tile's bits are those of scenes built whole, word for word, "
          "from fewer tiles decoded, and so they are with the sun moved after the last") {
    const std::string dir = environment("ATLAS_TILES_DIR");
    const std::filesystem::path path = std::filesystem::path(dir) / "grachten.atlas";
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the sun's kept parts are not checked over the bundled packs here");
        return;
    }
    // set, the folder must hold the pack (CI sets it only where it does): one missing fails, not skips
    ATLAS_REQUIRE(std::filesystem::exists(path), "ATLAS_TILES_DIR has no " << path.string());
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    // Straight down from 300 m, northward across the canal ring in steps of 250 m: the resident tiles change, and with
    // them the sun's scene, which takes again the parts of the tiles it held before. Then from 500 m over the last
    // place and from 300 m again: the halo's tiles are asked at the lane's ladder level, a coarser one from 500 m (the
    // pack's bands: 300 m is its level 1, 500 m its level 3), and their solids are the buildings' variants of that
    // level, so a part is taken at the level it was made at alone. Then the sun moved: the scene as it was, every
    // tile's bits of another bucket made from it.
    const auto above = [](double latitude, double distance) {
        style::CameraState c = home();
        c.latitude = latitude;
        c.longitude = 4.8880;
        c.bearing = 0.0;
        c.pitch = 0.0;
        c.distance = distance;
        return c;
    };
    struct Step {
        double latitude = 0.0;
        double distance = 0.0;
        style::ThemeBlock theme;
    };
    const style::ThemeBlock afternoon = sun_at(220.0, 24.0);
    std::vector<Step> route;
    route.reserve(9);
    for (int s = 0; s < 6; ++s) {
        route.push_back({.latitude = 52.3660 + (s * (250.0 / 111250.0)), .distance = 300.0, .theme = afternoon});
    }
    const double last = route.back().latitude;
    route.push_back({.latitude = last, .distance = 500.0, .theme = afternoon});
    route.push_back({.latitude = last, .distance = 300.0, .theme = afternoon});
    route.push_back({.latitude = last, .distance = 300.0, .theme = sun_at(250.0, 18.0)});
    struct Run {
        HeldSteps steps; // each step's resident tiles' bits
        scene::SunStats stats;
    };
    // (filling `out`: a failed ATLAS_REQUIRE returns from the lambda)
    const auto run = [&](bool keep, Run& out) {
        std::vector<std::unique_ptr<frame::Pass>> passes;
        passes.push_back(std::make_unique<BuildProbe>());
        auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
        ATLAS_REQUIRE(builder.has_value(), builder.error().text());
        std::atomic<double> now{0}; // the world's clock, read on its workers' threads too
        auto world = scene::World::create(*session->device, (*builder)->passes(),
                                          {.workers = 3, .clock = [&now] { return now.load(); }});
        ATLAS_REQUIRE(world.has_value(), world.error().text());
        scene::World& w = **world;
        auto added = w.store().add({.id = "grachten", .kind = tiles::PackKind::bundled, .path = path.string()});
        ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
        ATLAS_REQUIRE(w.sun() != nullptr);
        w.sun()->keep_parts(keep);
        std::uint64_t n = 0;
        const auto settle = [&](const style::CameraState& camera, const style::ThemeBlock& theme) {
            (*builder)->set_inputs({.camera = camera, .theme = theme, .scene = &w});
            for (int i = 0; i < 20; ++i) {
                now = static_cast<double>(++n) * 0.016;
                ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
                w.update((*builder)->state());
                w.residency().wait_idle();
                w.sun()->wait_idle();
            }
            now = static_cast<double>(++n) * 0.016;
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
        };
        for (const Step& step : route) {
            settle(above(step.latitude, step.distance), step.theme);
            add_resident_bits(w, "grachten", scene::SunGlobals::LaneOf::active, now.load(), out.steps.emplace_back());
        }
        out.stats = w.sun()->stats();
    };

    Run kept;
    Run whole;
    run(true, kept);
    run(false, whole);
    const std::size_t tiles = hold_steps(kept.steps, whole.steps);
    // the sun moved in the last step: each tile's bits there of another bucket than the step's before
    ATLAS_REQUIRE(whole.steps.size() == route.size());
    const std::map<std::uint64_t, HeldBits>& before = whole.steps[whole.steps.size() - 2];
    std::size_t moved = 0;
    for (const auto& [key, bits] : whole.steps.back()) {
        const auto it = before.find(key);
        if (it == before.end()) continue;
        CHECK(it->second.bucket != bits.bucket);
        ++moved;
    }
    CHECK(moved > 0);
    // more than one scene, each after the first taking parts from the one before, and built whole none
    CHECK(kept.stats.scenes > 1);
    CHECK(kept.stats.parts_kept > 0);
    CHECK(kept.stats.parts_made < whole.stats.parts_made);
    CHECK(whole.stats.parts_kept == 0);
    CHECK(whole.stats.parts_remade == 0);
    MESSAGE(std::format(
        "{} steps, {} resident tiles' bits equal over them, {} of another bucket in the last; kept: {} scenes, {} "
        "parts "
        "kept, {} made ({} of them made again for the decks near their quays), {:.0f} ms; whole: {} scenes, {} parts "
        "made, {:.0f} ms",
        route.size(), tiles, moved, kept.stats.scenes, kept.stats.parts_kept, kept.stats.parts_made,
        kept.stats.parts_remade, kept.stats.scenes_ms, whole.stats.scenes, whole.stats.parts_made,
        whole.stats.scenes_ms));
    (void)session->take_messages();
}

namespace {

/// A world over some of the corner's windows (tests/load/corner.hpp) for the sun's kept parts: its builder, its clock
/// and frames, the sun's scenes keeping parts or built whole.
struct CornerWorld {
    std::unique_ptr<frame::FrameBuilder> builder;
    std::unique_ptr<std::atomic<double>> now = std::make_unique<std::atomic<double>>(0.0);
    std::unique_ptr<scene::World> world;
    std::uint64_t n = 0;

    /// Frames from `camera` under `theme` until the tiles are in and the sun has made their bits, then one to draw.
    void settle(const style::CameraState& camera, const style::ThemeBlock& theme) {
        builder->set_inputs({.camera = camera, .theme = theme, .scene = world.get()});
        for (int k = 0; k < 40; ++k) {
            ++n;
            *now = now->load() + 0.016;
            ATLAS_REQUIRE(builder->derive(n, 0, nullptr));
            world->update(builder->state());
            world->residency().wait_idle();
            world->sun()->wait_idle();
        }
        *now = now->load() + 1.0;
        ++n;
        ATLAS_REQUIRE(builder->derive(n, 0, nullptr));
        world->update(builder->state());
    }

    /// Each drawn pack's resident tiles' bits, the active one's and its neighbour's (one at most here), by tile.
    [[nodiscard]] std::map<std::uint64_t, HeldBits> bits() const {
        std::map<std::uint64_t, HeldBits> out;
        scene::World& w = *world;
        if (w.active() != nullptr) {
            add_resident_bits(w, w.active()->id, scene::SunGlobals::LaneOf::active, now->load(), out);
        }
        for (const tiles::StorePack* p : w.neighbours()) {
            if (p != nullptr) add_resident_bits(w, p->id, scene::SunGlobals::LaneOf::neighbour, now->load(), out);
        }
        return out;
    }
};

/// A corner world on `session`'s device, the sun's scenes keeping parts where `keep`; or why it was not made.
[[nodiscard]] std::expected<CornerWorld, std::string> corner_world(const test::Session& session,
                                                                   const gpu::PipelineCache& cache, bool keep) {
    CornerWorld out;
    std::vector<std::unique_ptr<frame::Pass>> passes;
    passes.push_back(std::make_unique<BuildProbe>());
    auto builder = frame::FrameBuilder::create(*session.device, cache, std::move(passes));
    if (!builder) return std::unexpected(builder.error().text());
    out.builder = std::move(*builder);
    std::atomic<double>* now = out.now.get();
    auto world = scene::World::create(*session.device, out.builder->passes(),
                                      {.workers = 2, .sun = {.threads = 2}, .clock = [now] { return now->load(); }});
    if (!world) return std::unexpected(world.error().text());
    out.world = std::move(*world);
    if (out.world->sun() == nullptr) return std::unexpected(std::string("the world has no sun"));
    out.world->sun()->keep_parts(keep);
    return out;
}

} // namespace

TEST_CASE("the sun's scenes keep a whole tile's part where the decks near its quay walls change, its chunk the same: "
          "another cell's bridge over its canal comes into the scene and goes, the tile made again each time, its "
          "bits those of scenes built whole") {
    // Two of the corner's windows (tests/load/corner.hpp). In the south-east one a canal 20 m wide and 320 m long, 50 m
    // south of the corner, its edges quay walls (a window has no natural shore), and a building south of it; in the
    // north-east one a bridge from 60 m north of the corner to 90 m south of it across the canal (its middle point,
    // where a line is placed, in that window) and a building. The south-east window's cell drawn alone; then the
    // north-east's beside it, its bridge's deck among the other packs' near the canal's edges, which the south-east
    // tile's quay walls are made against (their pieces outside every deck); then the north-east window gone. Each
    // time the south-east tile's part is taken (its chunk, level and cells the same) and its quay walls made again.
    const auto made = test::corner_windows(
        std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-corner-decks",
        [](std::size_t window, std::int64_t& id, const test::CornerWindows& c) -> std::string {
            if (window == 3) {
                return test::made_building(id, R"("natural":"water","water":"canal")", 40.0, -70.0, 360.0, -50.0, c) +
                       "," +
                       test::made_building(id, R"("building":"yes","building:levels":"4")", 100.0, -120.0, 130.0, -90.0,
                                           c);
            }
            if (window == 1) {
                const std::array<std::array<double, 2>, 3> bridge{{{200.0, 60.0}, {200.0, 10.0}, {200.0, -90.0}}};
                return test::made_way(id, R"("highway":"residential","bridge":"yes","layer":"1")", bridge, c) + "," +
                       test::made_building(id, R"("building":"yes","building:levels":"4")", 250.0, 20.0, 280.0, 50.0,
                                           c);
            }
            return {};
        });
    ATLAS_REQUIRE(made.has_value(), made.error());
    const test::CornerWindows& m = *made;
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    style::CameraState camera = home();
    const std::array<double, 2> target = m.at(200.0, -40.0);
    camera.latitude = target[0];
    camera.longitude = target[1];
    camera.bearing = 0.0;
    camera.pitch = 0.0;
    camera.distance = 400.0;
    camera.flags = 0;
    const style::ThemeBlock afternoon = sun_at(215.0, 20.0);
    const tiles::TileKey canal = m.places[3];
    struct Run {
        HeldSteps steps;
        scene::SunStats stats;
    };
    const auto run = [&](bool keep, Run& out) {
        auto made_world = corner_world(*session, *cache, keep);
        ATLAS_REQUIRE(made_world.has_value(), made_world.error());
        CornerWorld& cw = *made_world;
        scene::World& w = *cw.world;
        const auto join = [&w, &m](std::size_t i) {
            const auto joined = w.store().add(
                {.id = m.windows[i].first, .kind = tiles::PackKind::window, .path = m.windows[i].second.string()});
            ATLAS_REQUIRE(joined.has_value(), tiles::describe(joined.error()));
        };
        join(3);
        w.set_active(m.windows[3].first);
        cw.settle(camera, afternoon);
        out.steps.push_back(cw.bits());
        join(1);
        cw.settle(camera, afternoon);
        CHECK(std::ranges::count(w.neighbours(), std::string_view(m.cells[1]), [](const tiles::StorePack* p) {
                  return p != nullptr ? std::string_view(p->id) : std::string_view();
              }) == 1);
        out.steps.push_back(cw.bits());
        CHECK(w.store().remove(m.windows[1].first));
        cw.settle(camera, afternoon);
        out.steps.push_back(cw.bits());
        out.stats = w.sun()->stats();
    };

    Run kept;
    Run whole;
    run(true, kept);
    run(false, whole);
    const std::size_t tiles = hold_steps(kept.steps, whole.steps);
    // The bridge's deck splits the canal's edges where it crosses them: the south-east tile's quay walls other with the
    // north-east window beside it than without, and the tile's part was made again for it in the scenes kept.
    ATLAS_REQUIRE(whole.steps.size() == 3);
    for (const auto& step : whole.steps) CHECK(step.contains(canal.packed()));
    if (whole.steps[0].contains(canal.packed()) && whole.steps[1].contains(canal.packed())) {
        const HeldBits& alone = whole.steps[0].at(canal.packed());
        const HeldBits& bridged = whole.steps[1].at(canal.packed());
        CHECK(!alone.quays.empty());
        CHECK(alone.quays != bridged.quays);
    }
    // (a part taken and made again counts as made, not kept)
    CHECK(kept.stats.parts_remade > 0);
    CHECK(whole.stats.parts_kept == 0);
    CHECK(whole.stats.parts_remade == 0);
    MESSAGE(
        std::format("{} steps, {} resident tiles' bits equal over them; kept: {} scenes, {} parts kept, {} made, {} "
                    "of them again for the decks near their quays; whole: {} scenes, {} parts made",
                    whole.steps.size(), tiles, kept.stats.scenes, kept.stats.parts_kept, kept.stats.parts_made,
                    kept.stats.parts_remade, whole.stats.scenes, whole.stats.parts_made));
    (void)session->take_messages();
}

TEST_CASE("the sun's scenes take no part made in another frame: a lane whose pack has gone keeps its parts, the next "
          "cell's pack to come takes that lane, and the tile its last scene held, held again, is made in the new "
          "pack's own frame, its bits those of scenes built whole") {
    // Three of the corner's windows (tests/load/corner.hpp), each its own frame cell's and so in a frame of its own.
    // In the south-east one a tower 60 m tall just east of the corner and 120 m south of it; in the north-east one a
    // building just north of the corner, within the march's reach of the tower (its cell's scene holds the south-east
    // tile's solids); in the south-west one a house 8 m tall, 24 m west of the tower, its east wall in the tower's
    // shadow with the sun low in the east. The south-east cell active, the north-east's beside it; the north-east
    // window gone, its lane holding no pack but its parts (a lane's parts go with its next scene); then the south-west
    // window come, its cell's pack new to the frame taking a lane no pack drawn holds, an empty one first: that one.
    // Its scene holds the south-east tile as the last one did, but in its own frame: made there again, the tower
    // stands where it is and its shadow lies on the house.
    std::int64_t house = 0;
    const auto made = test::corner_windows(
        std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-corner-ground",
        [&house](std::size_t window, std::int64_t& id, const test::CornerWindows& c) -> std::string {
            if (window == 3) {
                return test::made_building(id, R"("building":"yes","height":"60")", 8.0, -130.0, 20.0, -118.0, c);
            }
            if (window == 1) {
                return test::made_building(id, R"("building":"yes","height":"10")", 8.0, 5.0, 20.0, 35.0, c);
            }
            if (window == 2) {
                house = id; // made_way's id, the first it takes
                return test::made_building(id, R"("building":"house","height":"8")", -24.0, -128.0, -16.0, -120.0, c);
            }
            return {};
        });
    ATLAS_REQUIRE(made.has_value(), made.error());
    const test::CornerWindows& m = *made;
    ATLAS_REQUIRE(house != 0);
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    style::CameraState camera = home();
    const std::array<double, 2> target = m.at(-2.0, -124.0);
    camera.latitude = target[0];
    camera.longitude = target[1];
    camera.bearing = 0.0;
    camera.pitch = 0.0;
    camera.distance = 600.0;
    camera.flags = 0;
    const style::ThemeBlock morning = sun_at(90.0, 12.0);
    const tiles::TileKey west = m.places[2];
    struct Run {
        HeldSteps steps;
        std::size_t walls = 0;  // the house's east wall's samples, in the last step
        std::size_t shaded = 0; // of them, those in shadow
        scene::SunStats stats;
    };
    const auto run = [&](bool keep, Run& out) {
        auto made_world = corner_world(*session, *cache, keep);
        ATLAS_REQUIRE(made_world.has_value(), made_world.error());
        CornerWorld& cw = *made_world;
        scene::World& w = *cw.world;
        const auto join = [&w, &m](std::size_t i) {
            const auto joined = w.store().add(
                {.id = m.windows[i].first, .kind = tiles::PackKind::window, .path = m.windows[i].second.string()});
            ATLAS_REQUIRE(joined.has_value(), tiles::describe(joined.error()));
        };
        join(3);
        join(1);
        w.set_active(m.windows[3].first);
        cw.settle(camera, morning);
        out.steps.push_back(cw.bits());
        CHECK(w.store().remove(m.windows[1].first));
        cw.settle(camera, morning);
        out.steps.push_back(cw.bits());
        join(2);
        cw.settle(camera, morning);
        out.steps.push_back(cw.bits());
        out.stats = w.sun()->stats();
        // the house's east wall's samples in the south-west tile as it is drawn, and whether each is lit
        const scene::CoverTile* drawn = nullptr;
        for (const scene::CoverTile& t : w.cover()->tiles()) {
            if (t.drawn->key == west) drawn = &t;
        }
        ATLAS_REQUIRE(drawn != nullptr);
        const std::vector<tiles::StoreHit> hits = w.store().find(west);
        ATLAS_REQUIRE(!hits.empty());
        tiles::Zstd zstd;
        tiles::TileDecoder decoder;
        Arena arena(std::size_t{1} << 20U, Growth::grows, "the sun's same ground test");
        std::vector<std::byte> raw;
        const auto tile = w.store().decode(hits[0], zstd, decoder, arena, raw);
        ATLAS_REQUIRE(tile.has_value());
        const tiles::Layer* layer = tile->layer(tiles::LayerId::building);
        ATLAS_REQUIRE(layer != nullptr);
        const tiles::Pack& pack = hits[0].pack->pack;
        const sun::SunTile st =
            sun::make_tile(*tile, *pack.head(), sun::region_of(*pack.style()), drawn->drawn->level, {});
        const sun::TileSamples& s = st.samples;
        const auto it = out.steps.back().find(west.packed());
        ATLAS_REQUIRE(it != out.steps.back().end());
        ATLAS_REQUIRE(it->second.count == s.size());
        for (std::uint32_t i = 0; i < s.size(); ++i) {
            if (s.kind[i] != sun::Kind::wall || s.source[i] != sun::Source::building || s.face[i] == sun::no_face) {
                continue;
            }
            if (layer->integer(tiles::building::id, s.owner[i]) != house || s.nx[s.face[i]] < 0.9) continue;
            ++out.walls;
            out.shaded += sun::bit(it->second.words, i) ? 0U : 1U;
        }
    };

    Run kept;
    Run whole;
    run(true, kept);
    run(false, whole);
    const std::size_t tiles = hold_steps(kept.steps, whole.steps);
    // the house's east wall in the tower's shadow, its scenes kept as built whole
    CHECK(whole.walls > 0);
    CHECK(whole.shaded == whole.walls);
    CHECK(kept.walls == whole.walls);
    CHECK_MESSAGE(kept.shaded == kept.walls, std::format("{} of the house's {} east wall samples lit with parts kept",
                                                         kept.walls - kept.shaded, kept.walls));
    CHECK(kept.stats.parts_kept > 0);
    CHECK(kept.stats.failed == 0);
    CHECK(whole.stats.failed == 0);
    MESSAGE(std::format("{} steps, {} resident tiles' bits equal over them, the house's {} east wall samples in the "
                        "tower's shadow; kept: {} scenes, {} parts kept, {} made; whole: {} scenes, {} parts made",
                        whole.steps.size(), tiles, whole.walls, kept.stats.scenes, kept.stats.parts_kept,
                        kept.stats.parts_made, whole.stats.scenes, whole.stats.parts_made));
    (void)session->take_messages();
}

namespace {

/// Window pack `built` (load::build_window's) written again in another style: the style section the core writes a
/// window (load::style_section) with Amsterdam's palette, `state`'s module values, no scene and no tradition, and its
/// tile, head and levels as they were (its chunk and the chunk's SHA-256 too); or why it was not.
[[nodiscard]] std::expected<std::vector<std::byte>, std::string> restyled(std::span<const std::byte> built,
                                                                          const load::ModuleState& state) {
    auto pack = tiles::Pack::open(std::make_unique<tiles::MemorySource>(built));
    if (!pack) return std::unexpected(tiles::describe(pack.error()));
    if (pack->head() == nullptr) return std::unexpected(std::string("the window has no head"));
    tiles::Zstd zstd;
    std::vector<std::byte> scratch;
    std::vector<tiles::PackTile> packed;
    for (const tiles::ChunkRef& c : pack->chunks().chunks()) {
        std::vector<std::byte> raw;
        if (const auto unpacked = pack->unpack(c, zstd, raw, scratch); !unpacked) {
            return std::unexpected(tiles::describe(unpacked.error()));
        }
        packed.push_back({.key = c.tile, .raw = std::move(raw), .count = c.count, .reach = c.reach});
    }
    const std::span<const tiles::Section> sections = pack->sections();
    const auto rhead = std::ranges::find_if(sections, [](const tiles::Section& s) { return s.name == "rhead"; });
    if (rhead == sections.end()) return std::unexpected(std::string("the window has no rhead"));
    const auto head = tiles::read_section(pack->source(), *rhead, tiles::Site::head, rhead->raw, zstd);
    if (!head) return std::unexpected(tiles::describe(head.error()));
    const auto style = load::style_section({.palette = load::region_palette("window"), .state = state});
    if (!style) return std::unexpected(std::string("the engine's style file does not read"));
    auto out =
        tiles::write_pack(packed, {.levels = pack->head()->levels, .manifest = "{}", .head = *head, .style = *style});
    if (!out) return std::unexpected(tiles::describe(out.error()));
    return std::move(*out);
}

/// Whether the cover takes tile `tile` of window pack `pack` as in view from `camera` (Cover::walk: the view sees the
/// box of the tile's features, with the renders' margin), the pack drawn in its own frame, as the world draws a pack
/// without views (World::choose's ladder).
[[nodiscard]] bool in_view(const tiles::Pack& pack, tiles::TileKey tile, const style::CameraState& camera) {
    const tiles::ChunkRef* chunk = pack.chunks().find(tile);
    if (chunk == nullptr || pack.head() == nullptr) return false;
    const view::GroundFrame frame = view::frame_of(pack.head()->frame);
    const view::Ladder ladder = view::Ladder::bare(frame, pack.head()->profile == tiles::Profile::living);
    const view::View v(ladder.place(view::live_view(camera)).camera(),
                       {.density = camera.density, .width_px = camera.width_px, .height_px = camera.height_px});
    const scene::CoverInputs cover{}; // its margin and reach, the world's
    const scene::Frustum frustum(v.camera(), cover.margin_px, cover.far, v.drop());
    return frustum.sees(scene::box_of(chunk->reach.box, chunk->reach.top_cm, frame));
}

} // namespace

TEST_CASE("a frame cell's windows built again in another region as a tile of the sun's halo comes resident: the sun's "
          "scene is built again, not kept and made whole, and every tile's bits are those of a world in that region "
          "from the start") {
    // Two windows of one frame cell (10/526/337, by Amsterdam), side by side, each built once (load::build_window)
    // from the same made-up answer of Overpass's and written in two styles alike but for WIN_STYLE: none, and Paris's,
    // whose window bays on a stone front are 2.9 m apart where they are 2.1 m elsewhere (sun::Region::paris). In the
    // west window a stone house of four storeys, 30 m square, 15 m west of the windows' edge: the tile the scene
    // keeps; in the east window a house 15 m east of the edge, in the west tile's halo (220 m). The west tile drawn
    // alone from over a point 70 m west of the edge, its scene holding the east tile's solids; then the eye over the
    // edge, the east tile drawn and resident. Three worlds: one in the first style throughout, one in the second, and
    // one in the first whose cell's windows are built again in the second (the store held while they are replaced) as
    // the eye comes to the edge: the cell's pack composed again under its id in another region, as where an update
    // changes a style's values and not its tiles.
    const tiles::TileKey west{14, 526U << 4U, 337U << 4U};
    const tiles::TileKey east{14, (526U << 4U) + 1U, 337U << 4U};
    test::CornerWindows c; // its corner the west window's north-west one, for made_building's metres
    c.corner = west;
    c.lat0 = static_cast<double>(tiles::tile_box(west)[2]) / 1e7;
    c.lon0 = static_cast<double>(tiles::tile_box(west)[1]) / 1e7;
    c.kx = 111320.0 * pymath::cos(pymath::radians(c.lat0));
    // the windows' edge, and the houses' middle, metres east and north of that corner
    const double edge = ((static_cast<double>(tiles::tile_box(east)[1]) / 1e7) - c.lon0) * c.kx;
    constexpr double middle = -700.0;
    std::int64_t id = 1;
    const std::string stone = test::made_building(
        id, R"("building":"yes","building:levels":"4","building:material":"stone","start_date":"1890")", edge - 45.0,
        middle - 15.0, edge - 15.0, middle + 15.0, c);
    const std::string house = test::made_building(id, R"("building":"yes","building:levels":"4")", edge + 15.0,
                                                  middle - 15.0, edge + 45.0, middle + 15.0, c);
    const std::string json = std::format(R"({{"version":0.6,"elements":[{},{}]}})", stone, house);
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-cell-region";
    std::error_code ignored;
    std::filesystem::create_directories(folder, ignored);
    // each window's id, and its pack in either style (0 none, 1 Paris's), as bytes and as a file
    const std::array<tiles::TileKey, 2> places{west, east};
    std::array<std::string, 2> ids;
    std::array<std::array<std::vector<std::byte>, 2>, 2> packs;
    std::array<std::array<std::filesystem::path, 2>, 2> files;
    for (std::size_t i = 0; i < places.size(); ++i) {
        const load::WindowPlace place = load::place_of(places[i]);
        const auto built = load::build_window(std::as_bytes(std::span(json.data(), json.size())), places[i], place);
        ATLAS_REQUIRE(built.has_value(), built.error().what);
        ATLAS_REQUIRE(built->features > 0, place.name);
        ids[i] = "window/" + place.name;
        load::ModuleState state = load::region_state(place.region, place.tz_h);
        for (std::size_t s = 0; s < 2; ++s) {
            state.win_style = s == 0 ? std::nullopt : std::optional<std::string_view>("paris");
            auto pack = restyled(built->pack, state);
            ATLAS_REQUIRE(pack.has_value(), pack.error());
            files[i][s] = folder / std::format("{}-{}-{}.atlas", places[i].x, places[i].y, s == 0 ? "plain" : "paris");
            std::ofstream o(files[i][s], std::ios::binary | std::ios::trunc);
            o.write(reinterpret_cast<const char*>(pack->data()), // NOLINT: the pack's bytes as chars
                    static_cast<std::streamsize>(pack->size()));
            o.close();
            ATLAS_REQUIRE(!o.fail(), files[i][s].string());
            packs[i][s] = std::move(*pack);
        }
    }

    // straight down from 300 m over the houses' row, 88 m of it in view (105 m with the cover's margin)
    const auto above = [&c](double metres_east) {
        style::CameraState camera = home();
        const std::array<double, 2> p = c.at(metres_east, middle);
        camera.latitude = p[0];
        camera.longitude = p[1];
        camera.bearing = 0.0;
        camera.pitch = 0.0;
        camera.distance = 300.0;
        camera.flags = 0;
        return camera;
    };
    const style::CameraState west_alone = above(edge - 70.0);
    const style::CameraState at_edge = above(edge);

    // Its premises, without each of which it would pass for another reason than the scene built again in the region:
    // each tile's chunk the same in either style (the east tile made whole from the chunk the scene was built from, and
    // a scene built again for another chunk); the regions other in WIN_STYLE alone; and the west tile's samples other
    // in the two (Paris's bays on its stone front), so that its bits made over the one's are not the other's. And the
    // two views: the west window's house in both, the east one's from over the edge alone (a window holds its house and
    // nothing else, and a tile none of whose features is in view is not asked for: no tile drawn, no scene of the
    // sun's).
    const auto read_pack = [](const std::vector<std::byte>& bytes) {
        return tiles::Pack::open(std::make_unique<tiles::MemorySource>(std::span<const std::byte>(bytes)));
    };
    std::array<std::size_t, 2> samples{}; // the west tile's, in either region
    for (std::size_t i = 0; i < places.size(); ++i) {
        CAPTURE(i);
        const auto in_plain = read_pack(packs[i][0]);
        const auto in_paris = read_pack(packs[i][1]);
        ATLAS_REQUIRE(in_plain.has_value() && in_paris.has_value());
        const tiles::ChunkRef* plain_chunk = in_plain->chunks().find(places[i]);
        const tiles::ChunkRef* paris_chunk = in_paris->chunks().find(places[i]);
        ATLAS_REQUIRE(plain_chunk != nullptr && paris_chunk != nullptr);
        REQUIRE(plain_chunk->sha256 == paris_chunk->sha256);
        REQUIRE(in_view(*in_plain, places[i], west_alone) == (i == 0));
        REQUIRE(in_view(*in_plain, places[i], at_edge));
        ATLAS_REQUIRE(in_plain->style() != nullptr && in_paris->style() != nullptr);
        sun::Region region = sun::region_of(*in_paris->style());
        REQUIRE(region.paris);
        region.paris = false;
        REQUIRE(region == sun::region_of(*in_plain->style()));
        if (i != 0) continue;
        tiles::Zstd zstd;
        tiles::TileDecoder decoder;
        Arena arena(std::size_t{1} << 20U, Growth::grows, "the sun's region test");
        std::vector<std::byte> raw;
        std::vector<std::byte> scratch;
        const auto tile = in_plain->decode(*plain_chunk, zstd, decoder, arena, raw, scratch);
        ATLAS_REQUIRE(tile.has_value(), tiles::describe(tile.error()));
        const sun::SunTile a = sun::make_tile(*tile, *in_plain->head(), sun::region_of(*in_plain->style()), 0, {});
        const sun::SunTile b = sun::make_tile(*tile, *in_paris->head(), sun::region_of(*in_paris->style()), 0, {});
        REQUIRE((a.samples.x != b.samples.x || a.samples.y != b.samples.y || a.samples.z != b.samples.z));
        samples = {a.samples.size(), b.samples.size()};
    }

    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    const style::ThemeBlock afternoon = sun_at(215.0, 20.0);
    struct Run {
        bool east_alone = false;                // the east tile resident with the west one drawn alone
        scene::SunStats alone;                  // the sun's, the west tile drawn alone
        scene::SunStats both;                   // and at the edge
        std::map<std::uint64_t, HeldBits> bits; // at the edge
    };
    // the windows in style `first` while the west tile is drawn alone, in style `then` at the edge
    const auto run = [&](std::size_t first, std::size_t then, Run& out) {
        auto made_world = corner_world(*session, *cache, true);
        ATLAS_REQUIRE(made_world.has_value(), made_world.error());
        CornerWorld& cw = *made_world;
        scene::World& w = *cw.world;
        const auto join = [&w, &ids, &files](std::size_t i, std::size_t s) {
            const auto joined =
                w.store().add({.id = ids[i], .kind = tiles::PackKind::window, .path = files[i][s].string()});
            ATLAS_REQUIRE(joined.has_value(), tiles::describe(joined.error()));
        };
        join(0, first);
        join(1, first);
        w.set_active(ids[0]);
        cw.settle(west_alone, afternoon);
        out.east_alone =
            std::ranges::any_of(w.residency().resident(), [&east](const std::shared_ptr<const scene::ResidentTile>& t) {
                return t->key == east;
            });
        out.alone = w.sun()->stats();
        if (then != first) { // built again: both replaced while the store holds, the cell composed once
            w.store().hold();
            join(0, then);
            join(1, then);
            w.store().release();
        }
        cw.settle(at_edge, afternoon);
        out.both = w.sun()->stats();
        out.bits = cw.bits();
    };
    Run plain;
    Run paris;
    Run again;
    run(0, 0, plain);
    run(1, 1, paris);
    run(0, 1, again);

    // The west tile drawn alone has its scene, the east tile in its halo and not resident; where the style stays, the
    // east tile comes resident at the edge and is made whole into the scene kept (the last premise: a scene kept over
    // the windows' new region would make it whole there, but for make_whole's return).
    REQUIRE(plain.alone.scenes > 0);
    CHECK(paris.alone.scenes > 0);
    CHECK(again.alone.scenes > 0);
    REQUIRE_FALSE(plain.east_alone);
    CHECK_FALSE(paris.east_alone);
    CHECK_FALSE(again.east_alone);
    REQUIRE(plain.both.wholes > plain.alone.wholes);
    REQUIRE(plain.both.scenes == plain.alone.scenes);
    // the west tile's bits of other samples in the two styles' worlds too, at the level it is drawn at
    const auto west_count = [&west](const Run& r) {
        const auto it = r.bits.find(west.packed());
        return it != r.bits.end() ? it->second.count : std::uint32_t{0};
    };
    REQUIRE(west_count(plain) > 0);
    REQUIRE(west_count(paris) > 0);
    REQUIRE(west_count(plain) != west_count(paris));
    // Built again in the second style, the scene is built again, and every resident tile's bits are the world's in
    // that style throughout: the kept tile's made again over its samples in the new region, the east tile's in it.
    CHECK(again.both.scenes > again.alone.scenes);
    CHECK(again.bits.contains(west.packed()));
    CHECK(again.bits.contains(east.packed()));
    const std::size_t held = hold_steps(HeldSteps{again.bits}, HeldSteps{paris.bits});
    CHECK(held == places.size());
    MESSAGE(std::format("the west tile's samples {} in the first style, {} in Paris's; {} resident tiles' bits as the "
                        "second style's throughout; built again: {} then {} scenes, {} then {} made whole; the style "
                        "kept: {} then {} scenes, {} then {} made whole",
                        samples[0], samples[1], held, again.alone.scenes, again.both.scenes, again.alone.wholes,
                        again.both.wholes, plain.alone.scenes, plain.both.scenes, plain.alone.wholes,
                        plain.both.wholes));
    (void)session->take_messages();
}

TEST_CASE("the sun's scenes take a part at the level it was made at alone: a cell's pack gone and come back into its "
          "lane, its tile built again at a coarser level from farther off, is made again there, its bits those of "
          "scenes built whole") {
    // Two of the corner's windows (tests/load/corner.hpp): in the north-east one a round tower, a ring of 32 points
    // 15 m about, whose points the ladder's coarser tolerances leave out (0.6 m: every other one, so its walls are
    // fewer), and in the south-east one a building. The south-east cell active and the north-east's beside it from
    // 300 m (the bands' level 1); the north-east window gone, and its tile with it once it has not been drawn for the
    // world's forget_seconds; then from 1,200 m (level 6) that window come again, its cell's pack taking the lane it
    // had (the first one no pack drawn holds, empty since), whose parts are its last scene's on the same ground. Its
    // tile is built at level 6 now, so the part made at level 1 is not taken.
    const auto made = test::corner_windows(
        std::filesystem::path(ATLAS_TEST_SCRATCH) / "world-corner-level",
        [](std::size_t window, std::int64_t& id, const test::CornerWindows& c) -> std::string {
            if (window == 1) {
                std::vector<std::array<double, 2>> ring;
                ring.reserve(33);
                for (int k = 0; k <= 32; ++k) {
                    const double a = pymath::radians(360.0 * (k % 32) / 32.0);
                    ring.push_back({35.0 + (15.0 * pymath::cos(a)), 40.0 + (15.0 * pymath::sin(a))});
                }
                return test::made_way(id, R"("building":"yes","building:levels":"4")", ring, c);
            }
            if (window == 3) {
                return test::made_building(id, R"("building":"yes","building:levels":"4")", 30.0, -80.0, 60.0, -50.0,
                                           c);
            }
            return {};
        });
    ATLAS_REQUIRE(made.has_value(), made.error());
    const test::CornerWindows& m = *made;
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    const auto above = [&m](double distance) {
        style::CameraState c = home();
        const std::array<double, 2> target = m.at(30.0, -10.0);
        c.latitude = target[0];
        c.longitude = target[1];
        c.bearing = 0.0;
        c.pitch = 0.0;
        c.distance = distance;
        c.flags = 0;
        return c;
    };
    const style::ThemeBlock afternoon = sun_at(230.0, 22.0);
    const tiles::TileKey tower = m.places[1];
    struct Run {
        HeldSteps steps;
        bool let_go = false; // the north-east tile gone while its window was
        scene::SunStats stats;
    };
    const auto run = [&](bool keep, Run& out) {
        auto made_world = corner_world(*session, *cache, keep);
        ATLAS_REQUIRE(made_world.has_value(), made_world.error());
        CornerWorld& cw = *made_world;
        scene::World& w = *cw.world;
        const auto join = [&w, &m](std::size_t i) {
            const auto joined = w.store().add(
                {.id = m.windows[i].first, .kind = tiles::PackKind::window, .path = m.windows[i].second.string()});
            ATLAS_REQUIRE(joined.has_value(), tiles::describe(joined.error()));
        };
        join(3);
        join(1);
        w.set_active(m.windows[3].first);
        cw.settle(above(300.0), afternoon);
        out.steps.push_back(cw.bits());
        CHECK(w.store().remove(m.windows[1].first));
        cw.settle(above(300.0), afternoon);
        *cw.now = cw.now->load() + scene::WorldOptions{}.forget_seconds + 1.0;
        cw.settle(above(300.0), afternoon);
        out.let_go = w.residency().find(tower, m.cells[1]) == nullptr;
        out.steps.push_back(cw.bits());
        join(1);
        cw.settle(above(1'200.0), afternoon);
        out.steps.push_back(cw.bits());
        out.stats = w.sun()->stats();
    };

    Run kept;
    Run whole;
    run(true, kept);
    run(false, whole);
    const std::size_t tiles = hold_steps(kept.steps, whole.steps);
    // the north-east tile let go of, then built at another level, with other samples (fewer walls)
    CHECK(whole.let_go);
    CHECK(kept.let_go);
    ATLAS_REQUIRE(whole.steps.size() == 3);
    CHECK(whole.steps[0].contains(tower.packed()));
    CHECK(whole.steps[2].contains(tower.packed()));
    if (whole.steps[0].contains(tower.packed()) && whole.steps[2].contains(tower.packed())) {
        CHECK(whole.steps[2].at(tower.packed()).count != whole.steps[0].at(tower.packed()).count);
    }
    CHECK(kept.stats.failed == 0);
    CHECK(whole.stats.failed == 0);
    MESSAGE(std::format("{} steps, {} resident tiles' bits equal over them; the tower's tile {} samples from 300 m, {} "
                        "from 1,200 m; kept: {} scenes, {} parts kept, {} made; whole: {} scenes, {} parts made",
                        whole.steps.size(), tiles,
                        whole.steps[0].contains(tower.packed()) ? whole.steps[0].at(tower.packed()).count : 0U,
                        whole.steps[2].contains(tower.packed()) ? whole.steps[2].at(tower.packed()).count : 0U,
                        kept.stats.scenes, kept.stats.parts_kept, kept.stats.parts_made, whole.stats.scenes,
                        whole.stats.parts_made));
    (void)session->take_messages();
}

TEST_CASE("the sun's stale runs stop for the newer request: a named moment's run under way as the moment changes "
          "finishes the tile it began and begins no other, and at rest every drawn tile's bits are those of runs let "
          "end, word for word") {
    // As the sun left out under a run (above): a named moment's run on one thread over the Westerkerk's three tiles,
    // each kept on disk as it is done, so that the test sees it under way. The moment changes then (another sun, so
    // another bucket), and the run under way is stale. Each world has a disk cache of its own, so that neither reads
    // the other's tiles. (The canal ring's bundled pack makes its runs in milliseconds: none is ever under way as the
    // next scene comes.)
    const std::string dir = environment("ATLAS_TILES_DIR");
    const std::filesystem::path westerkerk = std::filesystem::path(dir) / "amsterdam.atlas";
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR has no Westerkerk's pack: the sun's stale runs are not checked here");
        return;
    }
    // set, the folder must hold the pack (CI sets it only where it does): one missing fails, not skips
    ATLAS_REQUIRE(std::filesystem::exists(westerkerk), "ATLAS_TILES_DIR has no " << westerkerk.string());
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    struct Bits {
        std::vector<std::uint64_t> words;
        std::uint32_t count = 0;
        std::uint32_t windows_from = 0;
        std::uint32_t crowns_from = 0;
        bool windows = false;
        std::uint64_t bucket = 0;
        std::uint64_t context = 0;
        std::size_t quays = 0;
        bool operator==(const Bits&) const = default;
    };
    struct Run {
        bool caught = false;                   // the first moment's run seen under way: a tile done, none published
        std::size_t done = 0;                  // its tiles done then
        std::size_t asked = 0;                 // its tiles
        double rest_ms = 0;                    // from the newer moment's frame to the sun at rest
        scene::SunStats stats;                 // then
        std::map<std::uint64_t, Bits> at_rest; // the drawn tiles' bits at rest, by packed key
    };
    const auto since = [](std::chrono::steady_clock::time_point from) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    };
    // (filling `out`: a failed ATLAS_REQUIRE returns from the lambda)
    const auto run = [&](bool stop, const style::ThemeBlock& first, const style::ThemeBlock& then, Run& out) {
        std::vector<std::unique_ptr<frame::Pass>> passes;
        passes.push_back(std::make_unique<BuildProbe>());
        auto builder = frame::FrameBuilder::create(*session->device, *cache, std::move(passes));
        ATLAS_REQUIRE(builder.has_value(), builder.error().text());
        const std::filesystem::path disk =
            std::filesystem::path(ATLAS_TEST_SCRATCH) / (stop ? "sun-stale-stopped" : "sun-stale-let-end");
        std::error_code ignored;
        std::filesystem::remove_all(disk, ignored);
        std::atomic<double> now{0};
        auto world = scene::World::create(
            *session->device, (*builder)->passes(),
            {.workers = 3, .sun = {.threads = 1, .cache_dir = disk.string()}, .clock = [&now] { return now.load(); }});
        ATLAS_REQUIRE(world.has_value(), world.error().text());
        scene::World& w = **world;
        auto added = w.store().add({.id = "amsterdam", .kind = tiles::PackKind::bundled, .path = westerkerk.string()});
        ATLAS_REQUIRE(added.has_value(), tiles::describe(added.error()));
        ATLAS_REQUIRE(w.sun() != nullptr);
        if (!stop) w.sun()->stop_stale(false); // stopped, as the library is made
        w.sun()->hold_runs_at(1);              // a run waits after its first tile
        const auto files = [&disk] {
            std::error_code ec;
            std::size_t count = 0;
            for (auto it = std::filesystem::directory_iterator(disk, ec);
                 !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
                ++count;
            }
            return count;
        };
        style::CameraState c = home();
        c.distance = 1500.0; // the pack's three tiles in view: a run of several tiles
        std::uint64_t n = 0;
        const auto frame = [&](const style::ThemeBlock& theme) {
            (*builder)->set_inputs({.camera = c, .theme = theme, .scene = &w});
            ++n;
            now = now.load() + 0.016;
            ATLAS_REQUIRE((*builder)->derive(n, 0, nullptr));
            w.update((*builder)->state());
            w.residency().wait_idle();
        };
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(120);
        while (!w.sun()->runs_held() && std::chrono::steady_clock::now() < until) {
            frame(first);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        out.asked = w.sun()->stats().resident;
        out.done = files();
        out.caught = w.sun()->runs_held();
        const auto asked = std::chrono::steady_clock::now();
        frame(then); // the newer moment: its scene asked, the run waiting at the gate stale
        w.sun()->let_runs_go();
        w.sun()->wait_idle();
        out.rest_ms = since(asked);
        out.stats = w.sun()->stats();
        for (int k = 0; k < 4; ++k) {
            frame(then);
            w.sun()->wait_idle();
        }
        frame(then);
        for (const scene::CoverTile& t : w.cover()->tiles()) {
            if (t.drawn->key.z != t.key.z) continue; // a stand-in ancestor has no bits
            const auto v = w.sun()->bits().view(t.key, now);
            if (!v || !v->now) continue;
            const sun::TileBits& b = *v->now;
            out.at_rest[t.key.packed()] = {.words = b.words,
                                           .count = b.count,
                                           .windows_from = b.windows_from,
                                           .crowns_from = b.crowns_from,
                                           .windows = b.windows,
                                           .bucket = b.bucket,
                                           .context = b.context,
                                           .quays = b.quays ? b.quays->size() : 0};
        }
        // every drawn tile at its own level has its bits
        CHECK(out.at_rest.size() ==
              static_cast<std::size_t>(std::ranges::count_if(
                  w.cover()->tiles(), [](const scene::CoverTile& t) { return t.drawn->key.z == t.key.z; })));
        std::filesystem::remove_all(disk, ignored);
    };

    // Two named moments of their own (a low sun: long marches), the first's run held at the tests' gate after its first
    // tile (SunGlobals::hold_runs_at), the second's frame drawn there: no tries, and no catching it in time.
    style::ThemeBlock first = sun_at(200.0, 9.0);
    style::ThemeBlock then = sun_at(203.0, 9.0);
    first.moment = style::MomentName::sunny;
    then.moment = style::MomentName::sunny;
    Run stopped;
    run(true, first, then, stopped);
    REQUIRE_MESSAGE(stopped.caught, "no run came to the gate");
    CHECK(stopped.stats.stale.stopped >= 1);
    Run ended;
    run(false, first, then, ended);
    // Stopped: it began at most the rest of its tile under way once told (on one thread, P - 1 + 1 pieces, P a tile's
    // pieces), and dropped none. Let end, none was stopped.
    std::uint64_t most = 0; // the most pieces of a tile
    for (const auto& [key, bits] : stopped.at_rest) {
        most = std::max<std::uint64_t>(most, (std::uint64_t{bits.count} + sun::piece_samples - 1) / sun::piece_samples);
    }
    const sun::StaleStats& st = stopped.stats.stale;
    CHECK(st.late <= most);
    CHECK(st.dropped == 0);
    CHECK(ended.stats.stale.stopped == 0);
    CHECK(ended.stats.stale.late == 0);
    // at rest the same bits, word for word, whether the stale run stopped or went to its end
    CHECK(!ended.at_rest.empty());
    CHECK(stopped.at_rest.size() == ended.at_rest.size());
    for (const auto& [key, bits] : ended.at_rest) {
        const auto it = stopped.at_rest.find(key);
        const tiles::TileKey k = tiles::TileKey::unpack(key);
        CHECK_MESSAGE(it != stopped.at_rest.end(),
                      std::format("{}/{}/{} has no bits with the stale run stopped", k.z, k.x, k.y));
        if (it == stopped.at_rest.end()) continue;
        CHECK_MESSAGE(it->second == bits,
                      std::format("{}/{}/{}'s bits differ from those of runs let end", k.z, k.x, k.y));
    }
    MESSAGE(std::format(
        "{} of the run's {} tiles done as the moment changed; {} drawn tiles' bits equal at rest (a tile at "
        "most {} pieces). Stopped: {} runs ({:.0f} ms, {} tiles), {} stopped, the newer request waited {:.0f} ms, {} "
        "pieces begun once told, {} dropped; at rest {:.0f} ms after the newer moment's frame. Let end: {} of {} done "
        "then, {} runs ({:.0f} ms, {} tiles), the newer request waited {:.0f} ms; at rest {:.0f} ms after it",
        stopped.done, stopped.asked, ended.at_rest.size(), most, stopped.stats.runs, stopped.stats.runs_ms,
        stopped.stats.run_tiles, st.stopped, st.newer_wait_ms, st.late, st.dropped, stopped.rest_ms, ended.done,
        ended.asked, ended.stats.runs, ended.stats.runs_ms, ended.stats.run_tiles, ended.stats.stale.newer_wait_ms,
        ended.rest_ms));
    (void)session->take_messages();
}
