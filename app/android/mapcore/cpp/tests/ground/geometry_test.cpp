// The ground's stage T (geometry/Ground.hpp, Ribbons.hpp, Water.hpp; plan-vector K9): the port's ribbons, offset lines
// and dashes on hand-made lines, the water's turn and fans, and on the bundled packs (ATLAS_TILES_DIR) every tile's
// ground built and packed: each fill's triangles cover its ring's area (the ribbons' quads and the rings' earcut), the
// water's fans count each piece's winding, every record names its fill, and a dense tile builds within stage T's time.
#include "base/pymath/PyMath.hpp"
#include "geometry/Ground.hpp"
#include "geometry/Ribbons.hpp"
#include "geometry/Water.hpp"
#include "load/Window.hpp"
#include "osm/Overpass.hpp"
#include "sun/Hulls.hpp"
#include "sun/Samples.hpp"
#include "tests/base/require.hpp"
#include "tests/ground/mitre_shader.hpp"
#include "tests/load/query.hpp"
#include "tests/load/westerkerk.hpp"
#include "tests/tiles/support.hpp"
#include "tiles/Container.hpp"
#include "tiles/Grid.hpp"
#include "tiles/Source.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace geo = atlas::geometry;
namespace tl = atlas::tiles;

namespace {

/// Twice the signed area of the triangle (a, b, c).
double area2(const geo::P2& a, const geo::P2& b, const geo::P2& c) {
    return ((b.x - a.x) * (c.z - a.z)) - ((c.x - a.x) * (b.z - a.z));
}

/// The vertices of a packed tile, back in the frame's metres.
std::vector<geo::P2> vertices_of(const geo::GroundGpu& gpu, const geo::GroundTile& g) {
    std::vector<geo::P2> v;
    for (std::uint32_t i = 0; i < gpu.vertices.count; ++i) {
        const auto x = std::bit_cast<float>(gpu.ground[gpu.vertices.first + (3 * i)]);
        const auto z = std::bit_cast<float>(gpu.ground[gpu.vertices.first + (3 * i) + 1]);
        v.push_back({static_cast<double>(x) + g.origin.x, static_cast<double>(z) + g.origin.z});
    }
    return v;
}

/// The vertex stage's swept hull (shaders/ground/ground.slang's shadow_vs) in double: count + 2 corners, the points in
/// order and the two turning points twice (where the edges facing the offset begin and end), each moved by `d` where
/// the edge on its side (before it, after it for a turning point's second corner) faces the offset.
std::vector<geo::P2> swept(std::span<const geo::P2> hull, geo::P2 d) {
    const std::size_t n = hull.size();
    auto facing = [&](std::size_t k) {
        const geo::P2& a = hull[k];
        const geo::P2& b = hull[(k + 1) % n];
        return (((b.z - a.z) * d.x) - ((b.x - a.x) * d.z)) > 0;
    };
    std::size_t t1 = n;
    std::size_t t2 = n;
    bool before = facing(n - 1);
    for (std::size_t k = 0; k < n; ++k) {
        const bool after = facing(k);
        if (after != before) {
            if (t1 == n) {
                t1 = k;
            } else if (t2 == n) {
                t2 = k;
            }
        }
        before = after;
    }
    std::vector<geo::P2> out;
    for (std::size_t j = 0; j < n + 2; ++j) {
        std::size_t i = std::min(j, n - 1);
        bool second = false;
        if (t2 < n) {
            if (j <= t1) {
                i = j;
            } else if (j == t1 + 1) {
                i = t1;
                second = true;
            } else if (j <= t2 + 1) {
                i = j - 1;
            } else if (j == t2 + 2) {
                i = t2;
                second = true;
            } else {
                i = j - 2;
            }
        }
        const geo::P2& q = hull[i];
        out.push_back(facing(second ? i : (i + n - 1) % n) ? geo::P2{.x = q.x + d.x, .z = q.z + d.z} : q);
    }
    return out;
}

/// How far point p lies outside the convex polygon `poly` (0 inside), metres.
double outside(std::span<const geo::P2> poly, const geo::P2& p) {
    double worst = 0;
    const double turn = geo::signed_area(poly) >= 0 ? 1.0 : -1.0;
    const std::size_t n = poly.size();
    for (std::size_t k = 0; k < n; ++k) {
        const geo::P2& a = poly[k];
        const geo::P2& b = poly[(k + 1) % n];
        const double len = atlas::pymath::hypot(b.x - a.x, b.z - a.z);
        if (len == 0) continue;
        // the signed distance to the edge's line, positive outside
        const double side = -turn * (((b.x - a.x) * (p.z - a.z)) - ((p.x - a.x) * (b.z - a.z))) / len;
        worst = std::max(worst, side);
    }
    return worst;
}

} // namespace

TEST_CASE("ground: ribbons, offset lines and dashes are the port's") {
    // a right-angled bend: the middle point moves along its neighbours' averaged normal, by w / 2
    const std::vector<geo::P2> pts{{0, 0}, {10, 0}, {10, 10}};
    std::vector<geo::P2> r;
    geo::ribbon(pts, 4, r);
    REQUIRE(r.size() == 6);
    // ends: the first segment's normal (0, 1)·2 and the last's (-1, 0)·2; the middle: (-10, 10)/|..| · 2
    CHECK(r[0] == geo::P2{0, 2});
    CHECK(r[5] == geo::P2{0, -2});
    CHECK(r[2] == geo::P2{8, 10});
    CHECK(r[3] == geo::P2{12, 10});
    const double k = 2 / std::sqrt(200.0) * 10; // the middle's offset per axis
    CHECK(std::abs(r[1].x - (10 - k)) < 1e-12);
    CHECK(std::abs(r[1].z - k) < 1e-12);
    // offset_line: left positive
    std::vector<geo::P2> o;
    geo::offset_line(pts, 1, o);
    REQUIRE(o.size() == 3);
    CHECK(o[0] == geo::P2{0, 1});
    CHECK(o[2] == geo::P2{9, 10});
    // dashes: 3 on, 9 off, measured along the whole line (the second dash starts 2 m into the second segment)
    std::vector<geo::Dash> d;
    geo::dashes(pts, 3, 9, d);
    REQUIRE(d.size() == 2);
    CHECK(d[0].a == geo::P2{0, 0});
    CHECK(d[0].b == geo::P2{3, 0});
    CHECK(d[1].a == geo::P2{10, 2});
    CHECK(d[1].b == geo::P2{10, 5});
    // a zero-length segment is skipped without advancing the pattern
    const std::vector<geo::P2> dup{{0, 0}, {0, 0}, {13, 0}};
    d.clear();
    geo::dashes(dup, 3, 9, d);
    REQUIRE(d.size() == 2);
    CHECK(d[1].a == geo::P2{12, 0});
    CHECK(d[1].b == geo::P2{13, 0});
    // draw_over's near: every len // 8th point and the last
    std::vector<geo::P2> line;
    line.reserve(17);
    for (int i = 0; i < 17; ++i) line.push_back({.x = static_cast<double>(i) * 100, .z = 0});
    CHECK(geo::near_radius(line, 1600, 0, 10));      // the last point
    CHECK(geo::near_radius(line, 200, 0, 10));       // point 2 (step 2)
    CHECK_FALSE(geo::near_radius(line, 300, 0, 10)); // point 3 is not sampled
    CHECK(geo::signed_area(std::vector<geo::P2>{{0, 0}, {1, 0}, {1, 1}}) == 0.5);
}

namespace {

/// The unit left normal of the segment a → b, the ribbon's (x east, z south: (-dz, dx) over its length).
geo::P2 normal_of(const geo::P2& a, const geo::P2& b) {
    const double l = atlas::pymath::hypot(b.x - a.x, b.z - a.z);
    return {.x = -(b.z - a.z) / l, .z = (b.x - a.x) / l};
}

/// The signed distance of p from the line through a and b, positive on its left normal's side.
double side_of(const geo::P2& p, const geo::P2& a, const geo::P2& b) {
    const geo::P2 n = normal_of(a, b);
    return ((p.x - a.x) * n.x) + ((p.z - a.z) * n.z);
}

double length_of(const geo::P2& a, const geo::P2& b) { return atlas::pymath::hypot(b.x - a.x, b.z - a.z); }

} // namespace

// roadjoins (the user, 2 Dec 2026: "streets the roads and paths have gaps and are not bounded together like smooth or
// more (real) roads and train tracks"): the app's map mitres its lines' bends (geometry/Ribbons.hpp, Bend::mitre)

TEST_CASE("ground: a mitred ribbon is as wide across each segment at a right angle as along it, the renders' 0.71") {
    // 4 m wide: the bend's left point r[1] and its right r[4] lie 4 m apart across either segment; the renders' chord
    // normal lays them 2.83 m apart (cos 45°)
    const std::vector<geo::P2> pts{{0, 0}, {10, 0}, {10, 10}};
    std::vector<geo::P2> chord;
    geo::ribbon(pts, 4, chord);
    std::vector<geo::P2> r;
    geo::ribbon(pts, 4, r, geo::Bend::mitre);
    ATLAS_REQUIRE(r.size() == 6);
    CHECK(side_of(r[1], pts[0], pts[1]) - side_of(r[4], pts[0], pts[1]) == doctest::Approx(4).epsilon(1e-12));
    CHECK(side_of(r[1], pts[1], pts[2]) - side_of(r[4], pts[1], pts[2]) == doctest::Approx(4).epsilon(1e-12));
    // its ends square across their own segments, the renders' to the bit
    CHECK(r[0] == chord[0]);
    CHECK(r[2] == chord[2]);
    CHECK(r[3] == chord[3]);
    CHECK(r[5] == chord[5]);
}

TEST_CASE("ground: a mitred ribbon lays a bend's points on the bisector of its segments, however long they are") {
    // 10 m, then 1 m at a right angle, 1 m wide: both points of the bend on the bisector (-1, 1) / √2, √0.5 out; the
    // renders' chord normal leans them toward the long segment
    const std::vector<geo::P2> pts{{0, 0}, {10, 0}, {10, 1}};
    std::vector<geo::P2> r;
    geo::ribbon(pts, 1, r, geo::Bend::mitre);
    ATLAS_REQUIRE(r.size() == 6);
    for (const geo::P2& q : {r[1], r[4]}) {
        const double dx = q.x - pts[1].x;
        const double dz = q.z - pts[1].z;
        CHECK(std::abs(dx + dz) < 1e-12);
        CHECK(atlas::pymath::hypot(dx, dz) == doctest::Approx(std::sqrt(0.5)).epsilon(1e-12));
    }
    // the left side inside the bend, the right outside
    CHECK(r[1].x < pts[1].x);
    CHECK(r[4].x > pts[1].x);
}

TEST_CASE("ground: a tram's mitred rails 0.72 m either side of a curve keep 1.44 m between them") {
    // a curve of twelve points 12 m in radius, turning 12° to 18° a point: each rail's segment lies 1.44 m from the
    // other rail's, within a centimetre; the renders' chord normals bring them up to 1.8 cm closer
    std::vector<geo::P2> pts{{0, 0}};
    double a = 0;
    for (const double step : {12, 18, 14, 16, 12, 18, 14, 16, 12, 18, 15}) {
        a += step * std::numbers::pi / 180;
        pts.push_back({.x = 12 * atlas::pymath::sin(a), .z = 12 - (12 * atlas::pymath::cos(a))});
    }
    ATLAS_REQUIRE(pts.size() == 12);
    std::vector<geo::P2> left;
    std::vector<geo::P2> right;
    geo::offset_line(pts, 0.72, left, geo::Bend::mitre);
    geo::offset_line(pts, -0.72, right, geo::Bend::mitre);
    ATLAS_REQUIRE(left.size() == 12);
    ATLAS_REQUIRE(right.size() == 12);
    double worst = 0;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        for (const std::size_t k : {i, i + 1}) {
            worst = std::max(worst, std::abs(side_of(left[k], right[i], right[i + 1]) - 1.44));
        }
    }
    CHECK(worst < 0.01);
}

