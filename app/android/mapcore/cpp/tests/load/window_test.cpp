// A window of the map the phone builds (load/Window.hpp): where a place is (load/Countries.hpp, the port's Countries),
// a window's box, frame and place, and windows built from a region's data:
//   - the app's canal ring, cut by the core in the renders' New looks (ATLAS_APP_TILES_DIR), is the New looks'
//     windows (one Netherlands: the same cut and looks): every L14 tile of it built again as a window, from the
//     elements of the region's raw.json that the renders' Overpass query returns for the window's box (each built in
//     the region's frame, by its rules), is the tile of the whole region feature for feature: their canonical dumps are
//     the same once the places in the scene's lists are taken out (a window's lists hold its own data, so its indexes
//     and the ground's ranks are its own), and the variants of the region's home view, which a window has no views
//     for, are left out (the packer's own pack of the canal ring, the port's cut, no longer is since core-p14);
//   - a window in Paris, anywhere's place (its country's tradition, its frame cell's frame) builds, with fr_paris's
//     looks, and its pack opens and says what it is;
//   - a window carries a sign gantry and a goods conveyor, each a line of its own (sources 7 and 8, with their ids and
//     heights), as a region's cut does;
//   - a window by the sea builds: the sea regions.py closes from a coastline, whose points along its box are computed,
//     lies on the grid at their nearest grid points;
//   - a window that holds nothing to draw is a pack without a tile, whose manifest says so, and joins no frame cell;
//   - a water ring that reaches too far (the fuzzer's) refuses a region's cut, and a window cuts its own tile of it;
//   - the canal ring's and Paris's houseboats carry no seam, cut whole and in their windows.
#include "base/arena.hpp"
#include "base/pymath/PyMath.hpp"
#include "geometry/Seams.hpp"
#include "load/Amsterdam.hpp"
#include "load/Clean.hpp"
#include "load/Countries.hpp"
#include "load/Cut.hpp"
#include "load/PackStyle.hpp"
#include "load/Regions.hpp"
#include "load/Window.hpp"
#include "osm/Overpass.hpp"
#include "tests/base/require.hpp"
#include "tests/load/query.hpp"
#include "tests/tiles/support.hpp"
#include "tiles/Dump.hpp"
#include "tiles/Grid.hpp"
#include "tiles/Json.hpp"
#include "tiles/Payload.hpp"
#include "tiles/Source.hpp"
#include "tiles/Store.hpp"
#include "tiles/layers/Buildings.hpp"
#include "tiles/layers/Lines.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

namespace load = atlas::load;
namespace osm = atlas::osm;
namespace tl = atlas::tiles;
using atlas::test::query;

std::string read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// A pack's JSON manifest, after its 20-byte header (whose bytes 12 to 15 give its length, big-endian).
std::expected<tl::JsonValue, tl::JsonError> manifest_of(std::span<const std::byte> pack) {
    const auto length = (std::to_integer<std::uint32_t>(pack[12]) << 24U) |
                        (std::to_integer<std::uint32_t>(pack[13]) << 16U) |
                        (std::to_integer<std::uint32_t>(pack[14]) << 8U) | std::to_integer<std::uint32_t>(pack[15]);
    return tl::read_json(pack.subspan(20, length));
}

/// Writes a pack into the tests' scratch folder, under `name`; returns its path.
std::string written(const std::vector<std::byte>& pack, const std::string& name) {
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "windows";
    std::filesystem::create_directories(folder);
    const std::filesystem::path file = folder / name;
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(pack.data()), // NOLINT: the pack's bytes as chars
              static_cast<std::streamsize>(pack.size()));
    return file.string();
}

/// A canonical dump without the places in the scene's lists (a feature's index, the ground's ranks, a tree's node, a
/// quay's ring and owner, a hole's water, a door's building), without the variants at ladder index `skip` and the
/// cells' variant counts.
std::vector<std::string> masked(const std::string& dump, int skip) {
    static constexpr std::array<std::string_view, 9> fields = {
        " index=", " ground_key=", " marks_key=", " node=",    " ring=",
        " owner=", " hole_of=",    " variant=",   " building="};
    std::vector<std::string> out;
    std::istringstream in(dump);
    std::string line;
    const std::string skipped = " tolerance=" + std::to_string(skip);
    while (std::getline(in, line)) {
        if (line.starts_with("variant ") &&
            (line.find(skipped + " ") != std::string::npos || line.ends_with(skipped))) {
            continue;
        }
        // a window's ground and lines carry their element (id, otype, part), the packer's do not
        if (line.starts_with("ground ") || line.starts_with("line ")) {
            for (const std::string_view f : {" id=", " otype=", " part="}) {
                for (std::size_t at = line.find(f); at != std::string::npos; at = line.find(f, at)) {
                    std::size_t end = at + f.size();
                    if (end < line.size() && line[end] == '"') end = line.find('"', end + 1) + 1;
                    while (end < line.size() && line[end] != ' ') ++end;
                    line.erase(at, end - at);
                }
            }
        }
        for (const std::string_view f : fields) {
            // a quay's ring is its index in S['water'], an integer; a ring of points starts with '['
            for (std::size_t at = line.find(f); at != std::string::npos; at = line.find(f, at)) {
                const std::size_t value = at + f.size();
                if (value < line.size() && line[value] == '[') {
                    at = value;
                    continue;
                }
                std::size_t end = value;
                while (end < line.size() && line[end] != ' ') ++end;
                line.erase(at, end - at);
            }
        }
        out.push_back(line);
    }
    return out;
}

/// What a window's buildings carry of their tradition's kit: how many took it, and with which of its details; its
/// party walls, each held to be its ring's corner and in the ring's order.
struct KitCounts {
    std::size_t kit = 0;
    std::size_t windows = 0;
    std::size_t chimneys = 0;
    std::size_t boards = 0;
    std::size_t with_party = 0;
    std::size_t party_walls = 0;
};

void count_kit(const tl::Pack& window, KitCounts& c) {
    tl::Zstd zstd;
    tl::TileDecoder decoder;
    atlas::Arena arena(8U << 20U, atlas::Growth::grows, "window test, a kit's buildings");
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    const auto t = window.decode(window.chunks().chunks()[0], zstd, decoder, arena, raw, scratch);
    ATLAS_REQUIRE(t.has_value(), tl::describe(t.error()));
    const tl::Layer* b = t->layer(tl::LayerId::building);
    ATLAS_REQUIRE(b != nullptr);
    for (std::uint32_t i = 0; i < b->count; ++i) {
        const auto f = static_cast<std::uint64_t>(b->integer(tl::building::flags, i));
        if ((f & tl::building::flag_kit) != 0U) ++c.kit;
        if ((f & tl::building::flag_kit_windows) != 0U) ++c.windows;
        if ((f & tl::building::flag_kit_chimney) != 0U) ++c.chimneys;
        if ((f & tl::building::flag_kit_boards) != 0U) ++c.boards;
        const std::span<const std::int64_t> corners = b->ids(tl::building::party, i);
        if (corners.empty()) continue;
        ++c.with_party;
        c.party_walls += corners.size();
        const auto n = static_cast<std::int64_t>(b->ring(tl::building::ring, i).size());
        for (std::size_t k = 0; k < corners.size(); ++k) {
            CHECK(corners[k] >= 0);
            CHECK(corners[k] < n);
            if (k > 0) CHECK(corners[k] > corners[k - 1]);
        }
    }
}

} // namespace

