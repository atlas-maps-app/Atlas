// A region's items whose count follows a length only the tile's coordinates bound (railcap.md's survey; loopbounds'
// items 4 and 10; geometry/Items.hpp): a coaster track's pieces every 3 m (a park's shadows make them again) and a
// conveyor's gaps between its legs every 22 m of a segment. Each track's pieces, each conveyor's gaps over its
// segments, are counted before any is made; a tile takes at most most_tile_coaster_pieces and most_tile_conveyor_gaps,
// and from the first track or conveyor whose would pass, every one still to come has none (TileRegionItems' cuts).
// Built as a test's park window (load::WindowPlace::park), each case's zigzags sized from the bound.
#include "base/arena.hpp"
#include "base/pymath/PyMath.hpp"
#include "geometry/Ground.hpp"
#include "geometry/Items.hpp"
#include "load/Coasters.hpp"
#include "load/Window.hpp"
#include "tests/base/require.hpp"
#include "tiles/Container.hpp"
#include "tiles/Grid.hpp"
#include "tiles/Payload.hpp"
#include "tiles/Source.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gm = atlas::geometry;
namespace tl = atlas::tiles;

namespace {

[[nodiscard]] tl::TileKey westerkerk_tile() { return tl::tile_of(14, 523'746'000, 48'840'000); }

/// An Overpass way of `tags` (a JSON object's members) through `pts` (lat, lon).
[[nodiscard]] std::string way(std::int64_t id, std::string_view tags, const std::vector<std::array<double, 2>>& pts) {
    std::string out = std::format(R"({{"type": "way", "id": {}, "tags": {{{}}}, "geometry": [)", id, tags);
    for (std::size_t i = 0; i < pts.size(); ++i) {
        out += std::format(R"({}{{"lat": {:.7f}, "lon": {:.7f}}})", i == 0 ? "" : ", ", pts[i][0], pts[i][1]);
    }
    return out + "]}";
}

/// A zigzag across the window's tile from south to north and back, `segments` of them, starting `shift` degrees east of
/// its west side's tenth and ending before its east side's fifth: about as long a segment as the tile is tall, less a
/// tenth at each end. Its cell is never the tile's last (last_cell).
[[nodiscard]] std::vector<std::array<double, 2>> zigzag(std::size_t segments, double shift) {
    const std::array<double, 4> box = atlas::load::window_box(westerkerk_tile(), 0.0); // south, west, north, east
    const double south = box[0] + (0.1 * (box[2] - box[0]));
    const double north = box[2] - (0.1 * (box[2] - box[0]));
    const double west = box[1] + (0.1 * (box[3] - box[1])) + shift;
    const double step = 0.7 * (box[3] - box[1]) / static_cast<double>(segments);
    std::vector<std::array<double, 2>> pts;
    for (std::size_t i = 0; i <= segments; ++i)
        pts.push_back({i % 2 == 0 ? south : north, west + (step * static_cast<double>(i))});
    return pts;
}

/// A short way east, `degrees` long, in the tile's south-east cell: the last of its cells, so after every zigzag in the
/// tile's order, its features being in their cells' order.
[[nodiscard]] std::vector<std::array<double, 2>> last_cell(double degrees) {
    const std::array<double, 4> box = atlas::load::window_box(westerkerk_tile(), 0.0);
    const double lat = box[0] + (0.04 * (box[2] - box[0]));
    const double west = box[1] + (0.9 * (box[3] - box[1]));
    return {{lat, west}, {lat, west + degrees}};
}

/// A zigzag's segment's length, metres (its north-south span; the step east is small beside it).
[[nodiscard]] double tooth() {
    const std::array<double, 4> box = atlas::load::window_box(westerkerk_tile(), 0.0);
    return 0.8 * (box[2] - box[0]) * 110540.0;
}

/// The window's tile's region items and its ground (whose park shadows follow the coasters' pieces), built from
/// `ways` as a test's park window (its rides without profiles).
struct WindowItems {
    gm::TileRegionItems items;
    gm::GroundTile ground;
};

[[nodiscard]] WindowItems window_items(const std::vector<std::string>& ways) {
    const tl::TileKey k = westerkerk_tile();
    std::string data = R"({"version": 0.6, "osm3s": {"timestamp_osm_base": "2026-10-22T18:00:00Z"}, "elements": [)";
    for (std::size_t i = 0; i < ways.size(); ++i) data += (i == 0 ? "" : ",\n") + ways[i];
    data += "]}";
    static const atlas::load::RideProfiles rides{};
    atlas::load::WindowPlace place = atlas::load::place_of(k);
    place.park = &rides;
    const auto built = atlas::load::build_window(std::as_bytes(std::span(data.data(), data.size())), k, place);
    ATLAS_REQUIRE_OR_RETURN(WindowItems{}, built.has_value(), built.error().what);
    auto pack = tl::Pack::open(std::make_unique<tl::MemorySource>(built->pack));
    ATLAS_REQUIRE_OR_RETURN(WindowItems{}, pack.has_value(), tl::describe(pack.error()));
    const tl::RenderHead* head = pack->head();
    ATLAS_REQUIRE_OR_RETURN(WindowItems{},
                            head != nullptr && pack->style() != nullptr && !pack->chunks().chunks().empty());
    tl::Zstd zstd;
    tl::TileDecoder decoder;
    atlas::Arena arena(8U << 20U, atlas::Growth::grows, "item bounds test, a window's tile");
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    const auto tile = pack->decode(pack->chunks().chunks()[0], zstd, decoder, arena, raw, scratch);
    ATLAS_REQUIRE_OR_RETURN(WindowItems{}, tile.has_value(), tl::describe(tile.error()));
    const gm::P2 origin{.x = head->frame.x(tile->header.west), .z = head->frame.z(tile->header.south)};
    return {.items = gm::build_region_items({.tile = &*tile, .head = head, .kind = 7}),
            .ground = gm::build_ground(*tile, *head, *pack->style(), 0, origin)};
}

} // namespace

