// The terrain's relief tiles (scene/Relief.hpp, ENGINE.md part 6, terrain, step 2), without a GPU: the walk ends at
// the level the eye's distance asks for and no finer than the packs hold rasters; a tile is lit by the store's raster
// for it, its part of a coarser one where the store holds no finer; a terrain pack the app brings by ranges (its head
// in the world's cache, as the phone's are) has its raster wanted of the app, the tile lit by the coarser raster
// meanwhile, and baked once its chunk is kept; the blocks and the sources the relief names; a pack that leaves takes
// its rasters with it. A frame's rasters, its tiles' own and the unders, never pass the relief pass's layers on the
// widest screens, and over the cap the farthest under goes first.
#include "base/pymath/PyMath.hpp"
#include "scene/Relief.hpp"
#include "tests/base/require.hpp"
#include "tests/tiles/terrain_support.hpp"
#include "tiles/Checksums.hpp"
#include "tiles/Chunks.hpp"
#include "tiles/Container.hpp"
#include "tiles/Directory.hpp"
#include "tiles/ExpandedCache.hpp"
#include "tiles/Source.hpp"
#include "tiles/Store.hpp"
#include "view/Camera.hpp"
#include "view/Ladder.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <numbers>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

using namespace atlas;

namespace {

namespace fs = std::filesystem;
namespace tl = atlas::tiles;
namespace terrain = atlas::test::terrain;

/// A folder of its own for one test, deleted when it ends.
class TempDir {
public:
    TempDir() {
        static std::atomic<int> serial{0};
        path_ = fs::temp_directory_path() / std::format("atlas-relief-tiles-test-{}-{}", ::getpid(), serial++);
        fs::create_directories(path_);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    [[nodiscard]] std::string file(std::string_view name) const { return (path_ / name).string(); }

private:
    fs::path path_;
};

void write_file(const std::string& path, std::span<const std::byte> bytes) {
    std::ofstream out(path, std::ios::binary);
    for (const std::byte b : bytes) out.put(static_cast<char>(b));
}

/// A gentle surface in steps, over level 13's lattice.
[[nodiscard]] std::int64_t surface(std::int64_t row13, std::int64_t column13) {
    return 400 + (((row13 * 3) + (column13 * 5)) % 64) + (row13 / 4);
}

/// A view looking north at the frame's origin from `distance` metres, 45 degrees down, on a phone's screen.
[[nodiscard]] view::View view_from(double distance) {
    const view::CameraSpec spec{
        .target = {0, 0, 0}, .yaw = 0.0, .pitch = 45.0, .dist = distance, .width = 411.0, .height = 914.0};
    return {spec, view::Device{.density = 2.625, .width_px = 1079, .height_px = 2399, .quarter_turns = 0}};
}

} // namespace

TEST_CASE("the relief's tiles: lit by the store's rasters to the level the packs hold, a pack fetched by range "
          "wanted of the app and baked once its chunk is kept") {
    const TempDir dir;
    // the dunes' level 12 tile, a raster of its own; its north-west quarter's level 13 raster in a pack of its own,
    // which the app brings by ranges
    constexpr std::uint32_t x12 = 2100;
    constexpr std::uint32_t y12 = 1344;
    terrain::Raster coarse =
        terrain::raster_of(257, 8, [](std::int64_t r, std::int64_t c) { return surface(2 * r, 2 * c); });
    terrain::Raster fine = terrain::raster_of(257, 8, [](std::int64_t r, std::int64_t c) { return surface(r, c); });
    fine.sources = {"ahn4"};
    fine.shares = {1000};
    constexpr std::array<std::uint8_t, 1> twelve{12};
    constexpr std::array<std::uint8_t, 1> thirteen{13};
    write_file(dir.file("coarse.atlas"), terrain::terrain_pack({terrain::terrain_tile(12, x12, y12, coarse)}, twelve));
    const std::vector<std::byte> remote =
        terrain::terrain_pack({terrain::terrain_tile(13, x12 * 2, y12 * 2, fine)}, thirteen);

    auto cache = tl::ExpandedCache::open(dir.file("cache"), std::uint64_t{1} << 24U);
    ATLAS_REQUIRE(cache.has_value(), "the cache does not open");
    tl::Store store(cache->get());
    ATLAS_REQUIRE(
        store
            .add({.id = "terrain/test/coarse", .kind = tl::PackKind::terrain_country, .path = dir.file("coarse.atlas")})
            .has_value(),
        "the level 12 pack does not open");
    // the remote pack's head as the app fetches it: its bytes before its chunks and after them
    const tl::PackRef ref{.id = "terrain/test/9/262/168",
                          .kind = tl::PackKind::terrain_country,
                          .length = remote.size(),
                          .fetch = tl::Store::absent(),
                          .identity = tl::Sha256::of(remote)};
    {
        auto whole = tl::Pack::open(std::make_unique<tl::MemorySource>(std::span<const std::byte>(remote)));
        ATLAS_REQUIRE(whole.has_value(), "the level 13 pack does not open");
        const tl::Section* section = tl::find_section(whole->sections(), "chunks");
        ATLAS_REQUIRE(section != nullptr, "the pack has no chunks");
        const std::uint64_t start = section->offset;
        const std::uint64_t end = section->offset + section->stored;
        const std::span<const std::byte> all(remote);
        const std::array<tl::PackBytes, 2> head = {
            {{.offset = 0, .bytes = all.first(start)}, {.offset = end, .bytes = all.subspan(end)}}};
        ATLAS_REQUIRE(tl::Store::keep_head(**cache, ref, head).has_value(), "the head is not kept");
    }
    ATLAS_REQUIRE(store.add(ref).has_value(), "the remote pack does not open from its head");
    REQUIRE(store.terrain_packs().size() == 2);

    // the frame centred where the level 12 tile's four quarters meet
    const double lon = (((x12 + 0.5) / 4096.0) * 360.0) - 180.0;
    const double lat = pymath::atan(pymath::sinh(std::numbers::pi * (1.0 - ((2.0 * (y12 + 0.5)) / 4096.0)))) *
                       (180.0 / std::numbers::pi);
    const view::GroundFrame frame{
        .lat0 = lat, .lon0 = lon, .kx = 111'320.0 * pymath::cos(pymath::radians(lat)), .kz = 110'540.0};
    const view::View view = view_from(2'500.0);
    const scene::ReliefTiles::Reaches reaches{};
    const tl::TileKey own13(13, x12 * 2, y12 * 2);

    scene::ReliefTiles relief(store);
    std::uint64_t number = 0;
    // a frame, then every raster it asked for baked, then the frame that draws them; twice, so a raster found absent
    // while the cache was written to is found so again
    const auto settle = [&] {
        for (int round = 0; round < 2; ++round) {
            relief.update(view, frame, reaches, ++number);
            relief.wait_idle();
            relief.update(view, frame, reaches, ++number);
        }
    };

    // the first frame: nothing baked, nothing drawn, both rasters wanted
    relief.update(view, frame, reaches, ++number);
    CHECK(relief.frame().draws.empty());
    CHECK(relief.frame().wanted == 2);
    const std::vector<tl::TileKey> blocks = relief.blocks();
    REQUIRE(!blocks.empty());
    CHECK(blocks.front() == tl::TileKey(9, x12 >> 3U, y12 >> 3U));

    // the level 12 raster baked; the level 13 raster's chunk is not on the phone: wanted of the app, its tile lit by
    // the coarser raster's quarter meanwhile
    settle();
    {
        const scene::ReliefFrame& f = relief.frame();
        CHECK(f.wanted == 1);
        std::size_t quarters = 0;
        std::size_t waiting = 0;
        for (const scene::ReliefDraw& d : f.draws) {
            REQUIRE(d.part.tile != nullptr);
            CHECK(d.part.tile->key == tl::TileKey(12, x12, y12));
            if (d.key.z != 13) continue;
            ++quarters;
            CHECK(std::abs(d.part.extent - 0.5F) < 1e-6F);
            CHECK(d.under.tile == nullptr);
            if (d.key == own13) {
                ++waiting;
                CHECK(!d.own);
                CHECK(std::abs(d.part.x) < 1e-6F);
                CHECK(std::abs(d.part.y) < 1e-6F);
            } else {
                CHECK(d.own);
            }
        }
        CHECK(quarters == 4);
        CHECK(waiting == 1);
        const std::vector<scene::WorldWant> wants = relief.wants();
        REQUIRE(wants.size() == 1);
        CHECK(wants.front().tile == own13);
        CHECK(wants.front().pack == ref.id);
        CHECK(wants.front().identity == ref.identity);
        CHECK(relief.sources() == "ahn4,glo30");
        // a quad's box: the quarter's, 3 km a side at this latitude, its corner north-west of the middle
        const auto north_west =
            std::ranges::find_if(f.draws, [&own13](const scene::ReliefDraw& d) { return d.key == own13; });
        REQUIRE(north_west != f.draws.end());
        CHECK(north_west->east == doctest::Approx(2'990.0).epsilon(0.02));
        CHECK(north_west->south == doctest::Approx(2'990.0).epsilon(0.02));
        CHECK(north_west->corner.x == doctest::Approx(-north_west->east).epsilon(1e-6));
        CHECK(north_west->corner.z == doctest::Approx(-north_west->south).epsilon(2e-3));
    }

    // the app keeps the chunk: the raster is baked, its tile lit by its own, the coarser one under it
    {
        const std::vector<scene::WorldWant> wants = relief.wants();
        REQUIRE(wants.size() == 1);
        const scene::WorldWant& want = wants.front();
        const std::shared_ptr<const tl::StorePack> pack = store.terrain_packs().back();
        REQUIRE(pack->remote);
        tl::Zstd zstd;
        const std::span<const std::byte> all(remote);
        const tl::KeptChunks kept = tl::Store::keep(
            **cache, *pack, {.offset = want.offset, .bytes = all.subspan(want.offset, want.length)}, zstd);
        CHECK(kept.kept.size() == 1);
        CHECK(kept.refused.empty());
    }
    settle();
    {
        const scene::ReliefFrame& f = relief.frame();
        CHECK(f.wanted == 0);
        CHECK(relief.wants().empty());
        const auto north_west =
            std::ranges::find_if(f.draws, [&own13](const scene::ReliefDraw& d) { return d.key == own13; });
        REQUIRE(north_west != f.draws.end());
        CHECK(north_west->own);
        REQUIRE(north_west->part.tile != nullptr);
        CHECK(north_west->part.tile->key == own13);
        CHECK(std::abs(north_west->part.extent - 1.0F) < 1e-6F);
        REQUIRE(north_west->under.tile != nullptr);
        CHECK(north_west->under.tile->key == tl::TileKey(12, x12, y12));
        CHECK(relief.stats().baked == 2);
        CHECK(relief.stats().failed == 0);
    }

    // a frame without relief: nothing drawn or asked for, the rasters kept for the next
    relief.rest();
    CHECK(relief.frame().draws.empty());
    CHECK(relief.blocks().empty());
    CHECK(relief.sources().empty());
    relief.update(view, frame, reaches, ++number);
    CHECK(relief.frame().draws.size() >= 4);
    CHECK(relief.stats().baked == 2);

    // the remote pack leaves: its raster with it, and the level 12 tile is one tile again, lit by its own raster
    CHECK(store.remove(ref.id));
    relief.update(view, frame, reaches, ++number);
    {
        const scene::ReliefFrame& f = relief.frame();
        const auto whole = std::ranges::find_if(
            f.draws, [](const scene::ReliefDraw& d) { return d.key == tl::TileKey(12, x12, y12); });
        REQUIRE(whole != f.draws.end());
        CHECK(whole->own);
        CHECK(std::abs(whole->part.extent - 1.0F) < 1e-6F);
        CHECK(std::ranges::none_of(f.draws, [](const scene::ReliefDraw& d) { return d.key.z == 13; }));
        CHECK(relief.stats().resident == 1);
        CHECK(relief.sources() == "ahn4,glo30");
    }

    // from 30 km the walk ends at level 12, whatever the packs hold finer
    const view::View far = view_from(30'000.0);
    relief.update(far, frame, {.far = 60'000.0}, ++number);
    CHECK(!relief.frame().draws.empty());
    CHECK(std::ranges::all_of(relief.frame().draws, [](const scene::ReliefDraw& d) { return d.key.z == 12; }));
}

namespace {

/// The relief pass's layers (passes/Relief.hpp's layers; the pass is the GPU's, so it is not included here). A raster
/// finds every layer drawn (the pass's NoLayer::full) only where its frame draws more rasters than there are layers:
/// passes/Relief.cpp's take_layer takes any layer the frame does not draw.
constexpr std::size_t pass_layers = scene::ReliefTiles::max_tiles;

/// What a frame takes against the layers: its tiles' own rasters (baked, or wanted: a wanted one's stand-in holds the
/// layer it would) with the unders, and the rasters it draws.
struct Takes {
    std::size_t with_unders = 0;
    std::size_t drawn = 0;
};

[[nodiscard]] Takes takes_of(const scene::ReliefFrame& f) {
    std::set<std::uint64_t> own;
    std::set<std::uint64_t> drawn;
    for (const scene::ReliefDraw& d : f.draws) {
        if (d.own) own.insert(d.part.tile->key.packed());
        drawn.insert(d.part.tile->serial);
        if (d.under.tile == nullptr) continue;
        own.insert(d.under.tile->key.packed());
        drawn.insert(d.under.tile->serial);
    }
    return {.with_unders = own.size() + f.wanted, .drawn = drawn.size()};
}

/// The dunes' place.
constexpr double dunes_lat = 52.40;
constexpr double dunes_lon = 4.58;

/// Writes a terrain pack with a raster at levels 12, 13 and 14 everywhere within six level 12 tiles (some 36 km) of
/// the dunes' place, 3,549 rasters of 17 samples a side: what the cases below weigh is the walk's rasters, not texels.
void write_wide_pack(const std::string& path) {
    const double merc = pymath::log(pymath::tan((std::numbers::pi / 4.0) + (pymath::radians(dunes_lat) / 2.0)));
    const auto x12 = static_cast<std::uint32_t>(((dunes_lon + 180.0) / 360.0) * 4096.0);
    const auto y12 = static_cast<std::uint32_t>(((1.0 - (merc / std::numbers::pi)) / 2.0) * 4096.0);
    const terrain::Raster raster =
        terrain::raster_of(17, 8, [](std::int64_t r, std::int64_t c) { return 400 + ((r + c) % 3); });
    std::vector<test::TileBytes> tiles;
    for (std::uint32_t y = y12 - 6; y <= y12 + 6; ++y) {
        for (std::uint32_t x = x12 - 6; x <= x12 + 6; ++x) {
            tiles.push_back(terrain::terrain_tile(12, x, y, raster));
            for (std::uint32_t c = 0; c < 4; ++c) {
                const std::uint32_t x13 = (x * 2) + (c & 1U);
                const std::uint32_t y13 = (y * 2) + (c >> 1U);
                tiles.push_back(terrain::terrain_tile(13, x13, y13, raster));
                for (std::uint32_t e = 0; e < 4; ++e) {
                    tiles.push_back(terrain::terrain_tile(14, (x13 * 2) + (e & 1U), (y13 * 2) + (e >> 1U), raster));
                }
            }
        }
    }
    constexpr std::array<std::uint8_t, 3> levels{14, 13, 12};
    write_file(path, terrain::terrain_pack(std::move(tiles), levels));
}

/// A screen in landscape, its size from the Android SDK's device definitions (dp: px over the density).
struct Screen {
    std::string_view name;
    view::Device device;
};

/// The view of the frame's origin from `distance` metres, turned to `yaw`, at `map_pitch` from straight down.
[[nodiscard]] view::View view_on(const Screen& screen, double yaw, double map_pitch, double distance) {
    const view::CameraSpec spec{.target = {0, 0, 0},
                                .yaw = yaw,
                                .pitch = 90.0 - map_pitch,
                                .dist = distance,
                                .width = static_cast<double>(screen.device.width_px) / screen.device.density,
                                .height = static_cast<double>(screen.device.height_px) / screen.device.density};
    return {spec, screen.device};
}

/// The world's reaches for a camera `distance` metres from its target (scene/World.hpp's far_of and options).
[[nodiscard]] scene::ReliefTiles::Reaches reaches_at(double distance) {
    return {.far = std::clamp(2.0 * distance, 12'000.0, 30'000.0), .fine = 4'700.0, .coarse = 12'000.0};
}

/// The slow zoom-in: from 23.5 km to 500 m, a fifth nearer a step.
constexpr std::array<double, 18> zoom_in{23'500.0, 19'000.0, 15'000.0, 12'000.0, 10'000.0, 8'000.0,
                                         6'500.0,  5'000.0,  4'000.0,  3'200.0,  2'500.0,  2'000.0,
                                         1'600.0,  1'250.0,  1'000.0,  800.0,    640.0,    500.0};

/// The frame's origin at the dunes' place.
[[nodiscard]] view::GroundFrame dunes_frame() {
    return {.lat0 = dunes_lat,
            .lon0 = dunes_lon,
            .kx = 111'320.0 * pymath::cos(pymath::radians(dunes_lat)),
            .kz = 110'540.0};
}

/// Draws `view` until the relief wants nothing (every raster it wants baked), `each` given every frame. The frames
/// after it draw the same: what the relief pass sends up meanwhile changes nothing the scene draws.
template <typename Each>
void settle(scene::ReliefTiles& relief, const view::View& view, double distance, std::uint64_t& number,
            const Each& each) {
    for (int round = 0; round < 50; ++round) {
        relief.update(view, dunes_frame(), reaches_at(distance), ++number);
        each(relief.frame());
        if (relief.frame().wanted == 0) return;
        relief.wait_idle();
    }
    FAIL("the relief still wants rasters after 50 frames");
}

} // namespace

TEST_CASE("the relief's cap: on the widest screens, at every heading in steps of 5 degrees and the map's pitch from "
          "60 to 72 degrees, through a slow zoom-in, a frame's rasters with the unders never pass the relief pass's "
          "layers, so no raster finds every layer drawn") {
    const TempDir dir;
    write_wide_pack(dir.file("wide.atlas"));
    auto cache = tl::ExpandedCache::open(dir.file("cache"), std::uint64_t{1} << 26U);
    ATLAS_REQUIRE(cache.has_value(), "the cache does not open");
    tl::Store store(cache->get());
    ATLAS_REQUIRE(
        store.add({.id = "terrain/test/wide", .kind = tl::PackKind::terrain_country, .path = dir.file("wide.atlas")})
            .has_value(),
        "the pack does not open");
    // the widest screens (dp: px over the density): the 7.6-inch foldable's cover, 841 × 337, and the 22:9 fold,
    // 879 × 360
    const std::array<Screen, 2> screens{{
        {.name = "the 7.6-inch foldable's cover",
         .device = {.density = 2.625, .width_px = 2208, .height_px = 884, .quarter_turns = 0}},
        {.name = "the 22:9 fold", .device = {.density = 3.0, .width_px = 2636, .height_px = 1080, .quarter_turns = 0}},
    }};
    for (const Screen& screen : screens) {
        std::size_t frames = 0;
        std::size_t over = 0;
        std::size_t full = 0;
        std::size_t bare_frames = 0; // frames with tiles drawn without their under, for the cap
        std::size_t bare_most = 0;
        Takes most;
        std::string where;
        for (const double map_pitch : {60.0, 63.0, 66.0, 69.0, 72.0}) {
            for (int heading = 0; heading < 360; heading += 5) {
                // a zoom-in on one relief: the coarser rasters it bakes on the way stay as unders
                scene::ReliefTiles relief(store);
                std::uint64_t number = 0;
                for (const double distance : zoom_in) {
                    const view::View view = view_on(screen, heading, map_pitch, distance);
                    settle(relief, view, distance, number, [&](const scene::ReliefFrame& f) {
                        const Takes t = takes_of(f);
                        ++frames;
                        if (t.with_unders > pass_layers) ++over;
                        if (t.drawn > pass_layers) ++full;
                        if (f.bare > 0) ++bare_frames;
                        bare_most = std::max(bare_most, f.bare);
                        if (t.with_unders > most.with_unders) {
                            most = t;
                            where = std::format("heading {}, pitch {:.0f}, {:.0f} m", heading, map_pitch, distance);
                        }
                    });
                }
            }
        }
        MESSAGE(
            std::format("{}: {} frames, at most {} rasters with the unders ({} drawn) of {} layers, at {}; {} frames "
                        "with tiles drawn without their under, at most {}",
                        screen.name, frames, most.with_unders, most.drawn, pass_layers, where, bare_frames, bare_most));
        CHECK_MESSAGE(over == 0, screen.name << ": " << over << " frames take more rasters than there are layers (at "
                                             << where << ", " << most.with_unders << ")");
        CHECK_MESSAGE(full == 0, screen.name << ": " << full << " frames draw more rasters than there are layers");
    }
}

TEST_CASE("the relief over its cap: the under whose nearest tile is farthest goes first, its tiles drawn by their "
          "own raster alone; no tile's own raster goes") {
    const TempDir dir;
    write_wide_pack(dir.file("wide.atlas"));
    auto cache = tl::ExpandedCache::open(dir.file("cache"), std::uint64_t{1} << 26U);
    ATLAS_REQUIRE(cache.has_value(), "the cache does not open");
    tl::Store store(cache->get());
    ATLAS_REQUIRE(
        store.add({.id = "terrain/test/wide", .kind = tl::PackKind::terrain_country, .path = dir.file("wide.atlas")})
            .has_value(),
        "the pack does not open");
    // the 7.6-inch foldable's cover at the map's pitch of 70 degrees, after the slow zoom-in to 1 km: some 40 tiles'
    // own rasters and 14 unders, room for each
    const Screen cover{.name = "the 7.6-inch foldable's cover",
                       .device = {.density = 2.625, .width_px = 2208, .height_px = 884, .quarter_turns = 0}};
    constexpr double nearest = 1'000.0;
    scene::ReliefTiles relief(store);
    std::uint64_t number = 0;
    for (const double distance : zoom_in) {
        if (distance < nearest) break;
        settle(relief, view_on(cover, 0.0, 70.0, distance), distance, number, [](const scene::ReliefFrame&) {});
    }
    const view::View view = view_on(cover, 0.0, 70.0, nearest);
    const scene::ReliefFrame& f = relief.frame();
    ATLAS_REQUIRE(f.wanted == 0, "rasters still wanted");
    CHECK(f.left == 0);
    CHECK(f.bare == 0);
    // each tile's raster and under (0: none), and the unders that are not a tile's own raster, by their nearest tile's
    // distance (ReliefDraw::distance), nearest first
    std::set<std::uint64_t> own;
    for (const scene::ReliefDraw& d : f.draws) {
        if (d.own) own.insert(d.part.tile->key.packed());
    }
    struct Was {
        tl::TileKey key;
        std::uint64_t part = 0;
        std::uint64_t under = 0;
    };
    std::vector<Was> before;
    std::map<std::uint64_t, double> nearest_of;
    for (const scene::ReliefDraw& d : f.draws) {
        const std::uint64_t u = d.under.tile != nullptr ? d.under.tile->key.packed() : 0;
        before.push_back({.key = d.key, .part = d.part.tile->serial, .under = u});
        if (u == 0 || own.contains(u)) continue;
        const auto [at, made] = nearest_of.try_emplace(u, d.distance);
        if (!made) at->second = std::min(at->second, d.distance);
    }
    std::vector<std::uint64_t> unders;
    unders.reserve(nearest_of.size());
    for (const auto& [u, distance] : nearest_of) unders.push_back(u);
    std::ranges::sort(unders, {}, [&](std::uint64_t u) { return nearest_of.at(u); });
    MESSAGE(std::format("{} tiles, {} rasters of their own, {} unders", f.draws.size(), own.size(), unders.size()));
    ATLAS_REQUIRE(unders.size() >= 4, "too few unders to let any go");

    // the cap at the tiles' own rasters and half the unders: the nearer half stays
    const std::size_t kept = unders.size() / 2;
    ATLAS_REQUIRE(nearest_of.at(unders[kept - 1]) < nearest_of.at(unders[kept]),
                  "the last under kept and the first let go are as near: which goes is not the distance's");
    relief.cap_to(own.size() + kept);
    relief.update(view, dunes_frame(), reaches_at(nearest), ++number);
    const scene::ReliefFrame& capped = relief.frame();
    CHECK(capped.left == 0);
    ATLAS_REQUIRE(capped.draws.size() == before.size(), "the capped frame draws other tiles");
    std::size_t bare = 0;
    std::set<std::uint64_t> under_now;
    for (std::size_t i = 0; i < before.size(); ++i) {
        const Was& was = before.at(i);
        const scene::ReliefDraw& now = capped.draws.at(i);
        CHECK(now.key == was.key);
        CHECK(now.part.tile->serial == was.part);
        const std::uint64_t u = now.under.tile != nullptr ? now.under.tile->key.packed() : 0;
        if (was.under == 0) {
            CHECK(u == 0);
            continue;
        }
        // its place among the unders by its nearest tile's distance (unders.size() for a tile's own raster)
        const auto rank = static_cast<std::size_t>(std::ranges::find(unders, was.under) - unders.begin());
        const bool stays = own.contains(was.under) || rank < kept;
        CHECK_MESSAGE(u == (stays ? was.under : 0), "tile " << i << ", its under the " << rank << "th by distance");
        if (u == 0) ++bare;
        if (u != 0 && !own.contains(u)) under_now.insert(u);
    }
    CHECK(capped.bare == bare);
    CHECK(bare > 0);
    CHECK(under_now.size() == kept);
    CHECK(takes_of(capped).with_unders <= own.size() + kept);
}