TEST_CASE("load: a window carries gantries and conveyors, each a line of its own, as a region's cut does") {
    // a house by the Westerkerk, a sign gantry over the road beside it and a goods conveyor (until 24 October the tiles
    // had no column for them: a window left them out and a region's cut refused them)
    const tl::TileKey k = tl::tile_of(14, 523'746'000, 48'840'000);
    const std::string house = R"({"type": "way", "id": 10, "tags": {"building": "house"}, "geometry": [
    {"lat": 52.3745, "lon": 4.8840}, {"lat": 52.3745, "lon": 4.8842}, {"lat": 52.3747, "lon": 4.8842},
    {"lat": 52.3747, "lon": 4.8840}, {"lat": 52.3745, "lon": 4.8840}]})";
    const std::string carried = R"({"type": "way", "id": 11, "tags": {"man_made": "gantry", "height": "7.5"},
    "geometry": [{"lat": 52.3744, "lon": 4.8835}, {"lat": 52.3744, "lon": 4.8838}]},
{"type": "way", "id": 12, "tags": {"man_made": "goods_conveyor"},
    "geometry": [{"lat": 52.3748, "lon": 4.8835}, {"lat": 52.3749, "lon": 4.8845}]})";
    const auto answer = [](const std::string& elements) {
        return R"({"version": 0.6, "osm3s": {"timestamp_osm_base": "2026-10-22T18:00:00Z"}, "elements": [
)" + elements + "]}";
    };
    const std::string with = answer(house + ",\n" + carried);
    const std::string without = answer(house);
    const auto bytes = [](const std::string& s) { return std::as_bytes(std::span(s.data(), s.size())); };
    const load::WindowPlace place = load::place_of(k);
    // a window's one tile's lines: each one's source, id and height (nan for none)
    struct Line {
        std::int64_t source = 0;
        std::int64_t id = 0;
        double h = 0;
    };
    const auto lines_of = [](const std::vector<std::byte>& pack) -> std::vector<Line> {
        auto opened = tl::Pack::open(std::make_unique<tl::MemorySource>(pack));
        if (!opened || opened->chunks().chunks().size() != 1) return {};
        tl::Zstd zstd;
        tl::TileDecoder decoder;
        atlas::Arena arena(1U << 20U, atlas::Growth::grows, "window test, a tile's lines");
        std::vector<std::byte> raw;
        std::vector<std::byte> scratch;
        const auto tile = opened->decode(opened->chunks().chunks()[0], zstd, decoder, arena, raw, scratch);
        if (!tile) return {};
        std::vector<Line> out;
        if (const tl::Layer* l = tile->layer(tl::LayerId::line)) {
            for (std::uint32_t i = 0; i < l->count; ++i) {
                out.push_back({.source = l->integer(tl::line::source, i),
                               .id = l->integer(tl::line::id, i),
                               .h = l->decimal(tl::line::h, i).value_or(std::numeric_limits<double>::quiet_NaN())});
            }
        }
        return out;
    };
    const auto built = load::build_window(bytes(with), k, place);
    ATLAS_REQUIRE(built.has_value(), built.error().what);
    const auto plain = load::build_window(bytes(without), k, place);
    ATLAS_REQUIRE(plain.has_value(), plain.error().what);
    // the window's tile holds them beside the house: the gantry a line of source 7 with its height, the conveyor one of
    // source 8 without
    CHECK(built->features == plain->features + 2);
    CHECK(lines_of(plain->pack).empty());
    const std::vector<Line> lines = lines_of(built->pack);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].source == 7);
    CHECK(lines[0].id == 11);
    CHECK(lines[0].h == 7.5);
    CHECK(lines[1].source == 8);
    CHECK(lines[1].id == 12);
    CHECK(std::isnan(lines[1].h));
    // a region's cut of the same scene carries them too (without the place's tradition, whose details a region's cut
    // refuses still)
    const auto doc = osm::read_overpass(bytes(with));
    ATLAS_REQUIRE(doc.has_value());
    const load::RegionConfig config{.name = place.region,
                                    .frame = place.frame,
                                    .bbox = load::window_box(k),
                                    .tradition = nullptr,
                                    .palette = load::region_palette(place.region)};
    const auto scene = load::load_region(*doc, config);
    ATLAS_REQUIRE(scene.has_value());
    CHECK(scene->gantries.size() == 1);
    CHECK(scene->conveyors.size() == 1);
    const auto cut = load::cut_region(*scene, place.frame, {});
    ATLAS_REQUIRE(cut.has_value(), cut.error().what);
    std::size_t region_lines = 0;
    for (const tl::TileFill& t : *cut) {
        if (t.level() != 14) continue;
        for (const tl::LayerFill& lf : t.layers()) {
            if (lf.schema().label == std::string_view("line")) region_lines += lf.count();
        }
    }
    CHECK(region_lines == 2);
}

TEST_CASE("load: a window by the sea builds, the sea's computed points at their nearest grid points") {
    // a coastline through the Westerkerk's window (land on its left, the sea to the north-east): regions.py closes the
    // sea along a box 0.06° and 0.1° beyond the window's, through points it computes, which lie on no grid point; until
    // 24 October such a window was refused ("water 0: z = ... is not on the grid of the frame"), and so was a region
    // with a coast
    const tl::TileKey k = tl::tile_of(14, 523'746'000, 48'840'000);
    const std::string data = R"({"version": 0.6, "osm3s": {"timestamp_osm_base": "2026-10-22T18:00:00Z"}, "elements": [
{"type": "way", "id": 20, "tags": {"natural": "coastline"}, "geometry": [
    {"lat": 52.3700, "lon": 4.8700}, {"lat": 52.3750, "lon": 4.8850}, {"lat": 52.3800, "lon": 4.9000}]},
{"type": "way", "id": 10, "tags": {"building": "house"}, "geometry": [
    {"lat": 52.3735, "lon": 4.8840}, {"lat": 52.3735, "lon": 4.8842}, {"lat": 52.3737, "lon": 4.8842},
    {"lat": 52.3737, "lon": 4.8840}, {"lat": 52.3735, "lon": 4.8840}]},
{"type": "way", "id": 11, "tags": {"building": "house"}, "geometry": [{"lat": 52.3702, "lon": 4.8698}, {"lat": 52.3702, "lon": 4.8699}, {"lat": 52.3703, "lon": 4.8699}, {"lat": 52.3703, "lon": 4.8698}, {"lat": 52.3702, "lon": 4.8698}]},
{"type": "way", "id": 12, "tags": {"building": "house"}, "geometry": [{"lat": 52.3701, "lon": 4.8697}, {"lat": 52.3701, "lon": 4.8698}, {"lat": 52.3702, "lon": 4.8698}, {"lat": 52.3702, "lon": 4.8697}, {"lat": 52.3701, "lon": 4.8697}]},
{"type": "way", "id": 13, "tags": {"building": "house"}, "geometry": [{"lat": 52.3703, "lon": 4.8699}, {"lat": 52.3703, "lon": 4.8700}, {"lat": 52.3704, "lon": 4.8700}, {"lat": 52.3704, "lon": 4.8699}, {"lat": 52.3703, "lon": 4.8699}]},
{"type": "way", "id": 14, "tags": {"building": "house"}, "geometry": [{"lat": 52.3802, "lon": 4.8998}, {"lat": 52.3802, "lon": 4.8999}, {"lat": 52.3803, "lon": 4.8999}, {"lat": 52.3803, "lon": 4.8998}, {"lat": 52.3802, "lon": 4.8998}]},
{"type": "way", "id": 15, "tags": {"building": "house"}, "geometry": [{"lat": 52.3801, "lon": 4.8997}, {"lat": 52.3801, "lon": 4.8998}, {"lat": 52.3802, "lon": 4.8998}, {"lat": 52.3802, "lon": 4.8997}, {"lat": 52.3801, "lon": 4.8997}]},
{"type": "way", "id": 16, "tags": {"building": "house"}, "geometry": [{"lat": 52.3803, "lon": 4.8999}, {"lat": 52.3803, "lon": 4.9000}, {"lat": 52.3804, "lon": 4.9000}, {"lat": 52.3804, "lon": 4.8999}, {"lat": 52.3803, "lon": 4.8999}]}]})";
    const auto bytes = std::as_bytes(std::span(data.data(), data.size()));
    const load::WindowPlace place = load::place_of(k);
    const auto doc = osm::read_overpass(bytes);
    ATLAS_REQUIRE(doc.has_value());
    const load::RegionConfig config{.name = place.region,
                                    .frame = place.frame,
                                    .bbox = load::window_box(k),
                                    .tradition = nullptr,
                                    .palette = load::region_palette(place.region)};
    const auto scene = load::load_region(*doc, config);
    ATLAS_REQUIRE(scene.has_value());
    REQUIRE(scene->water.size() == 1); // the sea, closed from the coastline
    // its box's points lie on no grid point
    std::size_t off_grid = 0;
    for (const auto& p : scene->water[0]) {
        if (!tl::grid_lat(place.frame, p.z) || !tl::grid_lon(place.frame, p.x)) ++off_grid;
    }
    CHECK(off_grid > 0);
    // a region's cut and the window build, the sea in the window's tile
    const auto cut = load::cut_region(*scene, place.frame, {});
    ATLAS_REQUIRE(cut.has_value(), cut.error().what);
    const auto built = load::build_window(bytes, k, place);
    ATLAS_REQUIRE(built.has_value(), built.error().what);
    auto opened = tl::Pack::open(std::make_unique<tl::MemorySource>(built->pack));
    ATLAS_REQUIRE(opened.has_value());
    REQUIRE(opened->chunks().chunks().size() == 1);
    tl::Zstd zstd;
    tl::TileDecoder decoder;
    atlas::Arena arena(1U << 20U, atlas::Growth::grows, "window test, a window by the sea");
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    const auto tile = opened->decode(opened->chunks().chunks()[0], zstd, decoder, arena, raw, scratch);
    ATLAS_REQUIRE(tile.has_value());
    const tl::Layer* water = tile->layer(tl::LayerId::water);
    REQUIRE(water != nullptr);
    CHECK(water->count > 0);
    // the phone's window is cut close up (place_of), and the sea keeps its natural shore there whatever stands by it,
    // as the renders give it (a beach's pavilion is no quay): houses by the coastline's ends, where the sea's closing
    // edges to its computed points start, give it no quay, which on those points would not lie on the grid (core-p8
    // refused four windows of the Westerschelde and the Haringvliet so: "quay edge ... is not on the grid of the
    // frame")
    CHECK(place.close_up);
    const tl::Layer* quays = tile->layer(tl::LayerId::quay);
    CHECK((quays == nullptr || quays->count == 0));
}

