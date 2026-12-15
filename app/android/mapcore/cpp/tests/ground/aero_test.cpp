// draw_over's runways, taxiways, stands and park edges in the ground's stage T (geometry/Ground.cpp; render/regions.py
// draw_over): a window's runway as its pavement, its centre line's dashes and its ends' threshold bars, its taxiways'
// pavements and lines, a stand's lead-in line and a national park's dashed edge, each in the over group's order; and
// the line stage's dashes (shaders/ground/lines.slangh's in_dash), their pattern on the ground (G2): a point's place in
// it the segment's start's and on by the ground's metres to it, their share from the screen's by the ends' depths.
#include "base/arena.hpp"
#include "base/pymath/PyMath.hpp"
#include "geometry/Ground.hpp"
#include "load/Window.hpp"
#include "tests/base/require.hpp"
#include "tests/ground/big_roads.hpp"
#include "tests/tiles/support.hpp"
#include "tiles/Container.hpp"
#include "tiles/Grid.hpp"
#include "twin/ground/LineShader.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <string>
#include <vector>

namespace geo = atlas::geometry;
namespace tl = atlas::tiles;

namespace {

/// A window about the Westerkerk with an airfield's ways: a runway (18/36, 45 m), a taxiway and a taxilane beside it, a
/// stand's lead-in line and a national park's edge around them; its pack written to the tests' scratch folder.
[[nodiscard]] std::string airfield_window() {
    const tl::TileKey k = tl::tile_of(14, 523'746'000, 48'840'000);
    const std::string data = R"({"version": 0.6, "osm3s": {"timestamp_osm_base": "2026-10-22T18:00:00Z"}, "elements": [
{"type": "way", "id": 30, "tags": {"aeroway": "runway", "ref": "18/36", "width": "45"}, "geometry": [
  {"lat": 52.3750, "lon": 4.8840}, {"lat": 52.3720, "lon": 4.8840}]},
{"type": "way", "id": 31, "tags": {"aeroway": "taxiway"}, "geometry": [
  {"lat": 52.3749, "lon": 4.8848}, {"lat": 52.3734, "lon": 4.8849}, {"lat": 52.3721, "lon": 4.8848}]},
{"type": "way", "id": 32, "tags": {"aeroway": "taxilane"}, "geometry": [
  {"lat": 52.3735, "lon": 4.8849}, {"lat": 52.3735, "lon": 4.8856}]},
{"type": "way", "id": 33, "tags": {"aeroway": "parking_position"}, "geometry": [
  {"lat": 52.3736, "lon": 4.8856}, {"lat": 52.3738, "lon": 4.8859}]},
{"type": "way", "id": 34, "tags": {"boundary": "national_park", "name": "Westerpark"}, "geometry": [
  {"lat": 52.3712, "lon": 4.8830}, {"lat": 52.3712, "lon": 4.8866}, {"lat": 52.3752, "lon": 4.8866},
  {"lat": 52.3752, "lon": 4.8830}, {"lat": 52.3712, "lon": 4.8830}]}
]})";
    const auto built =
        atlas::load::build_window(std::as_bytes(std::span(data.data(), data.size())), k, atlas::load::place_of(k));
    ATLAS_REQUIRE_OR_RETURN(std::string(), built.has_value(), built.error().what);
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "aero-window";
    std::filesystem::create_directories(folder);
    const std::filesystem::path file = folder / "window.atlas";
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(built->pack.data()), // NOLINT: the pack's bytes as chars
              static_cast<std::streamsize>(built->pack.size()));
    return file.string();
}

[[nodiscard]] std::size_t count_of(const geo::GroundTile& g, geo::FillKind kind) {
    return static_cast<std::size_t>(std::ranges::count(g.fills, kind, &geo::Fill::kind));
}

[[nodiscard]] std::vector<const geo::Stroke*> strokes_of(const geo::GroundTile& g, geo::StrokeKind kind) {
    std::vector<const geo::Stroke*> out;
    for (const geo::Stroke& s : g.strokes) {
        if (s.kind == kind) out.push_back(&s);
    }
    return out;
}

} // namespace