TEST_CASE("ground: a mitred ribbon at a hairpin is held at the limit and never folds past a short segment") {
    const double turn = 170 * std::numbers::pi / 180;
    for (const double second : {10.0, 1.0}) {
        CAPTURE(second);
        // 4 m wide, a turn of 170° (its mitre 11.5 half widths): the outside held at the limit, 4 m from the bend; the
        // inside no farther along a segment than its far end, so past 1 m it stops at 1 / sin(85°)
        const std::vector<geo::P2> pts{
            {0, 0}, {10, 0}, {10 + (second * atlas::pymath::cos(turn)), second * atlas::pymath::sin(turn)}};
        std::vector<geo::P2> r;
        geo::ribbon(pts, 4, r, geo::Bend::mitre);
        ATLAS_REQUIRE(r.size() == 6);
        const geo::P2 b = pts[1];
        // the bend turns toward the left normal (0, 1): its left side is inside, its right outside
        CHECK(length_of(b, r[4]) == doctest::Approx(geo::mitre_limit * 2).epsilon(1e-12));
        CHECK(length_of(b, r[1]) <= (geo::mitre_limit * 2) + 1e-12);
        const double ux = (pts[2].x - b.x) / second;
        const double uz = (pts[2].z - b.z) / second;
        CHECK(((r[1].x - b.x) * ux) + ((r[1].z - b.z) * uz) <= second + 1e-12);
        CHECK(b.x - r[1].x <= 10 + 1e-12);
        // both on one line through the bend, the bisector's
        CHECK(std::abs(((r[1].x - b.x) * (r[4].z - b.z)) - ((r[1].z - b.z) * (r[4].x - b.x))) < 1e-9);
    }
}

TEST_CASE("ground: a mitred line of two points is the renders' to the bit, and a doubled point leaves it finite") {
    const std::vector<geo::P2> two{{1.25, -3.5}, {7.75, 2.125}};
    std::vector<geo::P2> chord;
    std::vector<geo::P2> mitre;
    geo::ribbon(two, 3.3, chord);
    geo::ribbon(two, 3.3, mitre, geo::Bend::mitre);
    CHECK(chord == mitre);
    chord.clear();
    mitre.clear();
    geo::offset_line(two, -0.72, chord);
    geo::offset_line(two, -0.72, mitre, geo::Bend::mitre);
    CHECK(chord == mitre);
    // a point mapped twice (a segment of no length) and a way that turns back on itself
    for (const std::vector<geo::P2>& pts :
         {std::vector<geo::P2>{{0, 0}, {5, 0}, {5, 0}, {5, 5}}, std::vector<geo::P2>{{0, 0}, {5, 0}, {0, 0}}}) {
        mitre.clear();
        geo::ribbon(pts, 2, mitre, geo::Bend::mitre);
        ATLAS_REQUIRE(mitre.size() == 2 * pts.size());
        for (const geo::P2& q : mitre) CHECK((std::isfinite(q.x) && std::isfinite(q.z)));
        mitre.clear();
        geo::offset_line(pts, 0.72, mitre, geo::Bend::mitre);
        for (const geo::P2& q : mitre) CHECK((std::isfinite(q.x) && std::isfinite(q.z)));
    }
}

namespace {

namespace sh = atlas::shaders;

static_assert(sh::VERTEX_FIRST == geo::vertex_first && sh::VERTEX_FILL == geo::vertex_fill &&
              sh::VERTEX_MITRE == geo::vertex_mitre);

/// A ribbon as the app's map draws it: geometry::ribbon(pts, w / 2)'s points (the stored chord ribbon) each moved out
/// as ground.slang's wide_point moves it, `grow` times as far again (least_point's widening where the least width
/// draws a street wider than it is), then mitred as fill_of mitres it (mitre.slangh's places_beside and mitre_of, at
/// the width drawn), or left at the chord place (`mitred` false: today's).
std::vector<geo::P2> drawn_ribbon(std::span<const geo::P2> pts, double w, double grow, bool mitred) {
    std::vector<geo::P2> stored;
    geo::ribbon(pts, w / 2, stored);
    const auto n = static_cast<std::uint32_t>(pts.size());
    const std::uint32_t s = (2 * n) - 1;
    const auto at = [&](std::uint32_t v) {
        const sh::float2 p = {static_cast<float>(stored[v].x), static_cast<float>(stored[v].z)};
        return p;
    };
    const auto centre = [&](std::uint32_t v) { return 0.5F * (at(v) + at(s - v)); };
    std::vector<geo::P2> out;
    for (std::uint32_t v = 0; v < 2 * n; ++v) {
        const sh::float2 q = at(v);
        const sh::float2 m = at(s - v);
        const sh::float2 c = 0.5F * (q + m);
        sh::float2 d = c + (((2.0F * q) - (0.5F * (q + m)) - c) * static_cast<float>(grow));
        if (mitred) {
            const std::uint32_t vl = sh::place_of_vertex(v, s);
            const sh::uint2 beside = sh::places_beside(vl, s, vl == 0);
            const float reach = sh::length(d - c);
            const sh::Mitre mitre =
                sh::mitre_of(centre(beside.x), c, centre(beside.y), 2 * v < s ? 1.0F : -1.0F, reach);
            if (mitre.scale > 0.0F) d = c + (mitre.along * reach);
        }
        out.push_back({.x = static_cast<double>(d.x), .z = static_cast<double>(d.y)});
    }
    return out;
}

/// How many segments of a ribbon's sides (drawn_ribbon's) run back against their centreline's: its folds.
std::size_t folds_of(std::span<const geo::P2> pts, std::span<const geo::P2> drawn) {
    const std::size_t n = pts.size();
    const std::size_t s = (2 * n) - 1;
    std::size_t folds = 0;
    for (std::size_t i = 0; i + 1 < n; ++i) {
        const double dx = pts[i + 1].x - pts[i].x;
        const double dz = pts[i + 1].z - pts[i].z;
        const auto back = [&](const geo::P2& a, const geo::P2& b) {
            return ((b.x - a.x) * dx) + ((b.z - a.z) * dz) < 0;
        };
        folds += (back(drawn[i], drawn[i + 1]) ? 1U : 0U) + (back(drawn[s - i], drawn[s - i - 1]) ? 1U : 0U);
    }
    return folds;
}

/// The lines the mitre's cases are drawn along: a right angle, 10 m then 1 m at a right angle, a footpath's zigzag, a
/// line of two points, a hairpin of 170° after 10 m and after 1 m, and a tram's curve of twelve points.
std::vector<std::vector<geo::P2>> mitre_lines() {
    std::vector<std::vector<geo::P2>> out{{{0, 0}, {10, 0}, {10, 10}},
                                          {{0, 0}, {10, 0}, {10, 1}},
                                          {{0, 0}, {3, 2}, {6, 0}, {9, 2}, {12, 0}},
                                          {{0, 0}, {10, 3}}};
    const double turn = 170 * std::numbers::pi / 180;
    for (const double second : {10.0, 1.0}) {
        out.push_back({{0, 0}, {10, 0}, {10 + (second * atlas::pymath::cos(turn)), second * atlas::pymath::sin(turn)}});
    }
    std::vector<geo::P2> curve{{0, 0}};
    double a = 0;
    for (const double step : {12, 18, 14, 16, 12, 18, 14, 16, 12, 18, 15}) {
        a += step * std::numbers::pi / 180;
        curve.push_back({.x = 12 * atlas::pymath::sin(a), .z = 12 - (12 * atlas::pymath::cos(a))});
    }
    out.push_back(curve);
    return out;
}

/// The window's target, on the Westerkerk's tile.
constexpr double roadjoins_lat = 52.3700;
constexpr double roadjoins_lon = 4.8850;

/// A way of a window, as Overpass JSON: its tags (JSON members) and its points, east and north metres from the target,
/// in degrees to seven places: the frame's grid (load/Cut.cpp's lat and lon).
std::string window_way(int id, std::string_view tags, const std::vector<std::array<double, 2>>& pts) {
    std::string geometry;
    for (const auto& [east, north] : pts) {
        const double lat = roadjoins_lat + (north / 110540.0);
        const double lon =
            roadjoins_lon + (east / (111320.0 * atlas::pymath::cos(roadjoins_lat * std::numbers::pi / 180)));
        geometry += std::format(R"({}{{"lat": {:.7f}, "lon": {:.7f}}})", geometry.empty() ? "" : ", ", lat, lon);
    }
    return std::format(R"({{"type": "way", "id": {}, "tags": {{{}}}, "geometry": [{}]}})", id, tags, geometry);
}

/// The window of `ways` (Overpass JSON elements) on the Westerkerk's tile, its pack written to the tests' scratch
/// folder `name`, and its tile's ground built as stage T builds it.
std::optional<geo::GroundTile> window_ground(std::string_view name, const std::vector<std::string>& ways) {
    const tl::TileKey k = tl::tile_of(14, 523'746'000, 48'840'000);
    std::string data = R"({"version": 0.6, "osm3s": {"timestamp_osm_base": "2026-12-07T22:00:00Z"}, "elements": [)";
    for (std::size_t i = 0; i < ways.size(); ++i) data += (i == 0 ? "" : ", ") + ways[i];
    data += "]}";
    const auto built =
        atlas::load::build_window(std::as_bytes(std::span(data.data(), data.size())), k, atlas::load::place_of(k));
    ATLAS_REQUIRE_OR_RETURN(std::nullopt, built.has_value(), built.error().what);
    const std::filesystem::path folder = std::filesystem::path(ATLAS_TEST_SCRATCH) / name;
    std::filesystem::create_directories(folder);
    const std::filesystem::path file = folder / "window.atlas";
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(built->pack.data()), // NOLINT: the pack's bytes as chars
                  static_cast<std::streamsize>(built->pack.size()));
    }
    auto pack = atlas::test::open_pack(file.string());
    ATLAS_REQUIRE_OR_RETURN(std::nullopt, pack.has_value(), tl::describe(pack.error()));
    const tl::RenderHead& head = *pack->head();
    ATLAS_REQUIRE_OR_RETURN(std::nullopt, pack->style() != nullptr);
    tl::Zstd zstd;
    tl::TileDecoder decoder;
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    atlas::Arena arena(4U << 20U, atlas::Growth::grows, "roadjoins test");
    const auto chunks = pack->chunks().level(head.levels.front());
    ATLAS_REQUIRE_OR_RETURN(std::nullopt, !chunks.empty());
    auto tile = pack->decode(chunks.front(), zstd, decoder, arena, raw, scratch);
    ATLAS_REQUIRE_OR_RETURN(std::nullopt, tile.has_value(), tl::describe(tile.error()));
    const geo::P2 origin{.x = head.frame.x(tile->header.west), .z = head.frame.z(tile->header.south)};
    return geo::build_ground(*tile, head, *pack->style(), 0, origin);
}

/// A ribbon fill's centreline: the middles of its points and their mirrors.
std::vector<geo::P2> centreline_of(const geo::GroundTile& g, const geo::Fill& f) {
    std::vector<geo::P2> out;
    for (std::uint32_t k = 0; k < f.count / 2; ++k) {
        const geo::P2& p = g.points[f.first + k];
        const geo::P2& m = g.points[f.first + f.count - 1 - k];
        out.push_back({.x = (p.x + m.x) / 2, .z = (p.z + m.z) / 2});
    }
    return out;
}

/// roadjoins' cost in a tile: the triangles of the fills and the points of the strokes each map draws (the renders',
/// today's, and the app's map's), and the words of what the app's map alone draws, in the ground heap (a fill's
/// vertices, its triangles' indices and its record) and the lines heap (a stroke's polylines' words): its caps, and its
/// narrow lines' mitred copies ((C)), these also by kind; and the vertices of the ribbons the app's map draws as wide
/// as their ways (geo::wide_group), and of them those stage T marks for the shader's mitre (geo::vertex_mitre).
struct TileCost {
    std::array<std::size_t, 2> triangles{}; // the renders', the app's map's
    std::array<std::size_t, 2> points{};
    std::size_t cap_words = 0;
    std::size_t copy_words = 0;
    std::array<std::size_t, 6> copies{}; // ballast, marine works, rails, a big road's edges, its lanes, trams' rails
    std::array<std::size_t, 2> wide{};   // the app's map's wide vertices, those marked
};

constexpr std::array<std::string_view, 6> copy_kinds = {"ballast", "marine works", "rails", "edges", "lanes", "trams"};