TEST_CASE("load: a window built from part of its box's data says which part in its head, and its cell for its tile") {
    // the element packs on the phone hold part of a window's box (ENGINE.md step 3, the windows' local lane): their
    // answer names it (`atlas.box`, on the grid), the window's head carries it within its tile's box, and its frame
    // cell's pack gives it for the window's tile, for the ground's plate under it alone
    const tl::TileKey k = tl::tile_of(14, 523'746'000, 48'840'000);
    const std::array<std::int32_t, 4> tb = tl::tile_box(k); // south, west, north, east
    const load::WindowPlace place = load::place_of(k);
    const auto built = [&](std::string_view atlas) {
        const std::string data = std::format(
            R"({{"version": 0.6, "osm3s": {{"timestamp_osm_base": "2026-10-22T18:00:00Z"}},{} "elements": [
{{"type": "way", "id": 10, "tags": {{"building": "house"}}, "geometry": [
    {{"lat": 52.3735, "lon": 4.8840}}, {{"lat": 52.3735, "lon": 4.8842}}, {{"lat": 52.3737, "lon": 4.8842}},
    {{"lat": 52.3737, "lon": 4.8840}}, {{"lat": 52.3735, "lon": 4.8840}}]}}]}})",
            atlas);
        auto b = load::build_window(std::as_bytes(std::span(data.data(), data.size())), k, place);
        ATLAS_REQUIRE_OR_RETURN(std::vector<std::byte>{}, b.has_value(), b.error().what);
        return std::move(b->pack);
    };
    const auto data_of = [](const std::vector<std::byte>& pack) -> std::optional<tl::DataBox> {
        auto opened = tl::Pack::open(std::make_unique<tl::MemorySource>(pack));
        ATLAS_REQUIRE_OR_RETURN(std::nullopt, opened.has_value() && opened->head() != nullptr);
        return opened->head()->data;
    };
    const auto box = [](std::int32_t south, std::int32_t west, std::int32_t north, std::int32_t east) {
        return std::format(R"( "atlas": {{"box": "{},{},{},{}"}},)", south, west, north, east);
    };
    // every window but the local lane's: its data is its whole box's, and its pack is to the byte what it was
    const std::vector<std::byte> whole = built("");
    CHECK(!data_of(whole));
    // a part within the tile
    const tl::DataBox part{
        .south = tb[0] + 1'000, .west = tb[1] + 2'000, .north = tb[2] - 3'000, .east = tb[3] - 4'000};
    const std::vector<std::byte> partial = built(box(part.south, part.west, part.north, part.east));
    CHECK(data_of(partial) == part);
    CHECK(partial.size() > whole.size());
    // one that reaches beyond the tile (a window's data's box has a margin) is its part of the tile
    CHECK(data_of(built(box(tb[0] - 50'000, part.west, tb[2] + 50'000, tb[3] + 50'000))) ==
          tl::DataBox{.south = tb[0], .west = part.west, .north = tb[2], .east = tb[3]});
    // the whole tile, none of it, or what does not read: no part named, the head every window's (its length the
    // whole's: the data's SHA-256 alone differs)
    for (const std::string& none :
         {box(tb[0] - 50'000, tb[1] - 50'000, tb[2] + 50'000, tb[3] + 50'000),
          box(tb[2] + 10, tb[1], tb[2] + 20, tb[3]), std::string(R"( "atlas": {"box": "north of here"},)"),
          std::string(R"( "atlas": {"box": "1,2,3"},)"), std::string(R"( "atlas": {"box": "1,2,3,4,5"},)")}) {
        const std::vector<std::byte> pack = built(none);
        CHECK(!data_of(pack));
        CHECK(pack.size() == whole.size());
    }
    // beside the date the data was last fetched whole
    CHECK(data_of(built(std::format(R"( "atlas": {{"whole": "2026-10-01T00:00:00Z", "box": "{},{},{},{}"}},)",
                                    part.south, part.west, part.north, part.east))) == part);
    // its cell gives the part for its tile, and nothing for a neighbour built from its whole box's data
    tl::Store store;
    ATLAS_REQUIRE(
        store.add({.id = "window/part", .kind = tl::PackKind::window, .path = written(partial, "data-box-part")})
            .has_value());
    ATLAS_REQUIRE(store.packs().size() == 1);
    CHECK(store.packs()[0]->data_of(k) == part);
    CHECK(!store.packs()[0]->data_of(tl::TileKey(14, k.x + 1, k.y)));
    // built again from its whole box's data (the window's own answer, online), its cell names no part
    ATLAS_REQUIRE(
        store.add({.id = "window/part", .kind = tl::PackKind::window, .path = written(whole, "data-box-whole")})
            .has_value());
    ATLAS_REQUIRE(store.packs().size() == 1);
    CHECK(!store.packs()[0]->data_of(k));
}

TEST_CASE("load: a window that holds nothing to draw is a pack without a tile, which says so and joins no cell") {
    // The Westerkerk's window: a house in it; no data at all (the open sea, where no coastline is near); a house in its
    // margin alone, which the window beside it draws. Until 22 October such a window wrote no tile, so the core kept
    // asking for its place and the app fetched its data again every half second while it was in view.
    const tl::TileKey k = tl::tile_of(14, 523'746'000, 48'840'000);
    const std::array<std::int32_t, 4> tb = tl::tile_box(k);
    const auto ring = [](double lat, double lon) {
        return std::format(R"([{{"lat": {:.7f}, "lon": {:.7f}}}, {{"lat": {:.7f}, "lon": {:.7f}}},
    {{"lat": {:.7f}, "lon": {:.7f}}}, {{"lat": {:.7f}, "lon": {:.7f}}}, {{"lat": {:.7f}, "lon": {:.7f}}}])",
                           lat, lon, lat, lon + 0.0002, lat + 0.0002, lon + 0.0002, lat + 0.0002, lon, lat, lon);
    };
    const auto house = [&ring](int id, double lat, double lon) {
        return std::format(R"({{"type": "way", "id": {}, "tags": {{"building": "house"}}, "geometry": {}}})", id,
                           ring(lat, lon));
    };
    const auto answer = [](const std::string& elements) {
        return R"({"version": 0.6, "osm3s": {"timestamp_osm_base": "2026-10-22T18:00:00Z"}, "elements": [
)" + elements + "]}";
    };
    const auto bytes = [](const std::string& s) { return std::as_bytes(std::span(s.data(), s.size())); };
    const double north = static_cast<double>(tb[2]) / 1e7;
    const double middle = static_cast<double>(tb[1] + tb[3]) / 2e7;
    const std::string with = answer(house(10, 52.3745, 4.8840));
    const std::string none = answer("");
    const std::string margin = answer(house(11, north + 0.0004, middle)); // about 45 m north of the tile
    const load::WindowPlace place = load::place_of(k);
    const auto built = load::build_window(bytes(with), k, place);
    ATLAS_REQUIRE(built.has_value(), built.error().what);
    const auto empty = load::build_window(bytes(none), k, place);
    ATLAS_REQUIRE(empty.has_value(), empty.error().what);
    const auto beside = load::build_window(bytes(margin), k, place);
    ATLAS_REQUIRE(beside.has_value(), beside.error().what);
    CHECK(built->features > 0);
    CHECK(empty->features == 0);
    CHECK(beside->features == 0);
    // each says in its manifest how many tiles it holds, and the versions it was built with, as the packer's say them
    for (const auto* w : {&*built, &*empty, &*beside}) {
        auto pack = tl::Pack::open(std::make_unique<tl::MemorySource>(w->pack));
        ATLAS_REQUIRE(pack.has_value(), tl::describe(pack.error()));
        const auto manifest = manifest_of(w->pack);
        ATLAS_REQUIRE(manifest.has_value());
        const tl::Value m = manifest->root();
        const std::size_t tiles = w == &*built ? 1 : 0;
        CHECK(pack->chunks().chunks().size() == tiles);
        CHECK(m.find("chunks").value_or(tl::Value()).integer() == static_cast<std::int64_t>(tiles));
        CHECK(m.find("engine_version").value_or(tl::Value()).string() == load::stage_p_version);
        CHECK(m.find("style_version").value_or(tl::Value()).string() == load::style_version());
        // the version the app holds a window to (load::window_version): one of another is not drawn
        CHECK(std::format("{} {}", m.find("engine_version").value_or(tl::Value()).string().value_or(""),
                          m.find("style_version").value_or(tl::Value()).string().value_or("")) ==
              load::window_version());
        CHECK(m.find("window").value_or(tl::Value()).string() == place.name);
    }
    // in the store: a window without a tile joins no cell; with its house, its frame cell's pack; built again without
    // it (the house gone), it leaves the cell, whose pack goes with its last window
    tl::Store store;
    const std::string id = "window/" + place.name;
    const auto add = [&store, &id](const std::vector<std::byte>& pack, const std::string& name) {
        return store.add({.id = id, .kind = tl::PackKind::window, .path = written(pack, name)});
    };
    ATLAS_REQUIRE(add(empty->pack, "nothing.atlas").has_value());
    CHECK(store.packs().empty());
    CHECK(store.find(k).empty());
    ATLAS_REQUIRE(add(built->pack, "house.atlas").has_value());
    CHECK(store.find(k).size() == 1);
    CHECK(store.holder_of(id) == tl::Store::cell_id(tl::TileKey(10, k.x >> 4U, k.y >> 4U)));
    ATLAS_REQUIRE(add(beside->pack, "margin.atlas").has_value());
    CHECK(store.packs().empty());
    CHECK(store.find(k).empty());
    CHECK(store.holder_of(id) == id);
}

