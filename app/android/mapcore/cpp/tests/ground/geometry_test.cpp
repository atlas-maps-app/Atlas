// The ground's stage T (geometry/Ground.hpp, Ribbons.hpp, Water.hpp; plan-vector K9): the port's ribbons, offset lines
// and dashes on hand-made lines, the water's turn and fans, and on the bundled packs (ATLAS_TILES_DIR) every tile's
// ground built and packed: each fill's triangles cover its ring's area (the ribbons' quads and the rings' earcut), the
// water's fans count each piece's winding, every record names its fill, and a dense tile builds within stage T's time.
#include "base/pymath/PyMath.hpp"
#include "geometry/Ground.hpp"
#include "geometry/Ribbons.hpp"
#include "geometry/Water.hpp"
#include "sun/Hulls.hpp"
#include "sun/Samples.hpp"
#include "tests/base/require.hpp"
#include "tests/load/westerkerk.hpp"
#include "tests/tiles/support.hpp"
#include "tiles/Container.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <numbers>
#include <span>
#include <string>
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
    const double l = std::hypot(b.x - a.x, b.z - a.z);
    return {.x = -(b.z - a.z) / l, .z = (b.x - a.x) / l};
}

/// The signed distance of p from the line through a and b, positive on its left normal's side.
double side_of(const geo::P2& p, const geo::P2& a, const geo::P2& b) {
    const geo::P2 n = normal_of(a, b);
    return ((p.x - a.x) * n.x) + ((p.z - a.z) * n.z);
}

double length_of(const geo::P2& a, const geo::P2& b) { return std::hypot(b.x - a.x, b.z - a.z); }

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
        CHECK(std::hypot(dx, dz) == doctest::Approx(std::sqrt(0.5)).epsilon(1e-12));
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
        pts.push_back({.x = 12 * std::sin(a), .z = 12 - (12 * std::cos(a))});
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
        const std::vector<geo::P2> pts{{0, 0}, {10, 0}, {10 + (second * std::cos(turn)), second * std::sin(turn)}};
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
        double worst_ms = 0;
        for (const tl::ChunkRef& c : pack->chunks().level(head.levels.front())) {
            arena.reset();
            auto tile = pack->decode(c, zstd, decoder, arena, raw, scratch);
            ATLAS_REQUIRE(tile.has_value(), "the tile decodes");
            const geo::P2 origin{.x = head.frame.x(tile->header.west), .z = head.frame.z(tile->header.south)};
            const auto t0 = std::chrono::steady_clock::now();
            const geo::GroundTile g = geo::build_ground(*tile, head, style, 7, origin);
            const geo::GroundGpu gpu = geo::pack(g);
            worst_ms = std::max(
                worst_ms, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            fills += g.fills.size();
            strokes += g.strokes.size();
            REQUIRE(gpu.fills.count == g.fills.size());
            const std::vector<geo::P2> v = vertices_of(gpu, g);
            // every vertex names its fill; the triangles of each fill cover its ring's area
            std::vector<double> covered(g.fills.size(), 0.0);
            for (const geo::Words draw : {gpu.above, gpu.below, gpu.canopy}) {
                for (std::uint32_t t = 0; t < draw.count; t += 3) {
                    const std::uint32_t a = gpu.ground[draw.first + t];
                    const std::uint32_t f = gpu.ground[gpu.vertices.first + (3 * a) + 2];
                    covered[f] +=
                        std::abs(area2(v[a], v[gpu.ground[draw.first + t + 1]], v[gpu.ground[draw.first + t + 2]])) / 2;
                }
            }
            std::vector<double> wound(g.fills.size(), 0.0);
            for (std::uint32_t t = 0; t < gpu.fans.count; t += 3) {
                const std::uint32_t a = gpu.ground[gpu.fans.first + t];
                const std::uint32_t f = gpu.ground[gpu.vertices.first + (3 * a) + 2];
                wound[f] +=
                    area2(v[a], v[gpu.ground[gpu.fans.first + t + 1]], v[gpu.ground[gpu.fans.first + t + 2]]) / 2;
            }
            for (std::size_t f = 0; f < g.fills.size(); ++f) {
                const geo::Fill& fill = g.fills[f];
                const std::span<const geo::P2> ring(g.points.data() + fill.first, fill.count);
                const double a = std::abs(geo::signed_area(ring));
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
                              << water_off << " water pieces off; the slowest tile built and packed in " << worst_ms
                              << " ms");
        CHECK(water_off == 0);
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
