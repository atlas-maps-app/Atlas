// The ground's things made a step at a time along a tile's lines, whose lengths only the tile's coordinates bound
// (railcap.md's survey; loopbounds' items 2, 3 and 7): a sett road's lines every 0.6 m, a big road's lane dashes and a
// runway's centre dashes, a lit road's streaks' points every 13 to 19 m. Each feature's are counted before any is made;
// a tile takes at most most_tile_sett_lines, most_tile_dashes and most_tile_lit_points, and from the first feature
// whose would pass, the features still to come have none (GroundTile::cut). Built as the phone builds a window from
// Overpass's ways (load::build_window), each case's zigzags sized from the bound, so it holds whatever the bound is.
#include "base/arena.hpp"
#include "base/pymath/PyMath.hpp"
#include "geometry/Ground.hpp"
#include "geometry/Ribbons.hpp"
#include "load/Window.hpp"
#include "tests/base/require.hpp"
#include "tiles/Container.hpp"
#include "tiles/Grid.hpp"
#include "tiles/Payload.hpp"
#include "tiles/Source.hpp"
#include "tiles/layers/Lines.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace geo = atlas::geometry;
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

/// A short way east, `degrees` long, in the tile's south-east cell: the last of its cells (counted row by row from the
/// north-west), so after every zigzag in the tile's order, its features being in their cells' order.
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

/// A road or a line of the tile, in its layer's order: its way and its points (frame metres).
struct Row {
    std::int64_t id = 0;
    std::vector<geo::P2> pts;
};

/// The ground of the window's tile built from `ways`, and its road layer's and line layer's rows in their order.
struct WindowGround {
    geo::GroundTile g;
    std::vector<Row> roads;
    std::vector<Row> lines;
};

[[nodiscard]] WindowGround window_ground(const std::vector<std::string>& ways) {
    const tl::TileKey k = westerkerk_tile();
    std::string data = R"({"version": 0.6, "osm3s": {"timestamp_osm_base": "2026-10-22T18:00:00Z"}, "elements": [)";
    for (std::size_t i = 0; i < ways.size(); ++i) data += (i == 0 ? "" : ",\n") + ways[i];
    data += "]}";
    const auto built =
        atlas::load::build_window(std::as_bytes(std::span(data.data(), data.size())), k, atlas::load::place_of(k));
    ATLAS_REQUIRE_OR_RETURN(WindowGround{}, built.has_value(), built.error().what);
    auto pack = tl::Pack::open(std::make_unique<tl::MemorySource>(built->pack));
    ATLAS_REQUIRE_OR_RETURN(WindowGround{}, pack.has_value(), tl::describe(pack.error()));
    const tl::RenderHead* head = pack->head();
    ATLAS_REQUIRE_OR_RETURN(WindowGround{},
                            head != nullptr && pack->style() != nullptr && !pack->chunks().chunks().empty());
    tl::Zstd zstd;
    tl::TileDecoder decoder;
    atlas::Arena arena(8U << 20U, atlas::Growth::grows, "ground steps test, a window's tile");
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    const auto tile = pack->decode(pack->chunks().chunks()[0], zstd, decoder, arena, raw, scratch);
    ATLAS_REQUIRE_OR_RETURN(WindowGround{}, tile.has_value(), tl::describe(tile.error()));
    WindowGround out;
    const geo::P2 origin{.x = head->frame.x(tile->header.west), .z = head->frame.z(tile->header.south)};
    out.g = geo::build_ground(*tile, *head, *pack->style(), 0, origin);
    const auto rows = [&](tl::LayerId id, std::uint8_t id_slot, std::uint8_t line_slot, std::vector<Row>& to) {
        const tl::Layer* l = tile->layer(id);
        if (l == nullptr) return;
        for (std::uint32_t i = 0; i < l->count; ++i) {
            const tl::RingView r = l->ring(line_slot, i);
            Row row{.id = l->integer(id_slot, i)};
            for (std::size_t p = 0; p < r.size(); ++p)
                row.pts.push_back({head->frame.x(r.lon[p]), head->frame.z(r.lat[p])});
            to.push_back(std::move(row));
        }
    };
    rows(tl::LayerId::road, tl::road::id, tl::road::line, out.roads);
    rows(tl::LayerId::line, tl::line::id, tl::line::line, out.lines);
    return out;
}

/// The turns of a constant step along each segment of `pts` from `from`, as the loops walk them.
[[nodiscard]] std::uint64_t turns_along(std::span<const geo::P2> pts, double from, double step) {
    std::uint64_t n = 0;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        const double lg = atlas::pymath::dist(std::array<double, 2>{pts[i].x, pts[i].z},
                                              std::array<double, 2>{pts[i + 1].x, pts[i + 1].z});
        n += geo::turns_upto(from, lg, step, UINT32_MAX, [step](double k) { return k + step; });
    }
    return n;
}