TEST_CASE("load: a water ring that reaches far: a region's cut refuses it, a window cuts its own tile") {
    // A lake from the Westerkerk 260 km south, 70 km wide at its foot: about 8,000 tiles of L14, more than a ring may
    // reach. The nightly fuzzer flung a vertex so (23 October): the region's cut made a piece of the ring for every
    // tile until it ran out of memory.
    const tl::TileKey k = tl::tile_of(14, 523'746'000, 48'840'000);
    const std::string lake = R"({"version": 0.6, "osm3s": {"timestamp_osm_base": "2026-10-23T03:00:00Z"}, "elements": [
{"type": "way", "id": 20, "tags": {"natural": "water"}, "geometry": [
    {"lat": 52.3745, "lon": 4.8840}, {"lat": 50.0, "lon": 4.8840}, {"lat": 50.0, "lon": 5.8840},
    {"lat": 52.3745, "lon": 4.8840}]}]})";
    const auto bytes = std::as_bytes(std::span(lake.data(), lake.size()));
    const load::WindowPlace place = load::place_of(k);
    const auto built = load::build_window(bytes, k, place);
    ATLAS_REQUIRE(built.has_value(), built.error().what);
    CHECK(built->features == 1);
    const auto doc = osm::read_overpass(bytes);
    ATLAS_REQUIRE(doc.has_value());
    const load::RegionConfig config{.name = place.region,
                                    .frame = place.frame,
                                    .bbox = load::window_box(k),
                                    .tradition = nullptr,
                                    .palette = load::region_palette(place.region)};
    const auto scene = load::load_region(*doc, config);
    ATLAS_REQUIRE(scene.has_value());
    REQUIRE(scene->water.size() == 1);
    const auto refused = load::cut_region(*scene, place.frame, {});
    ATLAS_REQUIRE(!refused.has_value());
    CHECK(refused.error().what.starts_with("water 0 reaches "));
    CHECK(refused.error().what.ends_with(" tiles of L14, more than a ring may (4096)"));
}

TEST_CASE("load: where a window is, by the port's Countries") {
    CHECK(load::country_of(52.3746, 4.8840) == "NL");
    CHECK(load::country_of(48.8580, 2.3440) == "FR");
    CHECK(load::country_of(60.3972, 5.3240) == "NO");
    CHECK(load::country_of(51.5150, -0.2040) == "GB");
    CHECK(load::country_of(43.4677, 11.0432) == "IT");
    CHECK(load::country_of(40.7128, -74.0060) == "US");
    CHECK(load::country_of(49.6116, 6.1319) == "LU"); // inside BE's, DE's and FR's boxes too: the smallest wins
    CHECK(load::country_of(0.0, -160.0) == std::nullopt);
    CHECK(load::timezone_of("NL", 52.37, 4.88) == "Europe/Amsterdam");
    CHECK(load::timezone_of("US", 40.71, -74.0) == "America/New_York");
    CHECK(load::timezone_of("US", 34.05, -118.24) == "America/Los_Angeles");
    CHECK(load::timezone_of("AU", -33.87, 151.21) == "Australia/Sydney");
    CHECK(load::timezone_of("ZZ", 0, 0) == "UTC");
    CHECK(load::timezone_of(std::nullopt, 0, 0) == "UTC");
    CHECK(load::tz_hours("Europe/Amsterdam") == 2); // summer time on 1 October 2026
    CHECK(load::tz_hours("Europe/London") == 1);
    CHECK(load::tz_hours("America/New_York") == -4);
    CHECK(load::tz_hours("Asia/Kolkata") == 5); // +5:30, rounded down
    CHECK(load::tz_hours("Asia/Tehran") == 3);
    CHECK(load::tz_hours("Pacific/Auckland") == 13);
    CHECK(load::tz_hours("UTC") == 0);
    CHECK(load::tz_hours("Nowhere/Else") == 0);
    CHECK(load::tradition_of("NL") == "nl_amsterdam");
    CHECK(load::tradition_of("GB") == "gb_terrace");
    CHECK(load::tradition_of("US") == std::nullopt);
    for (const std::string_view name : {"fr_paris", "gb_terrace", "it_tuscan", "nl_amsterdam", "no_timber"}) {
        CHECK_MESSAGE(load::tradition_named(name) != nullptr, name);
    }
    CHECK(load::tradition_named("xx") == nullptr);
}

TEST_CASE("load: a window's box, frame and place") {
    const tl::TileKey tile = tl::tile_of(14, 523'746'000, 48'840'000); // the Westerkerk's
    const std::array<std::int32_t, 4> tb = tl::tile_box(tile);
    const std::array<double, 4> box = load::window_box(tile);
    // at least the margin beyond the tile's edges, and not much more
    const double north = (box[2] - (tb[2] / 1e7)) * 110540.0;
    const double east = (box[3] - (tb[3] / 1e7)) * 111320.0 * atlas::pymath::cos(atlas::pymath::radians(box[2]));
    CHECK(north == doctest::Approx(200.0).epsilon(1e-9));
    CHECK(east >= 199.9);
    CHECK(east <= 201.0);
    // the frame of its L10 cell: shared by every window in the cell
    const tl::Frame f = load::frame_of(tile);
    const tl::Frame g = load::frame_of(tl::TileKey(14, (tile.x & ~15U) + 15, (tile.y & ~15U)));
    CHECK(f.lat0 == g.lat0);
    CHECK(f.lon0 == g.lon0);
    CHECK(f.kx == g.kx);
    CHECK(f.lat0 * 1e4 == std::round(f.lat0 * 1e4));
    CHECK(f.kz == 110540.0);
    CHECK(f.kx == 111320.0 * atlas::pymath::cos(atlas::pymath::radians(f.lat0)));
    const load::WindowPlace p = load::place_of(tile);
    CHECK(p.name == std::to_string(tile.z) + "/" + std::to_string(tile.x) + "/" + std::to_string(tile.y));
    CHECK(p.country == "NL");
    // the Netherlands draw the renders' New looks, as the bundled Westerkerk does, not the Dutch kit
    CHECK(p.new_looks);
    CHECK_FALSE(p.tradition.has_value());
    CHECK(load::draws_new_looks("NL"));
    CHECK_FALSE(load::draws_new_looks("FR"));
    CHECK_FALSE(load::draws_new_looks(std::nullopt));
    CHECK(p.zone == "Europe/Amsterdam");
    CHECK(p.tz_h == 2);
    CHECK(p.region == "window");
    CHECK(p.close_up);
    CHECK(p.frame.lat0 == f.lat0);
}