TileCost cost_of(const geo::GroundTile& g, const geo::GroundGpu& gpu) {
    std::vector<std::size_t> triangles(g.fills.size(), 0);
    for (const geo::Words draw : {gpu.above, gpu.below, gpu.canopy}) {
        for (std::uint32_t t = 0; t < draw.count; t += 3) {
            const std::uint32_t a = gpu.ground[draw.first + t];
            ++triangles[gpu.ground[gpu.vertices.first + (3 * a) + 2] & geo::vertex_fill];
        }
    }
    TileCost c;
    std::uint32_t first = 0; // each fill's first vertex, as pack lays them fill by fill
    for (std::size_t f = 0; f < g.fills.size(); ++f) {
        const geo::Fill& fill = g.fills[f];
        if (fill.shown != geo::Shown::renders && geo::wide_group(fill.group, fill.sub)) {
            for (std::uint32_t v = first; v < first + fill.count; ++v) {
                ++c.wide[0];
                if ((gpu.ground[gpu.vertices.first + (3 * v) + 2] & geo::vertex_mitre) != 0) ++c.wide[1];
            }
        }
        first += fill.count;
        if (fill.shown != geo::Shown::app) c.triangles[0] += triangles[f];
        if (fill.shown != geo::Shown::renders) c.triangles[1] += triangles[f];
        if (fill.shown != geo::Shown::app) continue;
        const std::size_t words = (3 * std::size_t{fill.count}) + (3 * triangles[f]) + 5;
        if (fill.with) {
            c.cap_words += words;
            continue;
        }
        c.copy_words += words;
        if (fill.kind == geo::FillKind::rail) c.copies[0] += words;
        if (fill.kind == geo::FillKind::marine) c.copies[1] += words;
    }
    for (const geo::Stroke& stroke : g.strokes) {
        for (std::uint32_t k = stroke.first; k < stroke.first + stroke.count; ++k) {
            const geo::Polyline& line = g.polylines[k];
            if (stroke.shown != geo::Shown::app) c.points[0] += line.count;
            if (stroke.shown != geo::Shown::renders) c.points[1] += line.count;
            if (stroke.shown != geo::Shown::app) continue;
            const std::size_t words = geo::polyline_words_of(line);
            c.copy_words += words;
            if (stroke.kind == geo::StrokeKind::rail) c.copies[2] += words;
            if (stroke.kind == geo::StrokeKind::edges) c.copies[3] += words;
            if (stroke.kind == geo::StrokeKind::lanes) c.copies[4] += words;
            if (stroke.kind == geo::StrokeKind::tram) c.copies[5] += words;
        }
    }
    return c;
}

/// Words as KiB.
double kib(std::size_t words) { return static_cast<double>(words) * 4 / 1024; }

geo::P2 middle_of(const geo::P2& a, const geo::P2& b) { return {.x = (a.x + b.x) / 2, .z = (a.z + b.z) / 2}; }

/// Place k of a ribbon fill as the GPU reads it (geo::pack's words: f32 from the tile's origin): its left point and its
/// right one, the lesser first, since which of its sides is the left depends on which way along it runs.
std::array<std::array<float, 2>, 2> place_of(const geo::GroundTile& g, const geo::Fill& f, std::uint32_t k) {
    const auto point = [&](std::uint32_t i) {
        const geo::P2& p = g.points[f.first + i];
        return std::array<float, 2>{static_cast<float>(p.x - g.origin.x), static_cast<float>(p.z - g.origin.z)};
    };
    std::array<std::array<float, 2>, 2> place{point(k), point(f.count - 1 - k)};
    std::ranges::sort(place);
    return place;
}

/// Whether the first place of ribbon `cap` or its last is the first of ribbon `way` or its last, to the bit as the GPU
/// reads them.
bool shares_an_end(const geo::GroundTile& g, const geo::Fill& cap, const geo::Fill& way) {
    const std::uint32_t last = (cap.count / 2) - 1;
    const std::uint32_t end = (way.count / 2) - 1;
    return place_of(g, cap, 0) == place_of(g, way, 0) || place_of(g, cap, 0) == place_of(g, way, end) ||
           place_of(g, cap, last) == place_of(g, way, 0) || place_of(g, cap, last) == place_of(g, way, end);
}

/// The triangles of fill `fill` as pack lists them, each corner by its place in the fill's ring.
std::vector<std::array<std::uint32_t, 3>> triangles_of(const geo::GroundTile& g, const geo::GroundGpu& gpu,
                                                       std::uint32_t fill) {
    std::uint32_t first = 0;
    for (std::uint32_t f = 0; f < fill; ++f) first += g.fills[f].count;
    const std::uint32_t end = first + g.fills[fill].count;
    std::vector<std::array<std::uint32_t, 3>> out;
    for (std::uint32_t t = 0; t < gpu.above.count; t += 3) {
        const std::array<std::uint32_t, 3> v{gpu.ground[gpu.above.first + t], gpu.ground[gpu.above.first + t + 1],
                                             gpu.ground[gpu.above.first + t + 2]};
        if (v[0] >= first && v[0] < end) out.push_back({v[0] - first, v[1] - first, v[2] - first});
    }
    return out;
}

/// Whether p lies in triangle (a, b, c), either way round, or within a micrometre of it.
bool in_triangle(const geo::P2& p, const geo::P2& a, const geo::P2& b, const geo::P2& c) {
    const auto beside = [&](const geo::P2& q, const geo::P2& r) { // how far p lies to the left of the line from q to r
        const double l = length_of(q, r);
        return l == 0 ? 0.0 : (((r.x - q.x) * (p.z - q.z)) - ((r.z - q.z) * (p.x - q.x))) / l;
    };
    const std::array<double, 3> d{beside(a, b), beside(b, c), beside(c, a)};
    return std::ranges::all_of(d, [](double v) { return v >= -1e-6; }) ||
           std::ranges::all_of(d, [](double v) { return v <= 1e-6; });
}

/// A tile's caps: how many there are, how many are not their way's whole width across at every place about one node,
/// how many share neither end with their way, how many the frame's area test would drop at rest (it keeps a fill whose
/// ring's area, on the screen, is over the fill's min_area; a cap's ring crosses itself at its node and has none), and
/// how many of their vertices stage T marks for the shader's mitre, which has no direction to move them in.
struct CapsKept {
    std::size_t caps = 0;
    std::size_t uneven = 0;
    std::size_t adrift = 0;
    std::size_t dropped = 0;
    std::size_t marked = 0;
};

CapsKept caps_kept(const geo::GroundTile& g, const geo::GroundGpu& gpu) {
    CapsKept out;
    std::uint32_t next = 0; // each fill's first vertex, as pack lays them fill by fill
    for (const geo::Fill& f : g.fills) {
        const std::uint32_t first = next;
        next += f.count;
        if (f.shown != geo::Shown::app || !f.with) continue;
        const geo::Fill& way = g.fills[*f.with];
        ++out.caps;
        for (std::uint32_t v = first; v < next; ++v) {
            if ((gpu.ground[gpu.vertices.first + (3 * v) + 2] & geo::vertex_mitre) != 0) ++out.marked;
        }
        const double wide = length_of(g.points[way.first], g.points[way.first + way.count - 1]);
        const geo::P2 node = middle_of(g.points[f.first], g.points[f.first + f.count - 1]);
        bool even = true;
        for (std::uint32_t k = 0; k < f.count / 2; ++k) {
            const geo::P2& l = g.points[f.first + k];
            const geo::P2& r = g.points[f.first + f.count - 1 - k];
            even = even && std::abs(length_of(l, r) - wide) < 1e-6 && length_of(middle_of(l, r), node) < 1e-6;
        }
        if (!even) ++out.uneven;
        if (!shares_an_end(g, f, way)) ++out.adrift;
        if (!(f.min_area < 0)) ++out.dropped;
    }
    return out;
}

} // namespace

TEST_CASE("ground: the app's map's shader mitres a ribbon as wide as its way where Bend::mitre lays it at that width") {
    // mitre.slangh as C++ (what fill_of runs): the stored chord ribbon(pts, w / 2) moved out by wide_point and mitred
    // lies within 0.1 mm (floats) of geometry::ribbon(pts, w, Bend::mitre), the app's narrow lines' arithmetic; its
    // ends, where the shader reads a neighbour of no length, are the chord ones to the float
    for (const std::vector<geo::P2>& pts : mitre_lines()) {
        for (const double w : {1.44, 4.0, 30.0}) {
            CAPTURE(pts.size());
            CAPTURE(w);
            std::vector<geo::P2> want;
            geo::ribbon(pts, w, want, geo::Bend::mitre);
            const std::vector<geo::P2> got = drawn_ribbon(pts, w, 1.0, true);
            const std::vector<geo::P2> chord = drawn_ribbon(pts, w, 1.0, false);
            ATLAS_REQUIRE(got.size() == want.size());
            double worst = 0;
            for (std::size_t k = 0; k < got.size(); ++k) worst = std::max(worst, length_of(got[k], want[k]));
            CHECK(worst < 1e-4);
            const std::size_t n = pts.size();
            for (const std::size_t k : {std::size_t{0}, n - 1, n, (2 * n) - 1}) CHECK(got[k] == chord[k]);
        }
    }
}

TEST_CASE("ground: the shader's mitre keeps the chord place where a guard fails, and is finite and within its limit") {
    const sh::float2 o = {0.0F, 0.0F};
    const sh::float2 e = {1.0F, 0.0F};
    const sh::float2 ne = {1.0F, 1.0F};
    // an end (its neighbour itself), a turn straight back, no width: the chord place (scale 0, wide_point's)
    CHECK(sh::mitre_of(o, o, e, 1.0F, 3.0F).scale == 0.0F);
    CHECK(sh::mitre_of(o, e, e, -1.0F, 3.0F).scale == 0.0F);
    CHECK(sh::mitre_of(o, e, o, 1.0F, 3.0F).scale == 0.0F);
    CHECK(sh::mitre_of(o, e, ne, 1.0F, 0.0F).scale == 0.0F);
    CHECK(sh::MITRE_LIMIT == static_cast<float>(geo::mitre_limit));
    // any finite points (a point doubled within a millimetre, a hairpin among them), 1 mm to 1 km about the origin, and
    // widths from 0.01 mm to 100 km: a finite offset of at most MITRE_LIMIT half widths, as long as its scale
    std::uint64_t x = 0x9E37'79B9'7F4A'7C15ULL;
    const auto next = [&x] {
        x ^= x << 13U;
        x ^= x >> 7U;
        x ^= x << 17U;
        return (static_cast<double>(x % 2'000'001U) / 1e6) - 1.0;
    };
    std::size_t bad = 0;
    float longest = 0.0F;
    for (int i = 0; i < 200'000; ++i) {
        const double scale = atlas::pymath::pow(10.0, 3 * next());
        const auto point = [&] {
            const sh::float2 p = {static_cast<float>(next() * scale), static_cast<float>(next() * scale)};
            return p;
        };
        const sh::float2 a = point();
        const sh::float2 b = point();
        sh::float2 c = point();
        if (i % 7 == 0) {
            const sh::float2 near = {static_cast<float>(next() * 1e-3), static_cast<float>(next() * 1e-3)};
            c = a + near;
        }
        const auto drawn = static_cast<float>(atlas::pymath::pow(10.0, 5 * next()));
        const sh::Mitre m = sh::mitre_of(a, b, c, next() > 0 ? 1.0F : -1.0F, drawn);
        const float l = sh::length(m.along);
        if (!std::isfinite(m.along.x) || !std::isfinite(m.along.y) || !std::isfinite(m.scale) || m.scale < 0.0F ||
            m.scale > sh::MITRE_LIMIT * 1.0001F || std::abs(l - m.scale) > 1e-4F * std::max(1.0F, m.scale)) {
            ++bad;
        }
        longest = std::max(longest, l);
    }
    MESSAGE(std::format("200000 random bends: {} off, the longest offset {:.6f} half widths", bad, longest));
    CHECK(bad == 0);
    CHECK(longest <= sh::MITRE_LIMIT * 1.0001F);
}