TEST_CASE("ground: a window's runway, taxiways, stand and park edge build as draw_over draws them") {
    const std::string path = airfield_window();
    ATLAS_REQUIRE(!path.empty());
    auto pack = atlas::test::open_pack(path);
    ATLAS_REQUIRE(pack.has_value(), tl::describe(pack.error()));
    const tl::RenderHead& head = *pack->head();
    ATLAS_REQUIRE(pack->style() != nullptr);
    tl::Zstd zstd;
    tl::TileDecoder decoder;
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    atlas::Arena arena(4U << 20U, atlas::Growth::grows, "aero test");
    const auto chunks = pack->chunks().level(head.levels.front());
    ATLAS_REQUIRE(!chunks.empty());
    auto tile = pack->decode(chunks.front(), zstd, decoder, arena, raw, scratch);
    ATLAS_REQUIRE(tile.has_value(), tl::describe(tile.error()));
    const geo::P2 origin{.x = head.frame.x(tile->header.west), .z = head.frame.z(tile->header.south)};
    const geo::GroundTile g = geo::build_ground(*tile, head, *pack->style(), 0, origin);
    constexpr std::uint16_t aero = geo::group::over + 2;
    // the runway: its pavement, and at each end 16 bars with it, the end's at its own slot
    REQUIRE(count_of(g, geo::FillKind::runway) == 1);
    const auto runway = static_cast<std::uint32_t>(std::ranges::find(g.fills, geo::FillKind::runway, &geo::Fill::kind) -
                                                   g.fills.begin());
    const geo::Fill& pavement = g.fills[runway];
    CHECK(pavement.group == aero);
    CHECK(pavement.sub == geo::aero_sub::pavement);
    CHECK(pavement.y == 0.07);
    CHECK(pavement.line_count == 2);
    CHECK(count_of(g, geo::FillKind::bars) == 32);
    std::size_t first_end = 0;
    for (const geo::Fill& f : g.fills) {
        if (f.kind != geo::FillKind::bars) continue;
        CHECK(f.with == runway);
        CHECK(f.order == pavement.order);
        CHECK(f.count == 4);
        CHECK(f.margin == 200);
        CHECK(f.y == 0.09);
        CHECK((f.sub == geo::aero_sub::bars || f.sub == geo::aero_sub::bars + 2));
        first_end += f.sub == geo::aero_sub::bars ? 1U : 0U;
    }
    CHECK(first_end == 16);
    // its centre line: dashes 30 on 20 off along its 332 m, with its pavement
    const auto centre = strokes_of(g, geo::StrokeKind::centre);
    REQUIRE(centre.size() == 1);
    CHECK(centre[0]->fill == runway);
    CHECK(centre[0]->sub == geo::aero_sub::centre);
    CHECK(centre[0]->count == 7);
    CHECK(centre[0]->width.metres == 0.9);
    for (std::uint32_t p = centre[0]->first; p < centre[0]->first + centre[0]->count; ++p) {
        CHECK(g.polylines[p].count == 2);
        CHECK(g.polylines[p].y == 0.09);
    }
    REQUIRE(g.runways.size() == 1);
    CHECK(g.runways[0].ref == "18/36");
    CHECK(g.runways[0].pavement == runway);
    // the taxiway (23 m) and the taxilane (15 m): their pavements and their lines, the lines without their pavements
    CHECK(count_of(g, geo::FillKind::taxiway) == 2);
    const auto taxi = strokes_of(g, geo::StrokeKind::taxi);
    REQUIRE(taxi.size() == 2);
    for (const geo::Stroke* s : taxi) {
        CHECK(!s->fill);
        CHECK(s->width.metres == 0.3);
        CHECK(s->sub == geo::aero_sub::centre);
        CHECK(s->order < pavement.order); // ORDER: taxiways before runways
    }
    // the stand's lead-in: px(0.25) at its first point, after the runways
    const auto lead = strokes_of(g, geo::StrokeKind::lead_in);
    REQUIRE(lead.size() == 1);
    CHECK(lead[0]->width.metres == 0.25);
    CHECK(lead[0]->order > pavement.order);
    CHECK(lead[0]->width.at.x == g.points[lead[0]->line].x);
    CHECK(lead[0]->width.at.z == g.points[lead[0]->line].z);
    // the park's edge: 2.2 wide, dashed 7 on 5 off at .85, no radius cut
    const auto park = strokes_of(g, geo::StrokeKind::park);
    REQUIRE(park.size() == 1);
    CHECK(park[0]->group == geo::group::over + 5);
    CHECK(park[0]->width.css == 2.2);
    CHECK(park[0]->dash == std::array<double, 2>{7.0, 5.0});
    CHECK(park[0]->opacity == 0.85);
    CHECK(park[0]->line_count == 0);
    CHECK(g.polylines[park[0]->first].y == 0.15);
    CHECK(g.polylines[park[0]->first].count >= 4);
}