namespace {

/// Every L14 tile of the canal ring's pack in `dir` built again as a window from the region's raw.json in `regions`, in
/// the region's frame and by its rules, in the renders' New looks and close up with `new_looks` (as the app's canal
/// ring and the windows around it in the Netherlands are cut), and each compared with the pack's tile, line by line of
/// their canonical dumps.
void canal_ring_window_by_window(const std::string& regions, const std::string& dir, bool new_looks) {
    const std::string text = read_text(std::filesystem::path(regions) / "grachten" / "raw.json");
    ATLAS_REQUIRE(!text.empty());
    const auto doc = osm::read_overpass(std::as_bytes(std::span(text.data(), text.size())));
    ATLAS_REQUIRE(doc.has_value());
    auto pack = atlas::test::open_pack(dir + "/grachten.atlas");
    ATLAS_REQUIRE(pack.has_value(), tl::describe(pack.error()));
    const tl::Frame frame = pack->head()->frame;
    const load::WindowPlace place{.name = "grachten",
                                  .frame = frame,
                                  .region = "grachten",
                                  .new_looks = new_looks,
                                  .close_up = new_looks,
                                  .zone = "Europe/Amsterdam",
                                  .tz_h = 2};
    tl::Zstd zstd;
    tl::TileDecoder decoder;
    atlas::Arena arena(8U << 20U, atlas::Growth::grows, "window test, the packer's tile");
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    std::size_t windows = 0;
    std::size_t lines = 0;
    std::size_t differing = 0;
    std::size_t features = 0;
    double load_ms = 0;
    double cut_ms = 0;
    std::size_t elements = 0;
    std::size_t identified = 0;
    std::size_t unidentified = 0;
    for (const tl::ChunkRef& chunk : pack->chunks().chunks()) {
        if (chunk.tile.z != load::window_level) continue;
        ++windows;
        arena.reset();
        const auto theirs = pack->decode(chunk, zstd, decoder, arena, raw, scratch);
        ATLAS_REQUIRE(theirs.has_value(), tl::describe(theirs.error()));
        const osm::Document mine = query(*doc, load::window_box(chunk.tile));
        elements += mine.elements().size();
        const auto built = load::build_window(mine, tl::Sha256Digest{}, chunk.tile, place);
        ATLAS_REQUIRE(built.has_value(), built.error().what);
        load_ms += built->load_ms;
        cut_ms += built->cut_ms;
        features += built->features;
        auto window = tl::Pack::open(std::make_unique<tl::MemorySource>(built->pack));
        ATLAS_REQUIRE(window.has_value(), tl::describe(window.error()));
        ATLAS_REQUIRE(window->chunks().chunks().size() == 1);
        tl::TileDecoder decoder2;
        atlas::Arena arena2(8U << 20U, atlas::Growth::grows, "window test, the window's tile");
        std::vector<std::byte> raw2;
        std::vector<std::byte> scratch2;
        const auto ours = window->decode(window->chunks().chunks()[0], zstd, decoder2, arena2, raw2, scratch2);
        ATLAS_REQUIRE(ours.has_value(), tl::describe(ours.error()));
        // every ground feature and line of a window carries its element's id
        {
            std::istringstream dumped(tl::canonical_dump(*ours));
            std::string l;
            while (std::getline(dumped, l)) {
                if (l.starts_with("ground ") || l.starts_with("line ")) {
                    ++identified;
                    if (l.find(" id=") == std::string::npos) ++unidentified;
                }
            }
        }
        const std::vector<std::string> a = masked(tl::canonical_dump(*ours), -1);
        const std::vector<std::string> b = masked(tl::canonical_dump(*theirs), 7); // the home view's variants
        lines += b.size();
        std::size_t wrong = 0;
        for (std::size_t i = 0; i < std::max(a.size(), b.size()); ++i) {
            const std::string none = "(none)";
            const std::string& x = i < a.size() ? a[i] : none;
            const std::string& y = i < b.size() ? b[i] : none;
            if (x == y) continue;
            if (wrong++ < 2) {
                FAIL_CHECK("window ", chunk.tile.x, "/", chunk.tile.y, " line ", i, "\n  window: ", x.substr(0, 300),
                           "\n  packer: ", y.substr(0, 300));
            }
        }
        differing += wrong;
    }
    MESSAGE("the canal ring's ", windows, " windows: ", elements, " elements asked for in all, ", features,
            " features; ", lines, " lines of the packer's, ", differing, " not the window's; loaded in ", load_ms,
            " ms, cut in ", cut_ms, " ms");
    CHECK(windows > 0);
    CHECK(differing == 0);
    MESSAGE(identified, " ground features and lines in the windows, ", unidentified, " without their element");
    CHECK(identified > 0);
    CHECK(unidentified == 0);
}

} // namespace

// The app's canal ring as the APK's bundled set held it until the map left the APK (0c58e8ce): cut in the New looks by
// `packer render-tiles --bundled <dir> --core <atlas_stagep> --new-looks`, which still makes it, though no job does
// (no CI run sets ATLAS_APP_TILES_DIR). It and the windows the phone builds around it are one cut in one look
// (ENGINE.md step 3, one Netherlands): each of its L14 tiles is the New looks' window of its place, but for the frame
// (a window's is its frame cell's, so the test builds them in the region's) and the region's home view.
TEST_CASE(
    "load: the app's canal ring is the New looks' windows, tile for tile (ATLAS_REGIONS_DIR, ATLAS_APP_TILES_DIR)") {
    const std::string regions = atlas::test::environment("ATLAS_REGIONS_DIR");
    const std::string dir = atlas::test::environment("ATLAS_APP_TILES_DIR");
    if (regions.empty() || dir.empty()) {
        // CI sets ATLAS_REGIONS_DIR alone. The pack this needs is cut by this commit's stage P, and a published copy
        // would be an older cut's, failing here at every change of stage P until it was published again: so none is
        // published, and the case stays the one CI names as skipped (the Architect, landing 4b, 3.3, 1 Dec 2026)
        MESSAGE("ATLAS_REGIONS_DIR or ATLAS_APP_TILES_DIR is not set: the app's canal ring is not compared here. It "
                "needs the app's own grachten.atlas cut by this commit's stage P (:app:benchTiles with ATLAS_STAGEP, "
                "android.yml's artifact atlas-bench-packs), which no Core job has: whoever changes the cut runs it");
        return;
    }
    canal_ring_window_by_window(regions, dir, true);
}