TEST_CASE("ground: the shader's mitre reads no vertex but its ribbon's own, first fill or last, two points or closed") {
    // a tile's vertices as geometry::pack lays them: ribbons of 2, 3 and 5 points a side one after another, the first
    // from vertex 0, the last to the tile's last vertex, vertex_first on each fill's first vertex. For every vertex,
    // what fill_of reads (its own, its mirror, its place's left vertex for the flag, the places beside it and their
    // mirrors) lies within its ribbon; the places beside an end are the end itself (a closed way's two ends too: its
    // closing point is the ribbon's first place and its last), where mitre_of keeps the chord place
    const std::array<std::uint32_t, 3> sides{2, 3, 5};
    std::vector<std::uint32_t> words; // each vertex's third word
    std::vector<std::array<std::uint32_t, 2>> ranges;
    for (std::uint32_t f = 0; f < sides.size(); ++f) {
        const auto first = static_cast<std::uint32_t>(words.size());
        for (std::uint32_t k = 0; k < 2 * sides.at(f); ++k) words.push_back(f | (k == 0 ? geo::vertex_first : 0U));
        ranges.push_back({first, static_cast<std::uint32_t>(words.size())});
    }
    std::size_t reads = 0;
    std::size_t outside = 0;
    std::size_t ends = 0;
    for (std::uint32_t f = 0; f < sides.size(); ++f) {
        const auto [first, end] = ranges.at(f);
        const std::uint32_t s = first + end - 1; // 2F + 2n - 1
        for (std::uint32_t v = first; v < end; ++v) {
            const std::uint32_t vl = sh::place_of_vertex(v, s);
            const bool inside = vl >= first && vl < end;
            CHECK(inside);
            if (!inside) continue;
            const sh::uint2 beside = sh::places_beside(vl, s, (words[vl] & sh::VERTEX_FIRST) != 0);
            for (const std::uint32_t r : {v, s - v, vl, beside.x, s - beside.x, beside.y, s - beside.y}) {
                ++reads;
                if (r < first || r >= end) ++outside;
            }
            const bool at_end = vl == first || vl == first + sides.at(f) - 1;
            CHECK(at_end == (beside.x == vl || beside.y == vl));
            ends += at_end ? 1U : 0U;
        }
    }
    MESSAGE(std::format("{} reads, {} outside their ribbon; {} vertices at an end", reads, outside, ends));
    CHECK(outside == 0);
    CHECK(ends == 4U * sides.size());
    // a closed way's ribbon: its ends (the closing point twice) keep the chord places, every vertex finite
    const std::vector<geo::P2> square{{0, 0}, {20, 0}, {20, 20}, {0, 20}, {0, 0}};
    const std::vector<geo::P2> got = drawn_ribbon(square, 6, 1.0, true);
    const std::vector<geo::P2> chord = drawn_ribbon(square, 6, 1.0, false);
    for (const std::size_t k : {std::size_t{0}, std::size_t{4}, std::size_t{5}, std::size_t{9}})
        CHECK(got[k] == chord[k]);
    for (const geo::P2& q : got) CHECK((std::isfinite(q.x) && std::isfinite(q.z)));
}

TEST_CASE("ground: a wide vertex reads its neighbours only where stage T marks its mitre, none at a straight point") {
    // a street of four points in line and one bending 40° at its middle point, 6 m wide, packed as stage T packs them:
    // fill_of reads a wide vertex's own words and its mirror's, and only where its third word carries VERTEX_MITRE
    // (mitre.slangh's mitres) its place's first word and the places beside it with their mirrors, counted as the
    // read-range case counts them. Stage T marks a vertex where the mitre moves it more than half a pixel at the
    // nearest view, so the straight street's vertices read no neighbour, nor do the bent one's ends, and its bend's
    // two do
    const std::string six = R"("highway": "residential", "width": "6")";
    const double c40 = 24 * atlas::pymath::cos(40 * std::numbers::pi / 180);
    const double s40 = 24 * atlas::pymath::sin(40 * std::numbers::pi / 180);
    const std::optional<geo::GroundTile> g =
        window_ground("roadjoins-marks", {window_way(401, six, {{-36, 20}, {-12, 20}, {12, 20}, {36, 20}}),
                                          window_way(402, six, {{-36, -20}, {-12, -20}, {-12 + c40, -20 + s40}})});
    ATLAS_REQUIRE(g.has_value());
    const geo::GroundGpu gpu = geo::pack(*g);
    std::array<std::size_t, 2> reads{}; // the straight street's, the bent one's
    std::array<std::size_t, 2> marked{};
    std::array<std::size_t, 2> streets{};
    std::uint32_t first = 0; // each fill's first vertex, as pack lays them fill by fill
    for (const geo::Fill& f : g->fills) {
        if (f.kind == geo::FillKind::road && f.shown == geo::Shown::both && (f.count == 8 || f.count == 6)) {
            const std::size_t which = f.count == 8 ? 0 : 1;
            ++streets.at(which);
            const std::uint32_t s = (2 * first) + f.count - 1;
            const auto word = [&](std::uint32_t v) { return gpu.ground[gpu.vertices.first + (3 * v) + 2]; };
            for (std::uint32_t v = first; v < first + f.count; ++v) {
                reads.at(which) += 2; // its own words and its mirror's
                if (!sh::mitres(word(v))) continue;
                ++marked.at(which);
                const std::uint32_t vl = sh::place_of_vertex(v, s);
                const sh::uint2 beside = sh::places_beside(vl, s, (word(vl) & sh::VERTEX_FIRST) != 0);
                for (const std::uint32_t r : {vl, beside.x, s - beside.x, beside.y, s - beside.y}) {
                    ++reads.at(which);
                    CHECK((r >= first && r < first + f.count));
                }
                // a bend's place: neither end
                CHECK((vl != first && vl != first + (f.count / 2) - 1));
            }
        }
        first += f.count;
    }
    MESSAGE(std::format("the straight street's vertices read {} times, {} of them marked; the bent one's {}, {} marked",
                        reads[0], marked[0], reads[1], marked[1]));
    CHECK(streets == std::array<std::size_t, 2>{1, 1});
    CHECK(marked[0] == 0);
    CHECK(reads[0] == 2 * 8);
    CHECK(marked[1] == 2);
    CHECK(reads[1] == (2 * 6) + (5 * 2));
}

TEST_CASE("ground: a street mitred at the width drawn folds no more than today's where the least width widens it") {
    // the inside's limit taken at the width drawn (fill_of: least_point's widening, soft_point's): a bend of 1 m
    // segments turning 15° each, half a roundabout of 2.6 m segments, a corner beside a segment of 1 m and a
    // footpath's zigzag, as wide as their ways and 2 to 16 times as wide (a street the least width draws wider than it
    // is from afar): each side's segments that run back against the centreline's, today's chord places against the
    // mitre's
    std::vector<std::pair<std::vector<geo::P2>, double>> shapes;
    std::vector<geo::P2> bend{{0, 0}};
    double a = 0;
    geo::P2 p{.x = 0, .z = 0};
    for (int i = 0; i < 10; ++i) {
        p = {.x = p.x + atlas::pymath::cos(a), .z = p.z + atlas::pymath::sin(a)};
        bend.push_back(p);
        if (i < 6) a += 15 * std::numbers::pi / 180;
    }
    shapes.emplace_back(bend, 4.0);
    std::vector<geo::P2> half;
    for (int i = 0; i <= 12; ++i) {
        const double t = i * std::numbers::pi / 12;
        half.push_back({.x = 10 * atlas::pymath::sin(t), .z = 10 - (10 * atlas::pymath::cos(t))});
    }
    shapes.emplace_back(half, 6.0);
    shapes.emplace_back(std::vector<geo::P2>{{-10, 0}, {0, 0}, {0, 1}, {10, 1}}, 4.0);
    shapes.emplace_back(std::vector<geo::P2>{{0, 0}, {3, 2}, {6, 0}, {9, 2}, {12, 0}}, 2.0);
    std::size_t today = 0;
    std::size_t mitred = 0;
    for (const auto& [pts, w] : shapes) {
        for (const double grow : {1.0, 2.0, 4.0, 8.0, 16.0}) {
            CAPTURE(pts.size());
            CAPTURE(grow);
            const std::size_t t = folds_of(pts, drawn_ribbon(pts, w, grow, false));
            const std::size_t m = folds_of(pts, drawn_ribbon(pts, w, grow, true));
            CHECK(m <= t);
            today += t;
            mitred += m;
        }
    }
    MESSAGE(std::format("folds over the four lines at five widths: {} today, {} mitred", today, mitred));
    CHECK(mitred < today);
}

/// A street's cap in a window as the app's map draws it (geometry/Ground.cpp's Builder::caps): a ribbon that turns
/// about its node, its points as ground.slang's wide_point widens a street's (2p - (p + m) / 2, m the point's mirror).
/// Its node (the middle of its first place), its places' left points in turn, its rim, and their mirrors.
struct CapSeen {
    std::uint32_t fill = 0;
    geo::P2 apex;
    std::vector<geo::P2> rim;
    std::vector<geo::P2> mirror;
};

/// A window's streets: each way's fill (Shown::both) and each cap (Shown::app), in fill order.
struct StreetsSeen {
    geo::GroundTile g;
    std::vector<std::uint32_t> ways;
    std::vector<CapSeen> caps;
};

std::optional<StreetsSeen> streets_seen(std::string_view name, const std::vector<std::string>& ways) {
    std::optional<geo::GroundTile> g = window_ground(name, ways);
    if (!g) return std::nullopt;
    StreetsSeen out{.g = std::move(*g)};
    for (std::uint32_t i = 0; i < out.g.fills.size(); ++i) {
        const geo::Fill& f = out.g.fills[i];
        if (f.kind != geo::FillKind::road) continue;
        if (f.shown == geo::Shown::both) out.ways.push_back(i);
        if (f.shown != geo::Shown::app || f.count < 4) continue;
        const std::span<const geo::P2> pts(out.g.points.data() + f.first, f.count);
        const auto wide = [&](std::size_t k) {
            const geo::P2& q = pts[k];
            const geo::P2& m = pts[pts.size() - 1 - k];
            return geo::P2{.x = (2 * q.x) - ((q.x + m.x) / 2), .z = (2 * q.z) - ((q.z + m.z) / 2)};
        };
        CapSeen c{.fill = i};
        for (std::size_t k = 0; k < pts.size() / 2; ++k) {
            c.rim.push_back(wide(k));
            c.mirror.push_back(wide(pts.size() - 1 - k));
        }
        c.apex = middle_of(c.rim.front(), c.mirror.front());
        out.caps.push_back(std::move(c));
    }
    return out;
}

/// A way's direction from `at`, an end of its centreline `line` (a unit vector): toward its first point apart from it.
geo::P2 away_from(const std::vector<geo::P2>& line, const geo::P2& at) {
    const bool front = length_of(line.front(), at) <= length_of(line.back(), at);
    for (std::size_t k = 1; k < line.size(); ++k) {
        const geo::P2& p = front ? line[k] : line[line.size() - 1 - k];
        const double l = length_of(at, p);
        if (l > 1e-9) return {.x = (p.x - at.x) / l, .z = (p.z - at.z) / l};
    }
    return {};
}

/// The angle between two unit vectors, degrees.
double degrees_between(const geo::P2& a, const geo::P2& b) {
    return atlas::pymath::strict::acos(std::clamp((a.x * b.x) + (a.z * b.z), -1.0, 1.0)) * 180 / std::numbers::pi;
}

/// A point `l` metres from the target at a bearing of `degrees` counterclockwise from east, as window_way takes it.
std::array<double, 2> toward(double degrees, double l = 24) {
    const double a = degrees * std::numbers::pi / 180;
    return {l * atlas::pymath::cos(a), l * atlas::pymath::sin(a)};
}

TEST_CASE("ground: where streets meet, no cap where their square ends or a way running through cover the node") {
    // at a node, each way of the family and level there gives its directions (an end one, a way running through two):
    // no cap where a way runs through at least as wide as the cap would reach out, as the narrower of the two ways
    // bounding the gap (its own bend is mitred), nor where the widest gap between neighbouring directions is 180° or
    // less (the square ends cover the node), nor where its excess over 180° leaves a notch under half a pixel at the
    // nearest view (geo::nearest_half_pixel). A way mapped as two ways in line; a way running through, bending 40°, a
    // street as wide ending inside its bend (the widest gap 220°), and one wider than it; a T onto a wider way and one
    // onto a narrower way; a cross of four ends: none. Two ends' corner with a narrower way running through inside it:
    // the corner's one
    const std::string six = R"("highway": "residential", "width": "6")";
    const std::string ten = R"("highway": "residential", "width": "10")";
    const std::array<std::tuple<std::string_view, std::size_t, std::vector<std::string>>, 7> nodes{{
        {"in line", 0, {window_way(501, six, {toward(180), {0, 0}}), window_way(502, six, {{0, 0}, toward(0)})}},
        {"a way through",
         0,
         {window_way(511, six, {toward(180), {0, 0}, toward(40)}), window_way(512, six, {{0, 0}, toward(110)})}},
        {"a way through, a wider one ending inside its bend",
         0,
         {window_way(551, six, {toward(180), {0, 0}, toward(40)}), window_way(552, ten, {{0, 0}, toward(110)})}},
        {"a T onto a wider way",
         0,
         {window_way(521, ten, {toward(180), {0, 0}, toward(0)}), window_way(522, six, {{0, 0}, toward(90)})}},
        {"a T onto a narrower way",
         0,
         {window_way(531, six, {toward(180), {0, 0}, toward(0)}), window_way(532, ten, {{0, 0}, toward(90)})}},
        {"a cross of four ends",
         0,
         {window_way(541, six, {{0, 0}, toward(0)}), window_way(542, six, {{0, 0}, toward(90)}),
          window_way(543, six, {{0, 0}, toward(180)}), window_way(544, six, {{0, 0}, toward(270)})}},
        {"a wider corner, a way through inside it",
         1,
         {window_way(561, ten, {{0, 0}, toward(180)}), window_way(562, ten, {{0, 0}, toward(50)}),
          window_way(563, six, {toward(100), {0, 0}, toward(130)})}},
    }};
    for (std::size_t n = 0; n < nodes.size(); ++n) {
        const auto& [what, caps, ways] = nodes.at(n);
        CAPTURE(what);
        const std::optional<StreetsSeen> s = streets_seen(std::format("roadjoins-none-{}", n), ways);
        ATLAS_REQUIRE(s.has_value());
        CHECK(s->ways.size() == ways.size());
        CHECK(s->caps.size() == caps);
    }
}