TEST_CASE("items: a tile's coaster tracks take at most most_tile_coaster_pieces pieces, the tracks past it none") {
    // three tracks zigzagging across the tile, each some two fifths of the most, then a short one: two fit, and from
    // the first that does not, every track still to come has none, the short one too; the park's shadows follow them
    const auto segments = static_cast<std::size_t>(
        std::ceil(0.4 * gm::most_tile_coaster_pieces / std::floor(tooth() / gm::coaster_step)));
    constexpr std::string_view track = R"("roller_coaster": "track")";
    std::vector<std::string> ways;
    ways.reserve(4);
    for (std::int64_t r = 0; r < 3; ++r)
        ways.push_back(way(501 + r, track, zigzag(segments, 0.00005 * static_cast<double>(r))));
    ways.push_back(way(504, track, last_cell(0.0003)));
    const WindowItems t = window_items(ways);
    const gm::TileRegionItems& g = t.items;
    std::uint64_t pieces = 0;
    for (const gm::CoasterTrackSpan& s : g.tracks) pieces += s.count;
    const auto made =
        static_cast<std::uint64_t>(std::ranges::count(g.items, gm::RegionItemKind::coaster, &gm::RegionItem::kind));
    MESSAGE(std::format("{} segments a zigzag of {:.0f} m teeth: {} pieces on {} tracks of at most {}, {} left out",
                        segments, tooth(), pieces, g.tracks.size(), gm::most_tile_coaster_pieces, g.coasters_cut));
    CHECK(pieces == made);
    CHECK(pieces <= gm::most_tile_coaster_pieces);
    CHECK(g.tracks.size() == 2);
    CHECK(g.coasters_cut == 2);
    for (const gm::CoasterTrackSpan& s : g.tracks) CHECK(s.count > gm::most_tile_coaster_pieces / 3);
    // the park's shadows: the same two tracks, a polyline of their pieces' ends each
    ATLAS_REQUIRE(t.ground.tracks.size() == 2);
    for (std::size_t i = 0; i < 2; ++i)
        CHECK(t.ground.polylines[t.ground.tracks[i].polyline].count == g.tracks[i].count + 1);
}

TEST_CASE("items: a tile's conveyors take at most most_tile_conveyor_gaps gaps, the conveyors past it none") {
    // three conveyors zigzagging across the tile (a gap every 22 m of each segment), each some two fifths of the most,
    // then a short one
    const auto segments =
        static_cast<std::size_t>(std::ceil(0.4 * gm::most_tile_conveyor_gaps / std::floor(tooth() / 22.0)));
    constexpr std::string_view conveyor = R"("man_made": "goods_conveyor")";
    std::vector<std::string> ways;
    ways.reserve(4);
    for (std::int64_t r = 0; r < 3; ++r)
        ways.push_back(way(601 + r, conveyor, zigzag(segments, 0.00005 * static_cast<double>(r))));
    ways.push_back(way(604, conveyor, last_cell(0.0005)));
    const gm::TileRegionItems g = window_items(ways).items;
    std::uint64_t gaps = 0;
    std::vector<std::int64_t> kept;
    for (const gm::RegionItem& it : g.items) {
        if (it.kind != gm::RegionItemKind::conveyor) continue;
        gaps += it.gaps;
        CHECK(it.gaps == gm::conveyor_gaps(atlas::pymath::dist(std::array<double, 2>{it.x, it.z},
                                                               std::array<double, 2>{it.bx, it.bz})));
        if (kept.empty() || kept.back() != it.id) kept.push_back(it.id);
    }
    MESSAGE(std::format("{} segments a zigzag: {} gaps on {} conveyors of at most {}, {} left out", segments, gaps,
                        kept.size(), gm::most_tile_conveyor_gaps, g.conveyors_cut));
    CHECK(gaps <= gm::most_tile_conveyor_gaps);
    CHECK(kept.size() == 2);
    CHECK(g.conveyors_cut == 2);
    CHECK(std::ranges::find(kept, 604) == kept.end());
}