// Every rule of the buildings' cleaning fits the window (load/Clean.hpp): a window holds its tile's box and 200 m,
// each way whole, and a building is cleaned in the window of the tile its mapped centroid lies in, with what that
// window holds. The canal ring's 16 windows, each loaded as the phone loads it, its buildings kept where they are
// filed, and all of them together cleaned once more: what that finds still to do is what the windows left (a pair one
// of which reaches more than 200 m past the other's tile is in neither's window whole).
TEST_CASE("load: the canal ring's windows, each cleaned alone, hold nothing that cannot be there (ATLAS_REGIONS_DIR)") {
    const std::string regions = atlas::test::environment("ATLAS_REGIONS_DIR");
    if (regions.empty()) {
        MESSAGE("ATLAS_REGIONS_DIR is not set: no window is built from the canal ring here");
        return;
    }
    const std::string text = read_text(std::filesystem::path(regions) / "grachten" / "raw.json");
    ATLAS_REQUIRE(!text.empty());
    const auto doc = osm::read_overpass(std::as_bytes(std::span(text.data(), text.size())));
    ATLAS_REQUIRE(doc.has_value());
    // the region's frame, for all of them together
    const tl::Frame whole{.lat0 = 52.372, .lon0 = 4.891, .kx = 0x1.097c73fb3b404p+16, .kz = 110540};
    const load::RegionConfig region{.name = "grachten",
                                    .frame = whole,
                                    .bbox = {52.36, 4.872, 52.393, 4.922},
                                    .tradition = nullptr,
                                    .palette = load::amsterdam_palette()};
    const auto loaded = load::load_region(*doc, region);
    ATLAS_REQUIRE(loaded.has_value());
    // each drawn footprint of the region loaded whole, by its element and its mapped place, for the comparison
    const auto key_of = [](const load::Building& b, bool part, const tl::GridPoint& first) {
        return std::format("{}{}{}@{},{}", part ? "p" : "b", b.relation ? "r" : "w", b.id, first.lat, first.lon);
    };
    const auto grid_of = [](const tl::Frame& f, const std::vector<load::V2>& poly) {
        std::vector<tl::GridPoint> out;
        out.reserve(poly.size());
        for (const load::V2& p : poly) {
            out.emplace_back(tl::grid_lat(f, p.z).value_or(0), tl::grid_lon(f, p.x).value_or(0));
        }
        return out;
    };
    struct Kept {
        std::vector<tl::GridPoint> ring;
        double min = 0;
        double h = 0;
        bool part = false;
    };
    std::unordered_map<std::string, std::vector<tl::GridPoint>> as_whole;
    // what the region loaded whole has of an element a window draws and it does not: hidden there, or filed elsewhere
    const auto element_of = [](const load::Building& b, bool part) {
        return std::format("{}{}{}", part ? "p" : "b", b.relation ? "r" : "w", b.id);
    };
    std::unordered_set<std::string> hidden_whole;
    std::unordered_set<std::string> elements_whole;
    for (const auto* list : {&loaded->buildings, &loaded->parts}) {
        for (const load::Building& b : *list) {
            const load::V2 at = b.at ? *b.at : atlas::geometry::centroid(b.poly);
            const tl::GridPoint ref = tl::nearest_grid(whole, at.x, at.z);
            elements_whole.insert(element_of(b, list == &loaded->parts));
            if (b.hidden) {
                hidden_whole.insert(key_of(b, list == &loaded->parts, ref));
                continue;
            }
            as_whole[key_of(b, list == &loaded->parts, ref)] = grid_of(whole, b.poly);
        }
    }
    const tl::TileKey sw = tl::tile_of(load::window_level, 523'600'000, 48'720'000);
    const tl::TileKey ne = tl::tile_of(load::window_level, 523'930'000, 49'220'000);
    std::vector<Kept> kept;
    std::size_t windows = 0;
    std::size_t differ = 0;
    std::size_t absent = 0;
    std::size_t absent_hidden = 0; // of them: hidden in the region loaded whole
    std::size_t absent_moved = 0;  // of them: the element is there, filed at another point
    std::string absent_first;
    load::BuildingCounts sum;
    for (std::uint32_t y = ne.y; y <= sw.y; ++y) {
        for (std::uint32_t x = sw.x; x <= ne.x; ++x) {
            const tl::TileKey tile{load::window_level, x, y};
            const load::WindowPlace place = load::place_of(tile);
            const osm::Document mine = query(*doc, load::window_box(tile));
            const load::RegionConfig config{.name = place.region,
                                            .frame = place.frame,
                                            .bbox = load::window_box(tile),
                                            .tradition = nullptr,
                                            .keep_homes = place.new_looks,
                                            .close_up = place.close_up,
                                            .palette = load::region_palette(place.region)};
            const auto scene = load::load_region(mine, config);
            ATLAS_REQUIRE(scene.has_value());
            ++windows;
            sum.unsettled += scene->counts.unsettled;
            sum.overlapping_pairs += scene->counts.overlapping_pairs;
            for (const auto* list : {&scene->buildings, &scene->parts}) {
                for (const load::Building& b : *list) {
                    const load::V2 at = b.at ? *b.at : atlas::geometry::centroid(b.poly);
                    const tl::GridPoint ref = tl::nearest_grid(place.frame, at.x, at.z);
                    if (tl::tile_of(load::window_level, ref.lat, ref.lon) != tile || b.hidden) continue;
                    Kept k{.ring = grid_of(place.frame, b.poly), .min = b.min, .h = b.h, .part = list == &scene->parts};
                    // as the region loaded whole has it? (the same element filed at the same place, the same ring)
                    const tl::GridPoint in_whole =
                        tl::nearest_grid(whole, whole.x(ref.lon), whole.z(ref.lat)); // the same grid point, both frames
                    // (a centroid is its corners' mean, which for one footprint in a hundred lies half a grid step
                    // between two points: it then rounds either way, by the frame it is measured in)
                    std::string key = key_of(b, k.part, in_whole);
                    auto it = as_whole.find(key);
                    for (std::int32_t d = 0; d < 9 && it == as_whole.end(); ++d) { // the nine points around it
                        const tl::GridPoint beside{in_whole.lat + (d / 3) - 1, in_whole.lon + (d % 3) - 1};
                        const std::string other = key_of(b, k.part, beside);
                        if (as_whole.contains(other) || hidden_whole.contains(other)) {
                            key = other;
                            it = as_whole.find(key);
                            break;
                        }
                    }
                    if (it == as_whole.end()) {
                        const bool hidden = hidden_whole.contains(key);
                        const bool moved = !hidden && elements_whole.contains(element_of(b, k.part));
                        absent_hidden += hidden ? 1U : 0U;
                        absent_moved += moved ? 1U : 0U;
                        if (absent++ < 6) {
                            absent_first += std::format(" {}{}", key, hidden ? " (hidden)" : (moved ? " (moved)" : ""));
                        }
                    } else if (it->second != k.ring) {
                        ++differ;
                    }
                    kept.push_back(std::move(k));
                }
            }
        }
    }
    // all of them together, cleaned once more: whatever it finds, the windows left
    load::Scene together;
    for (const Kept& k : kept) {
        load::Building b;
        for (const tl::GridPoint& p : k.ring) b.poly.emplace_back(whole.x(p.lon), whole.z(p.lat));
        b.min = k.min;
        b.h = k.h;
        b.bb = load::box_of(b.poly);
        (k.part ? together.parts : together.buildings).push_back(std::move(b));
    }
    load::clean_buildings(together, whole);
    const load::BuildingCounts& c = together.counts;
    const std::string line = std::format(
        "the canal ring's {} windows: {} drawn footprints kept; together they leave {} pairs overlapping in plan and "
        "height, {} outlines to cut by parts, {} to hide, {} bases to raise; {} are not the region's loaded whole, {} "
        "it does not draw ({} hidden there, {} filed at another point; the first:{}); {} cleanings unsettled",
        windows, kept.size(), c.pairs_before, c.covered, c.hidden, c.raised, differ, absent, absent_hidden,
        absent_moved, absent_first, sum.unsettled);
    MESSAGE(line);
    (void)std::printf("%s\n", line.c_str()); // NOLINT: the line a run's log keeps
    CHECK(windows == 16);
    CHECK(sum.overlapping_pairs == 0);
    CHECK(sum.unsettled == 0);
    CHECK(c.pairs_before == 0);
    CHECK(c.covered + c.hidden == 0);
    // what a window keeps is the region loaded whole's footprint, ring for ring, and nothing the whole does not draw
    // (both 0 since 17 November, printed until CI had the regions' data: the Architect's 7.2)
    CHECK(differ == 0);
    CHECK(absent == 0);
}