TEST_CASE("ground: where two streets' ends bend, one cap fills the gap between their square ends in steps of 30°") {
    // two ends 6 m wide bending 5°, 40° and 120°, and 40° where the first is 10 m wide: one cap at their node, the
    // narrower way turning about it: a ribbon of m + 1 places (m steps, the bend over 30° rounded up: 1, 2 and 4),
    // each that way's whole width across with the node in its middle, from its own square end to the other's, so that
    // one of its sides is the rim of the gap between their corners; drawn with it, in its batch, colour, painter slot
    // and height; half a degree past the end of a way wider than it
    const std::string six = R"("highway": "residential", "width": "6")";
    const std::string ten = R"("highway": "residential", "width": "10")";
    struct Bend {
        double degrees = 0;
        std::string first;
    };
    const std::array<Bend, 4> bends{{{.degrees = 5, .first = six},
                                     {.degrees = 40, .first = six},
                                     {.degrees = 120, .first = six},
                                     {.degrees = 40, .first = ten}}};
    for (std::size_t n = 0; n < bends.size(); ++n) {
        const Bend& b = bends.at(n);
        CAPTURE(b.degrees);
        CAPTURE(b.first);
        const std::optional<StreetsSeen> s =
            streets_seen(std::format("roadjoins-bend-{}", n), {window_way(601, b.first, {toward(180), {0, 0}}),
                                                               window_way(602, six, {{0, 0}, toward(b.degrees)})});
        ATLAS_REQUIRE(s.has_value());
        ATLAS_REQUIRE(s->ways.size() == 2);
        CHECK(s->caps.size() == 1);
        if (s->caps.size() != 1) continue;
        const CapSeen& c = s->caps.front();
        const geo::Fill& cap = s->g.fills[c.fill];
        const std::vector<geo::P2> a = centreline_of(s->g, s->g.fills[s->ways[0]]);
        const std::vector<geo::P2> e = centreline_of(s->g, s->g.fills[s->ways[1]]);
        // the node: the ends the two ways share
        geo::P2 node = a.front();
        for (const geo::P2& p : {a.front(), a.back()}) {
            if (std::min(length_of(p, e.front()), length_of(p, e.back())) < 1e-9) node = p;
        }
        CHECK(std::min(length_of(node, e.front()), length_of(node, e.back())) < 1e-9);
        CHECK(length_of(c.apex, node) < 1e-9);
        const geo::P2 da = away_from(a, node);
        const geo::P2 de = away_from(e, node);
        const double bend = 180 - degrees_between(da, de);
        CHECK(std::abs(bend - b.degrees) < 0.1);
        const auto m = static_cast<std::size_t>(std::ceil(bend / 30));
        CHECK(c.rim.size() == m + 1);
        CHECK(cap.count == 2 * (m + 1));
        // its rim as far out as the narrower way's half width (each way's stored ribbon is half its width across), and
        // its other side as far across the node: the shader measures a street between a vertex and its mirror, softens
        // its sides where that is under 8 px and widens it where it is under 2 (soft_point), so a cap measured across
        // its notch would have its sides, the seams with the ways' ends, half drawn, the ground between them showing
        const auto across_of = [&](std::uint32_t way) {
            const geo::Fill& f = s->g.fills[way];
            return length_of(s->g.points[f.first], s->g.points[f.first + f.count - 1]);
        };
        const double r = std::min(across_of(s->ways[0]), across_of(s->ways[1]));
        CHECK(std::abs(r - 3) < 1e-6);
        for (std::size_t k = 0; k < c.rim.size(); ++k) {
            CHECK(std::abs(length_of(c.rim[k], node) - r) < 1e-6);
            CHECK(std::abs(length_of(c.rim[k], c.mirror[k]) - (2 * r)) < 1e-6);
            CHECK(length_of(middle_of(c.rim[k], c.mirror[k]), node) < 1e-6);
        }
        // its ends are the ways' own where they are as wide as it, the same two points to the bit as the GPU reads
        // them: no sample falls between the two, and each is drawn there as the other is
        for (const std::uint32_t way : s->ways) {
            CHECK(shares_an_end(s->g, cap, s->g.fills[way]) == (std::abs(across_of(way) - r) < 1e-6));
        }
        // its ring crosses itself at the node, so it has no area for the frame's test at rest, which must not drop it
        const std::span<const geo::P2> ring(s->g.points.data() + cap.first, cap.count);
        CHECK(std::abs(geo::signed_area(ring)) < 1e-6);
        CHECK(cap.min_area < 0);
        // of each step's two triangles the first alone: the step's part of the gap, and as much over its way, where the
        // other would lie too and a street drawn at its share be drawn darker. They cover the gap, and nothing but the
        // gap and the cap's own way
        ATLAS_REQUIRE(cap.with.has_value());
        const geo::P2 own = *cap.with == s->ways[0] ? da : de;
        const geo::P2 other = *cap.with == s->ways[0] ? de : da;
        const auto corner = [&](std::uint32_t k) { return k < c.rim.size() ? c.rim[k] : c.mirror[cap.count - 1 - k]; };
        const std::vector<std::array<std::uint32_t, 3>> triangles = triangles_of(s->g, geo::pack(s->g), c.fill);
        CHECK(triangles.size() == m);
        const auto covered = [&](const geo::P2& p) {
            return std::ranges::any_of(triangles, [&](const std::array<std::uint32_t, 3>& t) {
                return in_triangle(p, corner(t[0]), corner(t[1]), corner(t[2]));
            });
        };
        const auto in_gap = [&](const geo::P2& p) {
            for (std::size_t k = 0; k + 1 < c.rim.size(); ++k) {
                if (in_triangle(p, node, c.rim[k], c.rim[k + 1])) return true;
            }
            return false;
        };
        const auto in_own_way = [&](const geo::P2& p) {
            const double along = ((p.x - node.x) * own.x) + ((p.z - node.z) * own.z);
            const double beside = ((p.x - node.x) * own.z) - ((p.z - node.z) * own.x);
            return along > -1e-6 && std::abs(beside) < r + 1e-6;
        };
        std::size_t open = 0;
        std::size_t astray = 0;
        constexpr int parts = 10;
        for (int i = 0; i <= parts; ++i) {
            for (int j = 0; i + j <= parts; ++j) {
                const double u = static_cast<double>(i) / parts;
                const double v = static_cast<double>(j) / parts;
                const auto at = [&](const geo::P2& p, const geo::P2& q, const geo::P2& t) {
                    return geo::P2{.x = (p.x * u) + (q.x * v) + (t.x * (1 - u - v)),
                                   .z = (p.z * u) + (q.z * v) + (t.z * (1 - u - v))};
                };
                for (std::size_t k = 0; k + 1 < c.rim.size(); ++k) {
                    if (!covered(at(c.rim[k], c.rim[k + 1], node))) ++open;
                }
                for (const std::array<std::uint32_t, 3>& t : triangles) {
                    const geo::P2 p = at(corner(t[0]), corner(t[1]), corner(t[2]));
                    if (!in_gap(p) && !in_own_way(p)) ++astray;
                }
            }
        }
        CHECK(open == 0);
        CHECK(astray == 0);
        // each step 30° at most, the rim's whole the bend, and half a degree where it reaches past a wider way's end
        double whole = 0;
        for (std::size_t k = 0; k + 1 < c.rim.size(); ++k) {
            const auto unit = [&](const geo::P2& p) {
                const double l = length_of(node, p);
                return geo::P2{.x = (p.x - node.x) / l, .z = (p.z - node.z) / l};
            };
            const double step = degrees_between(unit(c.rim[k]), unit(c.rim[k + 1]));
            CHECK(step <= 30 + 1e-9);
            whole += step;
        }
        const bool wider = std::abs(across_of(s->ways[0]) - across_of(s->ways[1])) > 1e-6;
        CHECK(std::abs(whole - bend - (wider ? 0.5 : 0.0)) < 1e-6);
        // its rim from its own way's corner to the other's, or that half a degree past it, over the wider way; and its
        // middle away from both ways
        const auto along = [&](const geo::P2& p, const geo::P2& d) {
            return ((p.x - node.x) * d.x) + ((p.z - node.z) * d.z);
        };
        CHECK(std::abs(along(c.rim.front(), own)) < 1e-6);
        CHECK(std::abs(along(c.rim.back(), other) - (wider ? r * atlas::pymath::sin(std::numbers::pi / 360) : 0.0)) <
              1e-6);
        // (the rim's middle: the mean of its points, on the sector's middle direction; with one step the rim is its
        // two ends alone, each across a way)
        geo::P2 middle{};
        for (const geo::P2& p : c.rim) {
            middle.x += p.x / static_cast<double>(c.rim.size());
            middle.z += p.z / static_cast<double>(c.rim.size());
        }
        CHECK(((middle.x - node.x) * da.x) + ((middle.z - node.z) * da.z) < 0);
        CHECK(((middle.x - node.x) * de.x) + ((middle.z - node.z) * de.z) < 0);
        // drawn with the narrower way (with two as wide, either)
        CHECK(std::abs(across_of(*cap.with) - r) < 1e-6);
        CHECK(std::ranges::find(s->ways, *cap.with) != s->ways.end());
        const geo::Fill& way = s->g.fills[*cap.with];
        CHECK(cap.shown == geo::Shown::app);
        CHECK((cap.group == way.group && cap.sub == way.sub && cap.order == way.order && cap.y == way.y));
        CHECK((cap.paint.day == way.paint.day && cap.paint.night == way.paint.night));
    }
}

TEST_CASE("ground: a roundabout's closing point has one cap; a free end none, nor a bridge's on another level") {
    // a closed way of ten points (its ends bending 36° where it closes: two steps), a street with a free end, and a
    // bridge (layer 1) on from the street's other end: one cap, at the roundabout's closing point, drawn with it
    const std::string street = R"("highway": "residential", "width": "6")";
    std::vector<std::array<double, 2>> ring;
    for (int k = 0; k < 10; ++k) {
        const double t = 2 * std::numbers::pi * k / 10;
        ring.push_back({40 + (10 * atlas::pymath::sin(t)), 10 * atlas::pymath::cos(t)});
    }
    ring.push_back(ring.front());
    const std::optional<StreetsSeen> s = streets_seen(
        "roadjoins-ring",
        {window_way(701, street + R"(, "junction": "roundabout")", ring), window_way(702, street, {{0, 13}, {0, 25}}),
         window_way(703, street + R"(, "bridge": "yes", "layer": "1")", {{0, 25}, {0, 45}})});
    ATLAS_REQUIRE(s.has_value());
    CHECK(s->ways.size() == 3);
    ATLAS_REQUIRE(s->caps.size() == 1);
    const CapSeen& c = s->caps.front();
    const geo::Fill& cap = s->g.fills[c.fill];
    ATLAS_REQUIRE(cap.with.has_value());
    const std::vector<geo::P2> line = centreline_of(s->g, s->g.fills[*cap.with]);
    CHECK(line.size() == 11);
    CHECK(length_of(c.apex, line.front()) < 1e-9);
    CHECK(c.rim.size() == 3);
    for (const geo::P2& p : c.rim) CHECK(std::abs(length_of(p, c.apex) - 3) < 1e-6);
}