TEST_CASE("ground: a dashed line's samples lie in its dashes, each segment from its start's place in the pattern") {
    namespace sh = atlas::shaders;
    // a segment 40 px long along x, two neighbours bending away, 40 m on the ground with both ends as deep (a metre a
    // px along it); dashes of 7 in 12
    const sh::Seg g = sh::seg_make({0.0F, 0.0F}, {40.0F, 0.0F}, {-10.0F, -10.0F}, {50.0F, 10.0F},
                                   sh::LINE_HAS_PREV | sh::LINE_HAS_NEXT, 1.1F, sh::LINE_DASH);
    const sh::float2 flat{40.0F, 1.0F};
    const sh::float4 from_start{0.0F, 7.0F, 12.0F, 1.0F};
    CHECK(sh::in_dash(g, from_start, flat, {3.0F, 0.5F}));
    CHECK(!sh::in_dash(g, from_start, flat, {8.0F, -0.5F}));
    CHECK(sh::in_dash(g, from_start, flat, {13.0F, 0.0F}));
    CHECK(!sh::in_dash(g, from_start, flat, {35.5F, 0.0F}));
    // the segment starting 6 m into the pattern: its first metre in the dash, its second in the gap
    const sh::float4 into{6.0F, 7.0F, 12.0F, 1.0F};
    CHECK(sh::in_dash(g, into, flat, {0.5F, 0.0F}));
    CHECK(!sh::in_dash(g, into, flat, {1.5F, 0.0F}));
    // the join's wedge beyond its end takes the end's place: 40 + 6 = 46, 10 into its period, in the gap
    CHECK(!sh::in_dash(g, into, flat, {40.5F, 0.8F}));
    CHECK(sh::in_dash(g, from_start, flat, {40.5F, 0.8F})); // 40 = 4 into its period
    // a solid run is never cut
    CHECK(sh::in_dash(g, {0.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 0.0F}, {8.0F, 0.0F}));
}

TEST_CASE("ground: a dashed line going away keeps its dashes where the ground has them, not where the screen's px do") {
    namespace sh = atlas::shaders;
    // a segment 40 px long along x whose start lies 10 m deep and its end 30 m (their ratio 1/3), 30 m on the ground;
    // dashes of 7 m in 12 from its start. The ground's metres 3, 15 and 27 (each 3 into its period) lie at 10, 30 and
    // 38.57 px, in dashes; 9 and 21 (9 into it) at 22.5 and 35 px, in gaps. Measured along the screen, 10 and 30 px
    // would lie in gaps and 35 in a dash.
    const sh::Seg g = sh::seg_make({0.0F, 0.0F}, {40.0F, 0.0F}, {-10.0F, -10.0F}, {50.0F, 10.0F},
                                   sh::LINE_HAS_PREV | sh::LINE_HAS_NEXT, 1.1F, sh::LINE_DASH);
    const sh::float4 dash{0.0F, 7.0F, 12.0F, 1.0F};
    const sh::float2 away{30.0F, 1.0F / 3.0F};
    CHECK(sh::in_dash(g, dash, away, {10.0F, 0.0F}));
    CHECK(!sh::in_dash(g, dash, away, {22.5F, 0.0F}));
    CHECK(sh::in_dash(g, dash, away, {30.0F, 0.0F}));
    CHECK(!sh::in_dash(g, dash, away, {35.0F, 0.0F}));
    CHECK(sh::in_dash(g, dash, away, {38.57F, 0.0F}));
    // coming nearer, its start 30 m deep and its end 10 m: the ground's metres 3 and 9 from its start lie at 1.43 and
    // 5 px, the first in a dash, the second in a gap (along the screen both in the dash)
    const sh::float2 coming{30.0F, 3.0F};
    CHECK(sh::in_dash(g, dash, coming, {1.43F, 0.0F}));
    CHECK(!sh::in_dash(g, dash, coming, {5.0F, 0.0F}));
}