TEST_CASE("load: a window anywhere: Paris, with its country's tradition (ATLAS_REGIONS_DIR)") {
    const std::string regions = atlas::test::environment("ATLAS_REGIONS_DIR");
    if (regions.empty()) {
        MESSAGE("ATLAS_REGIONS_DIR is not set: no window is built in Paris here");
        return;
    }
    const std::string text = read_text(std::filesystem::path(regions) / "paris" / "raw.json");
    ATLAS_REQUIRE(!text.empty());
    const auto doc = osm::read_overpass(std::as_bytes(std::span(text.data(), text.size())));
    ATLAS_REQUIRE(doc.has_value());
    // the window around the Louvre's courtyard
    const tl::TileKey tile = tl::tile_of(14, 488'610'000, 23'360'000);
    const load::WindowPlace place = load::place_of(tile);
    CHECK(place.country == "FR");
    CHECK(place.tradition == "fr_paris");
    const osm::Document mine = query(*doc, load::window_box(tile));
    const auto built = load::build_window(mine, tl::Sha256Digest{}, tile, place);
    ATLAS_REQUIRE(built.has_value(), built.error().what);
    auto window = tl::Pack::open(std::make_unique<tl::MemorySource>(built->pack));
    ATLAS_REQUIRE(window.has_value(), tl::describe(window.error()));
    const tl::RenderHead& head = *window->head();
    CHECK(head.region == place.name);
    CHECK(head.levels == std::vector<std::uint8_t>{14});
    CHECK(head.frame.lat0 == place.frame.lat0);
    CHECK(head.engine_version == load::stage_p_version);
    CHECK(head.views().empty());
    CHECK(head.bands().size() == 5);
    const tl::StyleTables* style = window->style_tables();
    ATLAS_REQUIRE(style != nullptr);
    CHECK(style->table("tradition").has_value());
    const auto scene = style->table("scene");
    ATLAS_REQUIRE(scene.has_value());
    CHECK(scene->find("tradition").value_or(tl::Value()).string() == "fr_paris");
    ATLAS_REQUIRE(window->style() != nullptr);
    CHECK(window->style()->tone);
    ATLAS_REQUIRE(window->chunks().chunks().size() == 1);
    CHECK(window->chunks().chunks()[0].tile.packed() == tile.packed());
    CHECK(built->features > 1000);
    // its buildings in fr_paris's kit, with its details: its windows, party chimneys on the walls neighbours share
    KitCounts kit;
    count_kit(*window, kit);
    CHECK(kit.kit > 0);
    CHECK(kit.windows > 0);
    CHECK(kit.chimneys > 0);
    CHECK(kit.with_party > 0);
    // the manifest the app reads a render pack by: its box (the tile's), its origin (the frame's), profile, time zone
    const std::span<const std::byte> bytes(built->pack);
    const auto manifest_bytes =
        (std::to_integer<std::uint32_t>(bytes[12]) << 24U) | (std::to_integer<std::uint32_t>(bytes[13]) << 16U) |
        (std::to_integer<std::uint32_t>(bytes[14]) << 8U) | std::to_integer<std::uint32_t>(bytes[15]);
    const auto manifest = tl::read_json(bytes.subspan(20, manifest_bytes));
    ATLAS_REQUIRE(manifest.has_value());
    const tl::Value m = manifest->root();
    CHECK(m.find("layout").value_or(tl::Value()).string() == "render-tiles");
    CHECK(m.find("profile").value_or(tl::Value()).string() == "region");
    CHECK(m.find("tz").value_or(tl::Value()).string() == "Europe/Paris");
    const tl::Value origin = m.find("origin").value_or(tl::Value());
    CHECK(origin.find("lat").value_or(tl::Value()).real() == place.frame.lat0);
    CHECK(origin.find("lon").value_or(tl::Value()).real() == place.frame.lon0);
    const std::array<std::int32_t, 4> tb = tl::tile_box(tile);
    const tl::Value box = m.find("bbox").value_or(tl::Value());
    CHECK(box.find("south").value_or(tl::Value()).real() == static_cast<double>(tb[0]) / 1e7);
    CHECK(box.find("east").value_or(tl::Value()).real() == static_cast<double>(tb[3]) / 1e7);
    CHECK(m.find("config").value_or(tl::Value()).find("views").value_or(tl::Value()).size() == 0);
    MESSAGE("Paris's window ", place.name, ": ", mine.elements().size(), " elements, ", built->features, " features, ",
            built->pack.size(), " bytes; loaded at five tolerances in ", built->load_ms, " ms, cut in ", built->cut_ms,
            " ms, written in ", built->write_ms, " ms; ", kit.kit, " buildings in its kit (", kit.windows,
            " with its windows, ", kit.chimneys, " with chimneys), ", kit.with_party, " with ", kit.party_walls,
            " party walls");
}

TEST_CASE("load: a window in Bergen carries its kit's timber boards (ATLAS_REGIONS_DIR)") {
    // a region's pack of Bergen is not built (its sea reaches beyond its frame's grid); a window has a frame of its own
    const std::string regions = atlas::test::environment("ATLAS_REGIONS_DIR");
    if (regions.empty()) {
        MESSAGE("ATLAS_REGIONS_DIR is not set: no window is built in Bergen here");
        return;
    }
    const std::string text = read_text(std::filesystem::path(regions) / "bergen" / "raw.json");
    ATLAS_REQUIRE(!text.empty());
    const auto doc = osm::read_overpass(std::as_bytes(std::span(text.data(), text.size())));
    ATLAS_REQUIRE(doc.has_value());
    // the window around Bryggen's wharf
    const tl::TileKey tile = tl::tile_of(14, 603'975'000, 53'245'000);
    const load::WindowPlace place = load::place_of(tile);
    CHECK(place.country == "NO");
    CHECK(place.tradition == "no_timber");
    const osm::Document mine = query(*doc, load::window_box(tile));
    const auto built = load::build_window(mine, tl::Sha256Digest{}, tile, place);
    ATLAS_REQUIRE(built.has_value(), built.error().what);
    auto window = tl::Pack::open(std::make_unique<tl::MemorySource>(built->pack));
    ATLAS_REQUIRE(window.has_value(), tl::describe(window.error()));
    ATLAS_REQUIRE(window->chunks().chunks().size() == 1);
    KitCounts kit;
    count_kit(*window, kit);
    CHECK(kit.kit > 0);
    CHECK(kit.boards > 0);
    MESSAGE("Bergen's window ", place.name, ": ", built->features, " features; ", kit.kit, " buildings in its kit, ",
            kit.boards, " with timber boards, ", kit.chimneys, " with chimneys");
}

TEST_CASE(
    "load: the windows of a frame cell are one pack in the store, composed from their files (ATLAS_REGIONS_DIR)") {
    const std::string regions = atlas::test::environment("ATLAS_REGIONS_DIR");
    if (regions.empty()) {
        MESSAGE("ATLAS_REGIONS_DIR is not set: no windows are built here");
        return;
    }
    const std::string text = read_text(std::filesystem::path(regions) / "grachten" / "raw.json");
    ATLAS_REQUIRE(!text.empty());
    const auto doc = osm::read_overpass(std::as_bytes(std::span(text.data(), text.size())));
    ATLAS_REQUIRE(doc.has_value());
    // three windows of the canal ring, anywhere's way: their frame cell's frame, the Netherlands' tradition
    const tl::TileKey a = tl::tile_of(14, 523'746'000, 48'840'000); // the Westerkerk's
    const std::array<tl::TileKey, 3> keys = {a, tl::TileKey(14, a.x + 1, a.y), tl::TileKey(14, a.x, a.y + 1)};
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "windows";
    std::filesystem::create_directories(folder);
    tl::Store store;
    std::vector<std::vector<std::byte>> tiles;
    for (const tl::TileKey& k : keys) {
        ATLAS_REQUIRE((k.x >> 4U) == (a.x >> 4U) && (k.y >> 4U) == (a.y >> 4U)); // one frame cell
        const auto built =
            load::build_window(query(*doc, load::window_box(k)), tl::Sha256Digest{}, k, load::place_of(k));
        ATLAS_REQUIRE(built.has_value(), built.error().what);
        const std::filesystem::path file = folder / (std::to_string(k.x) + "-" + std::to_string(k.y) + ".atlas");
        {
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(built->pack.data()), // NOLINT: the pack's bytes as chars
                      static_cast<std::streamsize>(built->pack.size()));
        }
        // each window's own tile, to hold the cell's to
        auto own = tl::Pack::open(std::make_unique<tl::MemorySource>(built->pack));
        ATLAS_REQUIRE(own.has_value(), tl::describe(own.error()));
        tl::Zstd zstd;
        std::vector<std::byte> raw;
        std::vector<std::byte> scratch;
        ATLAS_REQUIRE(own->unpack(own->chunks().chunks()[0], zstd, raw, scratch).has_value());
        tiles.push_back(raw);
        const auto added =
            store.add({.id = "window/" + load::place_of(k).name, .kind = tl::PackKind::window, .path = file.string()});
        ATLAS_REQUIRE(added.has_value(), tl::describe(added.error()));
    }
    const tl::TileKey cell(10, a.x >> 4U, a.y >> 4U);
    auto packs = store.packs();
    ATLAS_REQUIRE(packs.size() == 1);
    CHECK(packs[0]->id == tl::Store::cell_id(cell));
    CHECK(packs[0]->kind == tl::PackKind::window);
    ATLAS_REQUIRE(packs[0]->pack.head() != nullptr);
    CHECK(packs[0]->pack.head()->region == tl::Store::cell_id(cell));
    CHECK(packs[0]->pack.head()->frame.lat0 == load::frame_of(a).lat0);
    CHECK(packs[0]->pack.chunks().chunks().size() == 3);
    // every window's tile comes out of the cell's pack as it went in, checked against its SHA-256
    tl::Zstd zstd;
    tl::TileDecoder decoder;
    atlas::Arena arena(8U << 20U, atlas::Growth::grows, "window test, a cell's tile");
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const std::vector<tl::StoreHit> hits = store.find(keys[i]);
        ATLAS_REQUIRE(hits.size() == 1);
        std::vector<std::byte> raw;
        arena.reset();
        const auto tile = store.decode(hits[0], zstd, decoder, arena, raw);
        ATLAS_REQUIRE(tile.has_value(), tl::describe(tile.error()));
        CHECK(raw == tiles[i]);
    }
    // a window built again replaces itself; one removed leaves the others; the last removed, the cell's pack
    CHECK(
        store
            .add({.id = "window/" + load::place_of(keys[1]).name,
                  .kind = tl::PackKind::window,
                  .path = (folder / (std::to_string(keys[1].x) + "-" + std::to_string(keys[1].y) + ".atlas")).string()})
            .has_value());
    CHECK(store.packs()[0]->pack.chunks().chunks().size() == 3);
    CHECK(store.remove("window/" + load::place_of(keys[0]).name));
    packs = store.packs();
    ATLAS_REQUIRE(packs.size() == 1);
    CHECK(packs[0]->pack.chunks().chunks().size() == 2);
    CHECK(store.find(keys[0]).empty());
    CHECK(store.find(keys[2]).size() == 1);
    CHECK(store.remove("window/" + load::place_of(keys[1]).name));
    CHECK(store.remove("window/" + load::place_of(keys[2]).name));
    CHECK(store.packs().empty());
    CHECK_FALSE(store.remove("window/none"));
}