TEST_CASE("ground: where a bridge's ends meet their approach's, no cap at either level") {
    // the tram's corner at Muntplein (the look's tram scene, 14 Dec 2026): two streets end on the ground at the node
    // where two pieces of a bridge end on layer 1. Judged level by level, each level's two ends leave a gap over 180
    // degrees (268 on the ground, 331 on the bridge), and the bridge's cap would lie over its approach's junction at
    // the bridge's height; the four together leave none, and the levels join square, as mapped
    const std::string six = R"("highway": "residential", "width": "6")";
    const std::string bridge = six + R"(, "bridge": "yes", "layer": "1")";
    const std::optional<StreetsSeen> s =
        streets_seen("roadjoins-levels",
                     {window_way(801, six, {{0, 0}, toward(-25)}), window_way(802, six, {{0, 0}, toward(-117)}),
                      window_way(803, bridge, {{0, 0}, toward(96)}), window_way(804, bridge, {{0, 0}, toward(67)})});
    ATLAS_REQUIRE(s.has_value());
    CHECK(s->ways.size() == 4);
    CHECK(s->caps.empty());
}

TEST_CASE("ground: where a street's corner meets ways at another level, one cap at most, the lower level's") {
    // the ways at every level together say whether they leave a node's ground uncovered, and its one cap is that of the
    // lower of the two levels whose ways bound the gap: never a bridge's over its approach, at the bridge's height.
    // Two streets' corner on the ground, with a bridge's two pieces (layer 1) leaving from its inside or past one of
    // its streets, or a way on layer -1 ending inside it: the corner's own cap; a street that ends alone where a
    // bridge's two pieces go on at a bend: none, the levels join square, as mapped
    const std::string six = R"("highway": "residential", "width": "6")";
    const std::string bridge = six + R"(, "bridge": "yes", "layer": "1")";
    const std::string below = six + R"(, "layer": "-1")";
    struct Node {
        std::string_view what;
        std::vector<double> streets; ///< the bearings of its streets on the ground
        std::string other;           ///< the tags of its ways at the other level
        std::vector<double> others;  ///< and their bearings
        double sweep = 0;            ///< its cap's, degrees (0: none)
    };
    const std::array<Node, 4> nodes{{
        {.what = "a bridge's pieces inside", .streets = {0, 120}, .other = bridge, .others = {50, 70}, .sweep = 60},
        {.what = "a bridge's pieces past it", .streets = {0, 100}, .other = bridge, .others = {120, 140}, .sweep = 80},
        {.what = "a way below inside", .streets = {0, 100}, .other = below, .others = {50}, .sweep = 80},
        {.what = "a street alone", .streets = {150}, .other = bridge, .others = {-10, 10}, .sweep = 0},
    }};
    for (std::size_t n = 0; n < nodes.size(); ++n) {
        const Node& node = nodes.at(n);
        CAPTURE(node.what);
        std::vector<std::string> ways;
        const auto add = [&](const std::string& tags, double bearing) {
            ways.push_back(window_way(811 + static_cast<int>(ways.size()), tags, {{0, 0}, toward(bearing)}));
        };
        for (const double bearing : node.streets) add(six, bearing);
        for (const double bearing : node.others) add(node.other, bearing);
        const std::optional<StreetsSeen> s = streets_seen(std::format("roadjoins-corner-{}", n), ways);
        ATLAS_REQUIRE(s.has_value());
        CHECK(s->ways.size() == ways.size());
        CHECK(s->caps.size() == (node.sweep > 0 ? 1U : 0U));
        for (const CapSeen& c : s->caps) {
            // drawn with one of the corner's streets (z points south), its rim from the one's square end to the other's
            const std::optional<std::uint32_t> with = s->g.fills[c.fill].with;
            ATLAS_REQUIRE(with.has_value());
            const geo::P2 along = away_from(centreline_of(s->g, s->g.fills[*with]), c.apex);
            CHECK(std::ranges::any_of(node.streets, [&](double bearing) {
                const std::array<double, 2> e = toward(bearing, 1);
                return degrees_between(along, {.x = e[0], .z = -e[1]}) < 0.1;
            }));
            double sweep = 0;
            for (std::size_t k = 0; k + 1 < c.rim.size(); ++k) {
                sweep +=
                    degrees_between(away_from({c.apex, c.rim[k]}, c.apex), away_from({c.apex, c.rim[k + 1]}, c.apex));
            }
            CHECK(std::abs(sweep - node.sweep) < 0.1);
        }
    }
}

TEST_CASE(
    "ground: a railway's and a tram's bends have a mitred copy for the app's map, the renders' the twin's alone") {
    // a railway bending 30° and a straight one, a tram line bending 40°: the bent ones' ballast and rails twice, the
    // renders' chord copy for the twin alone (Shown::renders) and a mitred one for the app's map alone (Shown::app);
    // the straight one's once for both (Shown::both)
    const std::optional<geo::GroundTile> g = window_ground(
        "roadjoins-copies", {window_way(201, R"("railway": "rail")",
                                        {{-30, -30},
                                         {-30, -18},
                                         {-30 + (12 * atlas::pymath::sin(std::numbers::pi / 6)),
                                          -18 + (12 * atlas::pymath::cos(std::numbers::pi / 6))}}),
                             window_way(202, R"("railway": "rail")", {{30, -30}, {30, -10}}),
                             window_way(203, R"("railway": "tram")",
                                        {{-30, 20},
                                         {-30, 32},
                                         {-30 + (12 * atlas::pymath::sin(40 * std::numbers::pi / 180)),
                                          32 + (12 * atlas::pymath::cos(40 * std::numbers::pi / 180))}})});
    ATLAS_REQUIRE(g.has_value());
    std::array<std::size_t, 3> ballast{};
    std::array<std::size_t, 3> rails{};
    std::array<std::size_t, 3> trams{};
    for (const geo::Fill& f : g->fills) {
        if (f.kind == geo::FillKind::rail) ++ballast.at(static_cast<std::size_t>(f.shown));
    }
    for (const geo::Stroke& s : g->strokes) {
        if (s.kind == geo::StrokeKind::rail) ++rails.at(static_cast<std::size_t>(s.shown));
        if (s.kind == geo::StrokeKind::tram) ++trams.at(static_cast<std::size_t>(s.shown));
    }
    // by Shown: both, renders, app
    CHECK(ballast == std::array<std::size_t, 3>{1, 1, 1});
    CHECK(rails == std::array<std::size_t, 3>{1, 1, 1});
    CHECK(trams == std::array<std::size_t, 3>{0, 2, 2});
}