/// The rows of `ids` (in the layer's order) that are among `all`.
[[nodiscard]] std::vector<Row> of(const std::vector<Row>& all, std::int64_t first, std::int64_t last) {
    std::vector<Row> out;
    for (const Row& r : all) {
        if (r.id >= first && r.id <= last) out.push_back(r);
    }
    return out;
}

} // namespace

TEST_CASE("ground: a tile's sett roads take at most most_tile_sett_lines lines, the roads past it without theirs") {
    // three sett roads zigzagging across the tile, each some two fifths of the most, and a short one after them: two
    // fit, and from the first that does not, every sett road still to come has none, the short one too
    const auto segments =
        static_cast<std::size_t>(std::ceil(0.4 * geo::most_tile_sett_lines / std::ceil(tooth() / geo::setts_step)));
    constexpr std::string_view sett = R"("highway": "residential", "surface": "sett")";
    std::vector<std::string> ways;
    ways.reserve(4);
    for (std::int64_t r = 0; r < 3; ++r)
        ways.push_back(way(101 + r, sett, zigzag(segments, 0.00002 * static_cast<double>(r))));
    ways.push_back(way(104, sett, last_cell(0.0003)));
    const WindowGround t = window_ground(ways);
    const std::vector<Row> roads = of(t.roads, 101, 104);
    ATLAS_REQUIRE(roads.size() == 4);
    std::vector<std::uint64_t> kept;
    for (const geo::Stroke& s : t.g.strokes) {
        if (s.kind == geo::StrokeKind::setts) kept.push_back(t.g.polylines[s.first].count / 2);
    }
    std::uint64_t lines = 0;
    for (const std::uint64_t n : kept) lines += n;
    MESSAGE(std::format("{} segments a zigzag of {:.0f} m teeth: {} sett lines of at most {}, {} roads left out",
                        segments, tooth(), lines, geo::most_tile_sett_lines, t.g.cut.setts));
    CHECK(lines <= geo::most_tile_sett_lines);
    // the roads in the tile's order: each kept one has its lines as the loop walks them; the first left out would have
    // passed the most; every one after it is left out too
    ATLAS_REQUIRE(kept.size() < roads.size());
    CHECK(t.g.cut.setts == roads.size() - kept.size());
    for (std::size_t i = 0; i < kept.size(); ++i) CHECK(kept[i] == turns_along(roads[i].pts, 0.0, geo::setts_step));
    CHECK(lines + turns_along(roads[kept.size()].pts, 0.0, geo::setts_step) > geo::most_tile_sett_lines);
    CHECK(kept.size() == 2);
    CHECK(roads.back().id == 104); // left out though it would fit: it comes after the first left out
}

TEST_CASE("ground: a tile's lane lines take at most most_tile_dashes dashes, the big roads past it without theirs") {
    // four lanes (three lane lines, a dash every 12 m of each), three big roads zigzagging across the tile, each some
    // two fifths of the most, then a short one
    const auto segments =
        static_cast<std::size_t>(std::ceil(0.4 * geo::most_tile_dashes / (3.0 * std::ceil(tooth() / 12.0))));
    constexpr std::string_view big = R"("highway": "primary", "lanes": "4")";
    std::vector<std::string> ways;
    ways.reserve(4);
    for (std::int64_t r = 0; r < 3; ++r)
        ways.push_back(way(201 + r, big, zigzag(segments, 0.0002 * static_cast<double>(r))));
    ways.push_back(way(204, big, last_cell(0.001)));
    const WindowGround t = window_ground(ways);
    const std::vector<Row> roads = of(t.lines, 201, 204);
    ATLAS_REQUIRE(roads.size() == 4);
    // the renders' lane lines (the app's map's mitred copies apart: they take only the room left beside these)
    std::vector<std::uint64_t> kept;
    std::vector<geo::Shown> shown;
    std::size_t copies = 0;
    std::uint64_t copied = 0;
    for (const geo::Stroke& s : t.g.strokes) {
        if (s.kind != geo::StrokeKind::lanes) continue;
        if (s.shown == geo::Shown::app) {
            ++copies;
            copied += s.count;
            continue;
        }
        kept.push_back(s.count);
        shown.push_back(s.shown);
    }
    std::uint64_t dashes = 0;
    for (const std::uint64_t n : kept) dashes += n;
    MESSAGE(
        std::format("{} segments a zigzag: {} lane dashes of at most {}, {} dashed lines left out, {} mitred copies",
                    segments, dashes, geo::most_tile_dashes, t.g.cut.dashed, copies));
    CHECK(dashes <= geo::most_tile_dashes);
    ATLAS_REQUIRE(kept.size() < roads.size());
    CHECK(t.g.cut.dashed == roads.size() - kept.size());
    CHECK(kept.size() == 2);
    CHECK(dashes + kept.front() > geo::most_tile_dashes);
    CHECK(roads.back().id == 204);
    // the zigzag's lane lines bend, so the app's map's copy lies apart: the first road's fits beside the renders'
    // lines, the second's would pass the tile's bound, so the app's map draws that road's renders' lines (Shown::both)
    CHECK(copies == 1);
    ATLAS_REQUIRE(shown.size() == 2);
    CHECK(shown[0] == geo::Shown::renders);
    CHECK(shown[1] == geo::Shown::both);
    // so the tile holds more dashes than the bound with that copy, each of the two within it: at most twice
    CHECK(copied <= geo::most_tile_dashes);
    CHECK(dashes + copied > geo::most_tile_dashes);
}