TEST_CASE("ground: the ground's share of a segment undoes the screen's, a perspective's by its ends' depths") {
    namespace sh = atlas::shaders;
    // a segment from 10 m deep to 30 m: the ground's share t lies at the screen's t · 30 / ((1 − t) · 10 + t · 30)
    for (const float t : {0.0F, 0.1F, 0.25F, 0.5F, 0.75F, 0.9F, 1.0F}) {
        const float s = t * 30.0F / (((1.0F - t) * 10.0F) + (t * 30.0F));
        CHECK(sh::ground_share(s, 10.0F, 30.0F) == doctest::Approx(t).epsilon(1e-5));
        // as dash_place takes it, the ends' ratio over 1
        CHECK(sh::ground_share(s, 10.0F / 30.0F, 1.0F) == doctest::Approx(t).epsilon(1e-5));
        // coming nearer, from 30 m to 10 m
        const float nearer = t * 10.0F / (((1.0F - t) * 30.0F) + (t * 10.0F));
        CHECK(sh::ground_share(nearer, 30.0F, 10.0F) == doctest::Approx(t).epsilon(1e-5));
    }
    // ends as deep: the screen's share
    CHECK(sh::ground_share(0.3F, 20.0F, 20.0F) == doctest::Approx(0.3F));
}

TEST_CASE("ground: a dashed line's pattern fades to its mean where a period spans 4 to 2 CSS px, the mean below") {
    namespace sh = atlas::shaders;
    // 2 device px a CSS px. Flat, a segment 40 px long: over 10 m a period of 12 m spans 24 CSS px and over 40 m 6 (the
    // pattern alone both), over 80 m 3 (half of it), over 120 m 2 (the mean alone)
    const sh::Seg g = sh::seg_make({0.0F, 0.0F}, {40.0F, 0.0F}, {-10.0F, -10.0F}, {50.0F, 10.0F},
                                   sh::LINE_HAS_PREV | sh::LINE_HAS_NEXT, 1.1F, sh::LINE_DASH);
    const sh::float4 dash{0.0F, 7.0F, 12.0F, 1.0F};
    CHECK(sh::dash_pattern(g, dash, {10.0F, 1.0F}, {20.0F, 0.0F}, 2.0F) == 1.0F);
    CHECK(sh::dash_pattern(g, dash, {40.0F, 1.0F}, {20.0F, 0.0F}, 2.0F) == 1.0F);
    CHECK(sh::dash_pattern(g, dash, {80.0F, 1.0F}, {20.0F, 0.0F}, 2.0F) == doctest::Approx(0.5F));
    CHECK(sh::dash_pattern(g, dash, {120.0F, 1.0F}, {20.0F, 0.0F}, 2.0F) == 0.0F);
    // going away over 40 m, its end three times as deep: the ground's metres a px grow along it as the square of the
    // depth (at its start 0.67 m a CSS px, a period of 18 CSS px; at its end 6 m, 2: the mean alone); at the screen's
    // s = 0.5 (d = 2/3) 8 CSS px, the pattern alone; at s = 0.9 (d = 0.4) 2.88, 0.44 of it
    const sh::float2 away{40.0F, 1.0F / 3.0F};
    CHECK(sh::dash_pattern(g, dash, away, {0.0F, 0.0F}, 2.0F) == 1.0F);
    CHECK(sh::dash_pattern(g, dash, away, {20.0F, 0.0F}, 2.0F) == 1.0F);
    CHECK(sh::dash_pattern(g, dash, away, {36.0F, 0.0F}, 2.0F) == doctest::Approx(0.44F).epsilon(0.01));
    CHECK(sh::dash_pattern(g, dash, away, {40.0F, 0.0F}, 2.0F) == doctest::Approx(0.0F));
    // a solid run, and a segment of no metres, as they are
    CHECK(sh::dash_pattern(g, {0.0F, 0.0F, 0.0F, 0.0F}, {120.0F, 1.0F}, {20.0F, 0.0F}, 2.0F) == 1.0F);
    CHECK(sh::dash_pattern(g, dash, {0.0F, 1.0F}, {20.0F, 0.0F}, 2.0F) == 1.0F);
}