TEST_CASE("ground: what the app's map alone draws on the canal ring's tile and a suburban one, in triangles, bytes "
          "and stage T's ms (ATLAS_REGIONS_DIR)") {
    const std::string regions = atlas::test::environment("ATLAS_REGIONS_DIR");
    if (regions.empty()) {
        MESSAGE("ATLAS_REGIONS_DIR is not set: no region's window is built here");
        return;
    }
    // the canal ring's tile (the Westerkerk's, from the canal ring's extract) and a suburban one (Overveen's houses
    // and the railway to Zandvoort, from Zuid-Kennemerland's, whose extract ends at 4.615 E, inside the tile)
    const std::array<std::tuple<std::string_view, std::string_view, tl::TileKey>, 2> windows{{
        {"the canal ring", "grachten", tl::tile_of(14, 523'746'000, 48'840'000)},
        {"a suburb", "dunes", tl::tile_of(14, 523'850'000, 46'050'000)},
    }};
    for (const auto& [what, name, key] : windows) {
        std::ifstream in(std::filesystem::path(regions) / name / "raw.json", std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        ATLAS_REQUIRE(!text.empty());
        const auto doc = atlas::osm::read_overpass(std::as_bytes(std::span(text.data(), text.size())));
        ATLAS_REQUIRE(doc.has_value());
        const auto built = atlas::load::build_window(atlas::test::query(*doc, atlas::load::window_box(key)),
                                                     tl::Sha256Digest{}, key, atlas::load::place_of(key));
        ATLAS_REQUIRE(built.has_value(), built.error().what);
        auto pack = tl::Pack::open(std::make_unique<tl::MemorySource>(built->pack));
        ATLAS_REQUIRE(pack.has_value(), tl::describe(pack.error()));
        ATLAS_REQUIRE(pack->style() != nullptr);
        const tl::RenderHead& head = *pack->head();
        tl::Zstd zstd;
        tl::TileDecoder decoder;
        std::vector<std::byte> raw;
        std::vector<std::byte> scratch;
        atlas::Arena arena(16U << 20U, atlas::Growth::grows, "roadjoins test, a region's window");
        const auto chunks = pack->chunks().level(head.levels.front());
        ATLAS_REQUIRE(!chunks.empty());
        auto tile = pack->decode(chunks.front(), zstd, decoder, arena, raw, scratch);
        ATLAS_REQUIRE(tile.has_value(), tl::describe(tile.error()));
        const geo::P2 origin{.x = head.frame.x(tile->header.west), .z = head.frame.z(tile->header.south)};
        const auto t0 = std::chrono::steady_clock::now();
        const geo::GroundTile g = geo::build_ground(*tile, head, *pack->style(), 0, origin);
        const geo::GroundGpu gpu = geo::pack(g);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const TileCost c = cost_of(g, gpu);
        std::string kinds;
        for (std::size_t k = 0; k < copy_kinds.size(); ++k) {
            kinds += std::format("{} {:.1f}{}", copy_kinds.at(k), kib(c.copies.at(k)),
                                 k + 1 < copy_kinds.size() ? ", " : "");
        }
        MESSAGE(std::format(
            "roadjoins on {} ({}, west {} south {}): stage T {:.1f} ms; triangles {} in the renders' "
            "map, {} in the app's (+{:.1f} %); strokes' points {} and {}; the app's map's own: caps "
            "{:.1f} KiB, narrow lines' mitred copies {:.1f} KiB ({}); wide vertices {}, of them marked "
            "for the mitre {} ({:.1f} %)",
            what, name, tile->header.west, tile->header.south, ms, c.triangles[0], c.triangles[1],
            c.triangles[0] == 0
                ? 0.0
                : 100.0 * static_cast<double>(c.triangles[1] - c.triangles[0]) / static_cast<double>(c.triangles[0]),
            c.points[0], c.points[1], kib(c.cap_words), kib(c.copy_words), kinds, c.wide[0], c.wide[1],
            c.wide[0] == 0 ? 0.0 : 100.0 * static_cast<double>(c.wide[1]) / static_cast<double>(c.wide[0])));
        CHECK(c.triangles[1] >= c.triangles[0]);
        // every cap turns about its node as wide as its way, from its way's own end, and is drawn where its way is
        const CapsKept kept = caps_kept(g, gpu);
        MESSAGE(std::format("{} caps on {}: {} not as wide as their way all round, {} apart from its end, {} the "
                            "frame's area test would drop, {} of their vertices marked for the mitre",
                            kept.caps, what, kept.uneven, kept.adrift, kept.dropped, kept.marked));
        CHECK(kept.caps > 0);
        CHECK(kept.uneven == 0);
        CHECK(kept.adrift == 0);
        CHECK(kept.dropped == 0);
        CHECK(kept.marked == 0);
        if (name == "grachten") {
            // the engine maintainer's bound (14 Dec): on the canal ring's tile the caps add at most 10 % to the app's
            // map's triangles, and at most 64 KiB
            CHECK(c.triangles[1] * 10 <= c.triangles[0] * 11);
            CHECK(kib(c.cap_words) <= 64.0);
        }
    }
}

TEST_CASE("ground: the water's pieces turn as wound turns them, and their fans count their winding") {
    std::vector<geo::P2> ring{{0, 0}, {0, 10}, {10, 10}, {10, 0}}; // negative (x east, z south)
    geo::orient_water(ring, false);
    CHECK(geo::signed_area(ring) > 0);
    geo::orient_water(ring, true);
    CHECK(geo::signed_area(ring) < 0);
    // a concave ring's fan: the triangles' signed areas sum to the ring's
    const std::vector<geo::P2> c{{0, 0}, {10, 0}, {10, 10}, {5, 2}, {0, 10}};
    std::vector<std::uint32_t> f;
    geo::fan(0, static_cast<std::uint32_t>(c.size()), f);
    REQUIRE(f.size() == 9);
    double sum = 0;
    for (std::size_t t = 0; t < f.size(); t += 3) sum += area2(c[f[t]], c[f[t + 1]], c[f[t + 2]]);
    CHECK(std::abs((sum / 2) - geo::signed_area(c)) < 1e-12);
}

TEST_CASE(
    "ground: the water's thin edges measure its width across each edge to the other bank's piece, leaving out the "
    "tile's sides, wide water and far banks that bend or change pieces unless halved") {
    const geo::P2 lo{.x = 0, .z = 0};
    const geo::P2 hi{.x = 1000, .z = 1000};
    // the rings, turned as the stage turns them, one after another in the points
    std::vector<geo::P2> points;
    std::vector<geo::ThinRing> rings;
    const auto add = [&](std::vector<geo::P2> ring, bool hole) {
        geo::orient_water(ring, hole);
        rings.push_back({.first = static_cast<std::uint32_t>(points.size()),
                         .count = static_cast<std::uint32_t>(ring.size()),
                         .fill = static_cast<std::uint32_t>(rings.size())});
        points.insert(points.end(), ring.begin(), ring.end());
    };
    // the stretches of fill f's edge from a to b (either way round)
    const auto of = [](const std::vector<geo::ThinEdge>& thin, std::uint32_t f, geo::P2 a, geo::P2 b) {
        std::vector<geo::ThinEdge> out;
        const auto on = [&](const geo::P2& p) {
            const double ex = b.x - a.x;
            const double ez = b.z - a.z;
            const double u = (((p.x - a.x) * ex) + ((p.z - a.z) * ez)) / ((ex * ex) + (ez * ez));
            return std::abs(((p.x - a.x) * ez) - ((p.z - a.z) * ex)) < 1e-9 && u > -1e-9 && u < 1 + 1e-9;
        };
        for (const geo::ThinEdge& t : thin) {
            if (t.fill == f && on(t.a) && on(t.b)) out.push_back(t);
        }
        return out;
    };
    // a ditch 6 m wide and 200 m long: its long banks 6 m across each, its ends (200 m along it) none
    add({{100, 100}, {106, 100}, {106, 300}, {100, 300}}, false);
    // a lake 100 m square: none
    add({{300, 100}, {400, 100}, {400, 200}, {300, 200}}, false);
    // a ditch cut at the box's west side: its piece's edge along the side none, its banks 8 m across
    add({{0, 400}, {150, 400}, {150, 408}, {0, 408}}, false);
    // a channel 6 m wide round an island: the ring's four edges and the island's, 6 m across each
    add({{500, 500}, {600, 500}, {600, 600}, {500, 600}}, false);
    add({{506, 506}, {594, 506}, {594, 594}, {506, 594}}, true);
    // a canal whose far bank steps from 6 m to 12 m halfway along its near bank: that bank halved into two stretches
    add({{100, 700}, {140, 700}, {140, 712}, {120, 712}, {120, 706}, {100, 706}}, false);
    // a wedge 4 m wide at one end and 12 m at the other along 100 m: kept whole, its widths at its ends' tenths
    add({{700, 100}, {800, 100}, {800, 112}, {700, 104}}, false);
    // a basin 12 m wide with an island along half its south bank: that bank halved where its other bank changes
    // pieces, the half facing the island 6 m across to it, the other 12 m across to the basin's north bank
    add({{300, 800}, {340, 800}, {340, 812}, {300, 812}}, false);
    add({{321, 806}, {339, 806}, {339, 810}, {321, 810}}, true);
    const std::vector<geo::ThinEdge> thin = geo::thin_edges(points, rings, lo, hi);
    for (const geo::ThinEdge& t : thin) {
        CAPTURE(t.fill);
        CHECK(t.ta > 0.0);
        CHECK(t.ta <= geo::thin_most);
        CHECK(t.tb > 0.0);
        CHECK(t.tb <= geo::thin_most);
    }
    const auto widths = [](const std::vector<geo::ThinEdge>& e, double ta, double tb) {
        return e.size() == 1 && std::abs(e[0].ta - ta) < 1e-9 && std::abs(e[0].tb - tb) < 1e-9;
    };
    // the other bank's piece: the edge's own but across an island, each the other's
    for (const geo::ThinEdge& t : thin) {
        CAPTURE(t.fill);
        if (t.fill == 3 || t.fill == 4) CHECK(t.other == 7 - t.fill);
        if (t.fill == 8) CHECK(t.other == 7);
        if (t.fill < 3 || t.fill == 5 || t.fill == 6) CHECK(t.other == t.fill);
    }
    CHECK(widths(of(thin, 0, {.x = 100, .z = 100}, {.x = 100, .z = 300}), 6.0, 6.0));
    CHECK(widths(of(thin, 0, {.x = 106, .z = 100}, {.x = 106, .z = 300}), 6.0, 6.0));
    CHECK(of(thin, 0, {.x = 100, .z = 100}, {.x = 106, .z = 100}).empty());
    CHECK(of(thin, 0, {.x = 100, .z = 300}, {.x = 106, .z = 300}).empty());
    CHECK(std::ranges::count(thin, 1U, &geo::ThinEdge::fill) == 0);
    CHECK(of(thin, 2, {.x = 0, .z = 400}, {.x = 0, .z = 408}).empty());
    CHECK(widths(of(thin, 2, {.x = 0, .z = 400}, {.x = 150, .z = 400}), 8.0, 8.0));
    CHECK(widths(of(thin, 2, {.x = 0, .z = 408}, {.x = 150, .z = 408}), 8.0, 8.0));
    CHECK(std::ranges::count(thin, 3U, &geo::ThinEdge::fill) == 4);
    CHECK(std::ranges::count(thin, 4U, &geo::ThinEdge::fill) == 4);
    for (const geo::ThinEdge& t : thin) {
        if (t.fill == 3 || t.fill == 4) CHECK(widths({t}, 6.0, 6.0));
    }
    // the stepped canal's near bank: [100, 120] 6 m across, [120, 140] 12 m
    std::vector<geo::ThinEdge> stepped = of(thin, 5, {.x = 100, .z = 700}, {.x = 140, .z = 700});
    ATLAS_REQUIRE(stepped.size() == 2);
    std::ranges::sort(stepped, {}, [](const geo::ThinEdge& t) { return t.a.x + t.b.x; });
    CHECK(std::abs(stepped[0].a.x + stepped[0].b.x - 220) < 1e-9);
    CHECK(std::abs(stepped[1].a.x + stepped[1].b.x - 260) < 1e-9);
    CHECK(widths({stepped[0]}, 6.0, 6.0));
    CHECK(widths({stepped[1]}, 12.0, 12.0));
    // the basin's south bank: [300, 320] 12 m across to its north bank, [320, 340] 6 m to the island
    std::vector<geo::ThinEdge> basin = of(thin, 7, {.x = 300, .z = 800}, {.x = 340, .z = 800});
    ATLAS_REQUIRE(basin.size() == 2);
    std::ranges::sort(basin, {}, [](const geo::ThinEdge& t) { return t.a.x + t.b.x; });
    CHECK(std::abs(basin[0].a.x + basin[0].b.x - 620) < 1e-9);
    CHECK(widths({basin[0]}, 12.0, 12.0));
    CHECK(basin[0].other == 7);
    CHECK(widths({basin[1]}, 6.0, 6.0));
    CHECK(basin[1].other == 8);
    // the wedge's straight bank: from 4.8 m a tenth along it to 11.2 m at nine tenths (its turn from the west end)
    const std::vector<geo::ThinEdge> wedge = of(thin, 6, {.x = 700, .z = 100}, {.x = 800, .z = 100});
    ATLAS_REQUIRE(wedge.size() == 1);
    const bool west = wedge[0].a.x < wedge[0].b.x;
    CHECK(std::abs((west ? wedge[0].ta : wedge[0].tb) - 4.8) < 1e-9);
    CHECK(std::abs((west ? wedge[0].tb : wedge[0].ta) - 11.2) < 1e-9);
}

TEST_CASE("ground: every tile of the bundled packs builds and packs, its triangles covering its rings") {
    const std::string dir = atlas::test::environment("ATLAS_TILES_DIR");
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the real packs are not checked here");
        return;
    }
    for (const char* name : {"amsterdam", "grachten"}) {
        auto pack = atlas::test::open_pack((std::filesystem::path(dir) / (std::string(name) + ".atlas")).string());
        ATLAS_REQUIRE(pack.has_value(), "the pack opens");
        const tl::RenderHead& head = *pack->head();
        ATLAS_REQUIRE(pack->style() != nullptr);
        const tl::Style& style = *pack->style();
        CHECK(!style.land_kinds.empty());
        tl::Zstd zstd;
        tl::TileDecoder decoder;
        std::vector<std::byte> raw;
        std::vector<std::byte> scratch;
        atlas::Arena arena(4U << 20U, atlas::Growth::grows, "ground geometry test");
        std::size_t fills = 0;
        std::size_t strokes = 0;
        std::size_t uncovered = 0;
        std::size_t water_off = 0;
        std::size_t misnamed = 0;
        std::size_t caps = 0;
        std::size_t caps_off = 0;
        double worst_ms = 0;
        // roadjoins' cost over the pack's tiles (cost_of's a tile)
        struct Cost {
            std::size_t tiles = 0;
            std::array<std::size_t, 2> triangles{}; // the renders', the app's map's
            std::array<std::size_t, 2> points{};
            std::size_t cap_words = 0;
            std::size_t copy_words = 0;
            std::size_t most_copy_words = 0;
            std::array<std::int32_t, 2> most_at{}; // that tile's west and south
            double ms = 0;                         // stage T's, every tile built and packed
        } cost;
        for (const tl::ChunkRef& c : pack->chunks().level(head.levels.front())) {
            arena.reset();
            auto tile = pack->decode(c, zstd, decoder, arena, raw, scratch);
            ATLAS_REQUIRE(tile.has_value(), "the tile decodes");
            const geo::P2 origin{.x = head.frame.x(tile->header.west), .z = head.frame.z(tile->header.south)};
            const auto t0 = std::chrono::steady_clock::now();
            const geo::GroundTile g = geo::build_ground(*tile, head, style, 7, origin);
            const geo::GroundGpu gpu = geo::pack(g);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            worst_ms = std::max(worst_ms, ms);
            cost.ms += ms;
            fills += g.fills.size();
            strokes += g.strokes.size();
            REQUIRE(gpu.fills.count == g.fills.size());
            const std::vector<geo::P2> v = vertices_of(gpu, g);
            // each vertex's third word names its fill, geo::vertex_first on each fill's first vertex alone
            std::uint32_t at = 0;
            for (std::uint32_t f = 0; f < g.fills.size(); ++f) {
                for (std::uint32_t k = 0; k < g.fills[f].count; ++k, ++at) {
                    const std::uint32_t word = gpu.ground[gpu.vertices.first + (3 * at) + 2];
                    if ((word & geo::vertex_fill) != f || ((word & geo::vertex_first) != 0) != (k == 0)) ++misnamed;
                }
            }
            // every vertex names its fill; the triangles of each fill cover its ring's area
            std::vector<double> covered(g.fills.size(), 0.0);
            for (const geo::Words draw : {gpu.above, gpu.below, gpu.canopy}) {
                for (std::uint32_t t = 0; t < draw.count; t += 3) {
                    const std::uint32_t a = gpu.ground[draw.first + t];
                    const std::uint32_t f = gpu.ground[gpu.vertices.first + (3 * a) + 2] & geo::vertex_fill;
                    covered[f] +=
                        std::abs(area2(v[a], v[gpu.ground[draw.first + t + 1]], v[gpu.ground[draw.first + t + 2]])) / 2;
                }
            }
            const TileCost tc = cost_of(g, gpu);
            ++cost.tiles;
            for (std::size_t m = 0; m < 2; ++m) {
                cost.triangles.at(m) += tc.triangles.at(m);
                cost.points.at(m) += tc.points.at(m);
            }
            cost.cap_words += tc.cap_words;
            cost.copy_words += tc.copy_words;
            if (tc.copy_words > cost.most_copy_words) {
                cost.most_copy_words = tc.copy_words;
                cost.most_at = {tile->header.west, tile->header.south};
            }
            std::vector<double> wound(g.fills.size(), 0.0);
            for (std::uint32_t t = 0; t < gpu.fans.count; t += 3) {
                const std::uint32_t a = gpu.ground[gpu.fans.first + t];
                const std::uint32_t f = gpu.ground[gpu.vertices.first + (3 * a) + 2] & geo::vertex_fill;
                wound[f] +=
                    area2(v[a], v[gpu.ground[gpu.fans.first + t + 1]], v[gpu.ground[gpu.fans.first + t + 2]]) / 2;
            }
            for (std::size_t f = 0; f < g.fills.size(); ++f) {
                const geo::Fill& fill = g.fills[f];
                const std::span<const geo::P2> ring(g.points.data() + fill.first, fill.count);
                double a = std::abs(geo::signed_area(ring));
                if (fill.shown == geo::Shown::app && fill.with) {
                    // a way's cap, whose ring crosses itself at its node: its triangles cover the gap between the two
                    // ways' ends, from the node to its rim, and as much again over its own way (to what the vertices'
                    // floats leave of a triangle as long as the way is wide)
                    const geo::P2 node = middle_of(ring.front(), ring.back());
                    const std::size_t places = ring.size() / 2;
                    std::vector<geo::P2> gap(ring.begin(), ring.begin() + static_cast<std::ptrdiff_t>(places));
                    gap.push_back(node);
                    a = 2 * std::abs(geo::signed_area(gap));
                    ++caps;
                    const double least = 2e-4 * static_cast<double>(places) * length_of(ring.front(), node);
                    if (std::abs(covered[f] - a) > least) ++caps_off;
                }
                if (fill.kind == geo::FillKind::water) {
                    // the fan's signed areas sum to the piece's, turned as wound turns it
                    const double want = fill.hole ? -a : a;
                    if (std::abs(wound[f] - want) > 1e-3 * std::max(1.0, a)) ++water_off;
                    continue;
                }
                if (!fill.drawn) continue;
                // earcut's triangles cover a simple ring exactly; a ribbon's quads cover it where it does not fold
                if (std::abs(covered[f] - a) > 1e-3 * std::max(1.0, a)) ++uncovered;
            }
        }
        MESSAGE(
            std::string(name) << ": " << fills << " fills, " << strokes << " strokes; " << uncovered
                              << " fills whose triangles' area is not their ring's (folded ribbons, crossing rings), "
                              << caps_off << " of " << caps << " caps whose triangles are not their gap's, "
                              << water_off << " water pieces off; the slowest tile built and packed in " << worst_ms
                              << " ms");
        const auto tiles = static_cast<double>(std::max<std::size_t>(cost.tiles, 1));
        MESSAGE(std::format(
            "{} (roadjoins): {} tiles, stage T {:.2f} ms a tile; a tile's triangles {:.0f} in the renders' "
            "map, {:.0f} in the app's map; its strokes' points {:.0f} and {:.0f}; the app's map's own words a "
            "tile, its caps {:.0f} ({:.1f} KiB), its narrow lines' mitred copies {:.0f} ({:.1f} KiB), the "
            "most {} ({:.1f} KiB) at west {} south {}",
            name, cost.tiles, cost.ms / tiles, static_cast<double>(cost.triangles[0]) / tiles,
            static_cast<double>(cost.triangles[1]) / tiles, static_cast<double>(cost.points[0]) / tiles,
            static_cast<double>(cost.points[1]) / tiles, static_cast<double>(cost.cap_words) / tiles,
            kib(cost.cap_words) / tiles, static_cast<double>(cost.copy_words) / tiles, kib(cost.copy_words) / tiles,
            cost.most_copy_words, kib(cost.most_copy_words), cost.most_at[0], cost.most_at[1]));
        CHECK(water_off == 0);
        CHECK(misnamed == 0);
        CHECK(caps > 0);
        CHECK(caps_off == 0);
        CHECK(static_cast<double>(uncovered) < 0.02 * static_cast<double>(fills));
    }
}