TEST_CASE("ground: a tile's runways' centre lines share most_tile_dashes, a runway past it without its centre line") {
    // runways zigzagging (a dash every 50 m): enough for three of them to pass the most, then a short one
    const auto segments = static_cast<std::size_t>(std::ceil(0.4 * geo::most_tile_dashes / std::ceil(tooth() / 50.0)));
    constexpr std::string_view runway = R"("aeroway": "runway", "width": "45")";
    std::vector<std::string> ways;
    ways.reserve(4);
    for (std::int64_t r = 0; r < 3; ++r)
        ways.push_back(way(301 + r, runway, zigzag(segments, 0.0005 * static_cast<double>(r))));
    ways.push_back(way(304, runway, last_cell(0.002)));
    const WindowGround t = window_ground(ways);
    ATLAS_REQUIRE(of(t.lines, 301, 304).size() == 4);
    std::size_t centres = 0;
    std::uint64_t dashes = 0;
    for (const geo::Stroke& s : t.g.strokes) {
        if (s.kind != geo::StrokeKind::centre) continue;
        ++centres;
        dashes += s.count;
    }
    MESSAGE(std::format("{} runways' centre lines, {} dashes of at most {}, {} left out", centres, dashes,
                        geo::most_tile_dashes, t.g.cut.dashed));
    CHECK(dashes <= geo::most_tile_dashes);
    CHECK(centres == 2);
    CHECK(t.g.cut.dashed == 2);
}

TEST_CASE(
    "ground: a tile's lit roads take at most most_tile_lit_points streak points, the roads past it without theirs") {
    // a point every 13 to 19 m from 4 m on: three lit roads zigzagging, each some two fifths of the most at the
    // shortest step, then a short one
    const auto segments =
        static_cast<std::size_t>(std::ceil(0.4 * geo::most_tile_lit_points / std::ceil(tooth() / 16.0)));
    constexpr std::string_view lit = R"("highway": "residential", "lit": "yes")";
    std::vector<std::string> ways;
    ways.reserve(4);
    for (std::int64_t r = 0; r < 3; ++r)
        ways.push_back(way(401 + r, lit, zigzag(segments, 0.00002 * static_cast<double>(r))));
    ways.push_back(way(404, lit, last_cell(0.0003)));
    const WindowGround t = window_ground(ways);
    ATLAS_REQUIRE(of(t.roads, 401, 404).size() == 4);
    ATLAS_REQUIRE(t.g.lit_roads.size() == 4);
    std::uint64_t points = 0;
    std::size_t with = 0;
    for (const geo::LitRoad& r : t.g.lit_roads) {
        points += r.count;
        if (r.count > 0) ++with;
    }
    MESSAGE(std::format("{} streak points of at most {} on {} lit roads, {} left out", points,
                        geo::most_tile_lit_points, with, t.g.cut.streaks));
    CHECK(points <= geo::most_tile_lit_points);
    CHECK(points == t.g.lit_points.size());
    // in the tile's order: the roads before the first left out have their points, every one from it none (their
    // centrelines stay, whole)
    std::size_t first_cut = t.g.lit_roads.size();
    for (std::size_t i = 0; i < t.g.lit_roads.size(); ++i) {
        if (t.g.lit_roads[i].count == 0 && first_cut == t.g.lit_roads.size()) first_cut = i;
        if (i > first_cut) CHECK(t.g.lit_roads[i].count == 0);
        CHECK(t.g.lit_roads[i].line_count >= 2);
    }
    CHECK(first_cut == 2);
    CHECK(t.g.cut.streaks == 2);
}

TEST_CASE("ground: dash_turns and turns_upto count a walk to at most the most plus one, never walking a line no tile "
          "could walk") {
    // dash_turns: the walk's turns, at most `most` + 1, without walking a line far longer than the most
    const std::vector<geo::P2> line{{0.0, 0.0}, {1e8, 0.0}};
    CHECK(geo::dash_turns(line, 3.0, 9.0, 1000) == 1001);
    CHECK(geo::dash_turns(line, 1e-12, 0.0, 1000) == 1001);
    const std::vector<geo::P2> short_line{{0.0, 0.0}, {120.0, 0.0}};
    CHECK(geo::dash_turns(short_line, 3.0, 9.0, 1000) == 10);
    std::vector<geo::Dash> made;
    geo::dashes(short_line, 3.0, 9.0, made);
    CHECK(made.size() == 10);
    // a step that no longer moves k (a far start): at most + 1, never an endless walk
    CHECK(geo::turns_upto(1e17, 1e17 + 1e3, 1e-3, 50, [](double k) { return k + 1e-3; }) == 51);
}