namespace {

/// The drawn houseboats of a decoded tile, its buildings and parts as stage T draws them (not hidden, with a height and
/// a ring: geometry/Walls.cpp:901-918), and the ones whose ring carries a seam, by element (`p:` a part).
struct Houseboats {
    std::size_t drawn = 0;
    std::vector<std::string> seamed;
};

void houseboats_of(const tl::Tile& tile, const tl::Frame& frame, Houseboats& out) {
    for (const tl::LayerId id : {tl::LayerId::building, tl::LayerId::part}) {
        const tl::Layer* l = tile.layer(id);
        if (l == nullptr) continue;
        for (std::uint32_t i = 0; i < l->count; ++i) {
            const tl::RingView ring = l->ring(tl::building::ring, i);
            if (l->boolean(tl::building::hidden, i).value_or(false) || !l->decimal(tl::building::h, i).has_value() ||
                ring.size() == 0) {
                continue;
            }
            if ((static_cast<std::uint64_t>(l->integer(tl::building::flags, i)) & tl::building::flag_houseboat) == 0) {
                continue;
            }
            ++out.drawn;
            std::vector<load::V2> poly;
            poly.reserve(ring.size());
            for (std::size_t k = 0; k < ring.size(); ++k) poly.emplace_back(frame.x(ring.lon[k]), frame.z(ring.lat[k]));
            if (!atlas::geometry::seams(poly).empty()) {
                const bool relation = l->string(tl::building::otype, i).value_or(std::string_view{}) == "relation";
                out.seamed.push_back(std::format("{}{}{}", id == tl::LayerId::part ? "p:" : "", relation ? "r" : "w",
                                                 l->integer(tl::building::id, i)));
            }
        }
    }
}

} // namespace

// A houseboat's ring carries no seam. Stage T walls a houseboat on its own (geometry/Houseboats.cpp): a hull on every
// edge of its ring and a cabin within it, testing no seam, so a seam there would stand as a wall across the boat.
// Nothing in the cleaning exempts a houseboat: one that overlaps a jetty or another boat, or that a part covers, is
// cut and seamed as any building is (load/Clean.cpp). The engine audit's 7.1 counted them first (19 November 2026):
// of the canal ring's 1,083 and Paris's 3, none, in each region cut whole (the canal ring as the app's bundled pack is
// cut) and in its windows as the phone builds them.
TEST_CASE("load: the canal ring's and Paris's houseboats carry no seam, cut whole and in windows (ATLAS_REGIONS_DIR)") {
    const std::string regions = atlas::test::environment("ATLAS_REGIONS_DIR");
    if (regions.empty()) {
        MESSAGE("ATLAS_REGIONS_DIR is not set: no houseboat is looked at here");
        return;
    }
    for (const std::string_view name : {std::string_view{"grachten"}, std::string_view{"paris"}}) {
        const std::filesystem::path folder = std::filesystem::path(regions) / name;
        const std::string text = read_text(folder / "raw.json");
        const std::string json = read_text(folder / "region.json");
        ATLAS_REQUIRE(!text.empty() && !json.empty(), name);
        const auto doc = osm::read_overpass(std::as_bytes(std::span(text.data(), text.size())));
        ATLAS_REQUIRE(doc.has_value(), name);
        const auto region = tl::read_json(std::as_bytes(std::span(json.data(), json.size())));
        ATLAS_REQUIRE(region.has_value(), name);
        const tl::Value origin = region->root().find("origin").value_or(tl::Value());
        const tl::Value bbox = region->root().find("bbox").value_or(tl::Value());
        ATLAS_REQUIRE(origin.size() == 2 && bbox.size() == 4, name);
        std::array<double, 4> box{};
        for (std::size_t i = 0; i < box.size(); ++i) box.at(i) = bbox.child(i).number().value_or(0);
        const double lat0 = origin.child(0).number().value_or(0);
        // the region's frame, as the packer gives it (regions_test.cpp's)
        const tl::Frame frame{.lat0 = lat0,
                              .lon0 = origin.child(1).number().value_or(0),
                              .kx = 111320 * atlas::pymath::cos(atlas::pymath::radians(lat0)),
                              .kz = 110540};

        // the region cut whole, the canal ring as the app's bundled pack is (new looks: its homes', no tradition,
        // close up)
        Houseboats whole;
        {
            std::shared_ptr<const load::Tradition> tradition;
            if (const auto t = region->root().find("tradition")) {
                if (const auto named = t->string()) tradition = load::tradition_named(*named);
            }
            load::RegionConfig config{.name = name,
                                      .frame = frame,
                                      .bbox = box,
                                      .tradition = tradition,
                                      .palette = load::region_palette(name)};
            if (name == "grachten") {
                config.keep_homes = true;
                config.tradition.reset();
                config.close_up = true;
            }
            const auto scene = load::load_region(*doc, config);
            ATLAS_REQUIRE(scene.has_value(), name);
            const auto cut = load::cut_region(*scene, frame, {});
            ATLAS_REQUIRE(cut.has_value(), cut.error().what);
            for (const tl::TileFill& t : *cut) {
                if (t.level() != load::window_level) continue;
                auto raw = tl::encode_tile(t);
                ATLAS_REQUIRE(raw.has_value(), tl::describe(raw.error()));
                tl::TileDecoder decoder;
                atlas::Arena arena(8U << 20U, atlas::Growth::grows, "houseboat test, a region's tile");
                const auto tile = decoder.decode(*raw, arena);
                ATLAS_REQUIRE(tile.has_value(), tl::describe(tile.error()));
                houseboats_of(*tile, frame, whole);
            }
        }

        // its windows, each as the phone builds it
        Houseboats windows;
        const auto at = [](double degrees) { return static_cast<std::int32_t>(std::lround(degrees * 1e7)); };
        const tl::TileKey sw = tl::tile_of(load::window_level, at(box[0]), at(box[1]));
        const tl::TileKey ne = tl::tile_of(load::window_level, at(box[2]), at(box[3]));
        for (std::uint32_t y = ne.y; y <= sw.y; ++y) {
            for (std::uint32_t x = sw.x; x <= ne.x; ++x) {
                const tl::TileKey key{load::window_level, x, y};
                const load::WindowPlace place = load::place_of(key);
                const auto built =
                    load::build_window(query(*doc, load::window_box(key)), tl::Sha256Digest{}, key, place);
                ATLAS_REQUIRE(built.has_value(), built.error().what);
                auto pack = tl::Pack::open(std::make_unique<tl::MemorySource>(built->pack));
                ATLAS_REQUIRE(pack.has_value(), tl::describe(pack.error()));
                if (pack->chunks().chunks().empty()) continue;
                tl::Zstd zstd;
                tl::TileDecoder decoder;
                atlas::Arena arena(8U << 20U, atlas::Growth::grows, "houseboat test, a window's tile");
                std::vector<std::byte> raw;
                std::vector<std::byte> scratch;
                const auto tile = pack->decode(pack->chunks().chunks()[0], zstd, decoder, arena, raw, scratch);
                ATLAS_REQUIRE(tile.has_value(), tl::describe(tile.error()));
                houseboats_of(*tile, place.frame, windows);
            }
        }

        const auto first = [](const Houseboats& h) {
            std::string out;
            for (std::size_t i = 0; i < h.seamed.size() && i < 6; ++i) out += " " + h.seamed[i];
            return out;
        };
        const std::string line = std::format(
            "{}'s houseboats: {} drawn cut whole, {} with a seam{}; {} drawn in its windows, {} with a seam{}", name,
            whole.drawn, whole.seamed.size(), first(whole), windows.drawn, windows.seamed.size(), first(windows));
        MESSAGE(line);
        (void)std::printf("%s\n", line.c_str()); // NOLINT: the line a run's log keeps
        CHECK(whole.drawn > 0);
        CHECK(whole.seamed.empty());
        CHECK(windows.drawn == whole.drawn);
        CHECK(windows.seamed.empty());
    }
}