TEST_CASE("ground: the shadows before the sun, and the vertex stage's swept hulls are the port's hulls") {
    // hand-made casters: a square prism, an L-shaped one (its hull fills the corner), a flat one (a line: its shadow
    // the hull of the line and its offset), a raised part, a tree
    atlas::sun::TileCasters c;
    auto solid = [&](std::initializer_list<geo::P2> pts, double h, double min) {
        for (const geo::P2& p : pts) {
            c.solids.x.push_back(p.x);
            c.solids.z.push_back(p.z);
        }
        c.solids.first.push_back(static_cast<std::uint32_t>(c.solids.x.size()));
        c.solids.h.push_back(h);
        c.solids.min.push_back(min);
        c.solids.source.push_back(atlas::sun::Source::building);
        c.solids.record.push_back(0);
    };
    solid({{.x = 0, .z = 0}, {.x = 10, .z = 0}, {.x = 10, .z = 10}, {.x = 0, .z = 10}}, 20, 0);
    solid({{.x = 20, .z = 0},
           {.x = 40, .z = 0},
           {.x = 40, .z = 8},
           {.x = 28, .z = 8},
           {.x = 28, .z = 20},
           {.x = 20, .z = 20}},
          15, 0);
    solid({{.x = 50, .z = 0}, {.x = 55, .z = 5}, {.x = 60, .z = 10}}, 6, 0);
    solid({{.x = 70, .z = 0}, {.x = 74, .z = 0}, {.x = 74, .z = 4}, {.x = 70, .z = 4}}, 12, 5);
    c.trees.x.push_back(90);
    c.trees.z.push_back(5);
    c.trees.h.push_back(10);
    c.trees.crown.push_back(6);
    c.trees.gy.push_back(0);
    geo::GroundTile g;
    geo::build_shadows(c, g);
    REQUIRE(g.shadows.size() == 5);
    CHECK(g.shadows[0].move == geo::ShadowMove::sweep);
    CHECK(g.shadows[0].count == 4);
    CHECK(g.shadows[1].count == 5); // the L's hull: its inner corner gone
    CHECK(g.shadows[2].count == 2); // the line's two ends
    CHECK(g.shadows[3].move == geo::ShadowMove::moved);
    CHECK(g.shadows[3].count == 4);
    CHECK(g.shadows[4].tree);
    CHECK(g.shadows[4].count == 16);
    CHECK(g.shadows[4].h == 7.0);
    CHECK(g.shadows[0].at == geo::P2{5, 5});
    for (const geo::Shadow& sh : g.shadows) {
        if (sh.move == geo::ShadowMove::sweep && sh.count > 2) {
            CHECK(geo::signed_area(std::span(g.shadow_points).subspan(sh.first, sh.count)) > 0);
        }
    }
    // packed: every triangle's three corners are one shadow's (a swept hull's count + 2, the others' count)
    const geo::GroundGpu gpu = geo::pack(g);
    REQUIRE(gpu.shadows.count == 5);
    REQUIRE(gpu.shadow_points.count == g.shadow_points.size());
    std::vector<std::uint32_t> triangles(g.shadows.size(), 0);
    for (std::uint32_t t = 0; t < gpu.shadow_draw.count; t += 3) {
        const std::uint32_t s = gpu.ground[gpu.shadow_draw.first + t] >> 16U;
        REQUIRE(s < g.shadows.size());
        const geo::Shadow& sh = g.shadows[s];
        for (std::uint32_t k = 0; k < 3; ++k) {
            const std::uint32_t id = gpu.ground[gpu.shadow_draw.first + t + k];
            CHECK((id >> 16U) == s);
            CHECK((id & 0xFFFFU) < sh.count + (sh.move == geo::ShadowMove::sweep ? 2U : 0U));
        }
        ++triangles[s];
    }
    CHECK(triangles[0] == 4);  // a swept hull: a fan over its count + 2 corners
    CHECK(triangles[2] == 2);  // the line's: a parallelogram
    CHECK(triangles[3] == 2);  // the raised square's earcut
    CHECK(triangles[4] == 14); // the crown's fan
}

TEST_CASE("ground: on every tile of the bundled packs, the swept hulls cover the port's hulls") {
    const std::string dir = atlas::test::environment("ATLAS_TILES_DIR");
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the real packs are not checked here");
        return;
    }
    // the sunny moment's sun (style/ThemeTest.cpp's), and a low one
    const double len = std::sqrt((0.5307 * 0.5307) + (0.2779 * 0.2779) + (0.8006 * 0.8006));
    const std::array<atlas::sun::Sun, 2> suns{
        {{.x = 0.5307 / len, .y = 0.2779 / len, .z = 0.8006 / len}, {.x = -0.9, .y = 0.08, .z = 0.2}}};
    for (const char* name : {"amsterdam", "grachten"}) {
        auto pack = atlas::test::open_pack((std::filesystem::path(dir) / (std::string(name) + ".atlas")).string());
        ATLAS_REQUIRE(pack.has_value(), "the pack opens");
        const tl::RenderHead& head = *pack->head();
        tl::Zstd zstd;
        tl::TileDecoder decoder;
        std::vector<std::byte> raw;
        std::vector<std::byte> scratch;
        atlas::Arena arena(4U << 20U, atlas::Growth::grows, "ground shadows test");
        std::size_t prisms = 0;
        std::size_t moved = 0;
        double worst = 0;      // metres a polygon's point lies outside the other's
        double worst_area = 0; // the areas' relative difference
        for (const tl::ChunkRef& ch : pack->chunks().level(head.levels.front())) {
            arena.reset();
            auto tile = pack->decode(ch, zstd, decoder, arena, raw, scratch);
            ATLAS_REQUIRE(tile.has_value(), "the tile decodes");
            const atlas::sun::TileCasters casters = atlas::sun::solids_of(*tile, head, 7);
            geo::GroundTile g;
            geo::build_shadows(casters, g);
            for (const atlas::sun::Sun& sun : suns) {
                const atlas::sun::TileShadows port = atlas::sun::shadows_of(casters.solids, casters.trees, sun, {});
                // the port's polygons by their caster
                for (std::uint32_t p = 0; p < port.size(); ++p) {
                    const std::span<const double> xs = port.xs(p);
                    const std::span<const double> zs = port.zs(p);
                    std::vector<geo::P2> theirs;
                    theirs.reserve(xs.size());
                    for (std::size_t k = 0; k < xs.size(); ++k) theirs.push_back({.x = xs[k], .z = zs[k]});
                    const bool tree = port.kind[p] == atlas::sun::ShadowKind::tree;
                    const auto it = std::ranges::find_if(
                        g.shadows, [&](const geo::Shadow& sh) { return sh.tree == tree && sh.owner == port.owner[p]; });
                    if (theirs.size() < 3) continue; // nothing the renders draw (cam.poly needs three points)
                    ATLAS_REQUIRE(it != g.shadows.end(), "every polygon the port casts has its shadow");
                    const geo::Shadow& sh = *it;
                    const geo::P2 d{.x = -sun.x / sun.y * sh.h, .z = -sun.z / sun.y * sh.h};
                    const std::span<const geo::P2> pts = std::span(g.shadow_points).subspan(sh.first, sh.count);
                    if (sh.move == geo::ShadowMove::moved) {
                        // moved whole: the same points, the offset added first or last
                        REQUIRE(theirs.size() == pts.size());
                        for (std::size_t k = 0; k < pts.size(); ++k) {
                            worst = std::max(worst, atlas::pymath::hypot(pts[k].x + d.x - theirs[k].x,
                                                                         pts[k].z + d.z - theirs[k].z));
                        }
                        ++moved;
                        continue;
                    }
                    // swept: the hull2 of the footprint and its moved top, within its millimetres
                    const std::vector<geo::P2> ours = swept(pts, d);
                    for (const geo::P2& q : theirs) worst = std::max(worst, outside(ours, q));
                    for (const geo::P2& q : ours) worst = std::max(worst, outside(theirs, q));
                    const double a = std::abs(geo::signed_area(theirs));
                    if (a > 1) worst_area = std::max(worst_area, std::abs(std::abs(geo::signed_area(ours)) - a) / a);
                    ++prisms;
                }
            }
        }
        MESSAGE(std::string(name) << ": " << prisms << " swept hulls and " << moved
                                  << " moved outlines and crowns against the port's for two suns; the worst point "
                                  << worst << " m outside the other's polygon, the worst area " << worst_area
                                  << " apart");
        CHECK(prisms > 1000);
        CHECK(worst < 2e-3); // hull2's millimetres
        CHECK(worst_area < 1e-3);
    }
}

TEST_CASE("ground: the Westerkerk's check, over the app's pack the core cuts, is the host build's") {
    const std::string westerkerk = atlas::test::westerkerk_core_pack();
    ATLAS_REQUIRE(!westerkerk.empty(), "the Westerkerk's pack is made");
    auto pack = atlas::test::open_pack(westerkerk);
    ATLAS_REQUIRE(pack.has_value(), "the pack opens");
    const auto t0 = std::chrono::steady_clock::now();
    const std::string line = geo::ground_line(*pack);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    MESSAGE(line << " in " << ms << " ms");
    (void)std::printf("%s (%.0f ms)\n", line.c_str(), ms); // NOLINT: the line CI's logs keep
    CHECK(line.ends_with(" ok"));
}