namespace {

/// A window about the Westerkerk with a big road for each of the cases, each a motorway with one bend (300 m east,
/// then 200 m north), its pack written to the tests' scratch folder.
[[nodiscard]] std::string motorway_window(const std::vector<atlas::test::BigRoadCase>& cases) {
    const tl::TileKey k = tl::tile_of(14, 523'746'000, 48'840'000);
    std::string data = R"({"version": 0.6, "osm3s": {"timestamp_osm_base": "2026-10-22T18:00:00Z"}, "elements": [)";
    for (std::size_t i = 0; i < cases.size(); ++i) {
        const double lat = 52.3640 + (0.0008 * static_cast<double>(i)); // the bend, the middle vertex, in the tile
        data += std::format(R"({}{{"type": "way", "id": {}, "tags": {{"highway": "motorway"{}}}, "geometry": [)"
                            R"({{"lat": {:.4f}, "lon": 4.8800}}, {{"lat": {:.4f}, "lon": 4.8844}}, )"
                            R"({{"lat": {:.4f}, "lon": 4.8844}}]}})",
                            i == 0 ? "" : ",", 40 + i, atlas::test::overpass_tags(cases[i]), lat, lat, lat + 0.0018);
    }
    data += "]}";
    const auto built =
        atlas::load::build_window(std::as_bytes(std::span(data.data(), data.size())), k, atlas::load::place_of(k));
    ATLAS_REQUIRE_OR_RETURN(std::string(), built.has_value(), built.error().what);
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / "motorway-window";
    std::filesystem::create_directories(folder);
    const std::filesystem::path file = folder / "window.atlas";
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(built->pack.data()), // NOLINT: the pack's bytes as chars
              static_cast<std::streamsize>(built->pack.size()));
    return file.string();
}

/// What a big road drew: its lane lines' dashes and its edge lines' distance from its centre line at its first point.
struct BigRoad {
    std::size_t dashes = 0;
    double edge = 0.0;
};

} // namespace

TEST_CASE("ground: a big road's lanes and width that no road has, or that cannot be read, draw as unmapped") {
    const std::vector<atlas::test::BigRoadCase> cases = atlas::test::big_road_cases();
    const std::string path = motorway_window(cases);
    ATLAS_REQUIRE(!path.empty());
    auto pack = atlas::test::open_pack(path);
    ATLAS_REQUIRE(pack.has_value(), tl::describe(pack.error()));
    const tl::RenderHead& head = *pack->head();
    ATLAS_REQUIRE(pack->style() != nullptr);
    tl::Zstd zstd;
    tl::TileDecoder decoder;
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    atlas::Arena arena(4U << 20U, atlas::Growth::grows, "motorway test");
    const auto chunks = pack->chunks().level(head.levels.front());
    ATLAS_REQUIRE(!chunks.empty());
    auto tile = pack->decode(chunks.front(), zstd, decoder, arena, raw, scratch);
    ATLAS_REQUIRE(tile.has_value(), tl::describe(tile.error()));
    const geo::P2 origin{.x = head.frame.x(tile->header.west), .z = head.frame.z(tile->header.south)};
    const geo::GroundTile g = geo::build_ground(*tile, head, *pack->style(), 0, origin);
    std::vector<BigRoad> roads(cases.size());
    std::vector<bool> seen(cases.size(), false);
    for (const geo::Stroke& s : g.strokes) {
        if (s.kind != geo::StrokeKind::lanes && s.kind != geo::StrokeKind::edges) continue;
        const std::uint64_t id = (s.key.element >> 18U) & ((std::uint64_t{1} << 44U) - 1);
        REQUIRE((id >= 40 && id < 40 + cases.size()));
        BigRoad& r = roads.at(id - 40);
        seen.at(id - 40) = true;
        if (s.kind == geo::StrokeKind::edges) {
            const geo::P2 c = g.points[s.line];
            const geo::P2 e = g.points[g.polylines[s.first].first];
            r.edge = atlas::pymath::hypot(e.x - c.x, e.z - c.z);
            continue;
        }
        r.dashes = s.count;
    }
    // each road as wide as drawn, its edge lines 0.5 m in; its lane lines as many as its lanes less one: two lanes'
    // one line lies where the untagged road's does (-w / 2 + 2 + (w - 3) / 2 = 0.5), and a value past a road's or
    // that cannot be read draws as untagged, its work as bounded (before: the abort, 99,999 lane lines 350 km wide, a
    // negative road, a 500,000 km one that dashed without end, a negative width, an infinity's abort)
    const BigRoad& untagged = roads[0];
    CHECK(untagged.dashes > 0);
    for (std::size_t i = 0; i < cases.size(); ++i) {
        const atlas::test::BigRoadCase& c = cases[i];
        INFO("way " << 40 + i << ": " << c.what);
        CHECK(seen[i]);
        CHECK(roads[i].edge == doctest::Approx((c.drawn_width / 2) - 0.5));
        if (c.drawn_lanes <= 1) {
            CHECK(roads[i].dashes == 0);
        } else if (c.drawn_lanes == 2) {
            CHECK(roads[i].dashes == untagged.dashes);
        } else {
            CHECK(roads[i].dashes > static_cast<std::size_t>(c.drawn_lanes - 2) * untagged.dashes);
        }
    }
}
