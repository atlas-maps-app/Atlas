// The grid the water's thin edges sort a tile's banks by (geometry/Water.hpp's thin_edges): cells of thin_most over the
// tile's box, doubled until the grid holds at most most_tile_thin_cells cells and most_tile_thin_entries entries (each
// edge of a piece in every cell its box meets). A tile's box, whose header may be of any level, and its edges'
// lengths bound nothing else. A coarser grid measures the same widths: a box of a level 0 tile's extent and banks
// whose boxes would fill the grid many times over give the thin edges of the same pieces in a grid within both.
#include "geometry/Water.hpp"
#include "tests/base/require.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <numbers>
#include <span>
#include <vector>

namespace geo = atlas::geometry;

namespace {

/// Water pieces, turned as the stage turns them, one after another in the points.
struct Pieces {
    std::vector<geo::P2> points;
    std::vector<geo::ThinRing> rings;

    void add(std::vector<geo::P2> ring, bool hole, std::uint32_t fill) {
        geo::orient_water(ring, hole);
        rings.push_back({.first = static_cast<std::uint32_t>(points.size()),
                         .count = static_cast<std::uint32_t>(ring.size()),
                         .fill = fill});
        points.insert(points.end(), ring.begin(), ring.end());
    }
};

/// Whether two runs of thin edges are the same, field by field.
[[nodiscard]] bool same(std::span<const geo::ThinEdge> a, std::span<const geo::ThinEdge> b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const geo::ThinEdge& x = a[i];
        const geo::ThinEdge& y = b[i];
        if (!(x.a == y.a) || !(x.b == y.b) || x.ta != y.ta || x.tb != y.tb || x.fill != y.fill || x.other != y.other) {
            return false;
        }
    }
    return true;
}

/// The cells of a grid of `side` over an extent, as thin_edges counts them.
[[nodiscard]] double cells(double extent, double side) { return std::max(1.0, std::ceil(extent / side)); }

} // namespace

TEST_CASE("ground: the water's banks sort by cells of thin_most where the grid stays within its bounds") {
    Pieces p;
    // a ditch 6 m wide, a channel round an island, a lake: cells thin_most a side over an L12 tile's extent
    p.add({{100, 100}, {106, 100}, {106, 300}, {100, 300}}, false, 0);
    p.add({{500, 500}, {600, 500}, {600, 600}, {500, 600}}, false, 1);
    p.add({{506, 506}, {594, 506}, {594, 594}, {506, 594}}, true, 2);
    p.add({{3000, 3000}, {7000, 3000}, {7000, 7000}, {3000, 7000}}, false, 3);
    const geo::ThinGrid g = geo::thin_grid(p.points, p.rings, {.x = 0, .z = 0}, {.x = 8000, .z = 8000});
    CHECK(g.side == geo::thin_most);
    CHECK(g.cells == 200U * 200U);
    CHECK(g.entries > 0U);
    CHECK(g.entries <= geo::most_tile_thin_entries);
}

TEST_CASE("ground: a box whose grid of thin_most would pass most_tile_thin_cells sorts its banks by cells doubled "
          "until it holds at most that many, and measures the same") {
    Pieces p;
    // geometry_test's pieces away from the box's sides: a ditch, a channel round an island, a stepped canal, a basin
    // with an island along half its south bank
    p.add({{100, 100}, {106, 100}, {106, 300}, {100, 300}}, false, 0);
    p.add({{500, 500}, {600, 500}, {600, 600}, {500, 600}}, false, 1);
    p.add({{506, 506}, {594, 506}, {594, 594}, {506, 594}}, true, 2);
    p.add({{100, 700}, {140, 700}, {140, 712}, {120, 712}, {120, 706}, {100, 706}}, false, 3);
    p.add({{300, 800}, {340, 800}, {340, 812}, {300, 812}}, false, 4);
    p.add({{321, 806}, {339, 806}, {339, 810}, {321, 810}}, true, 5);
    const geo::P2 lo{.x = 0, .z = 0};
    const std::vector<geo::ThinEdge> small = geo::thin_edges(p.points, p.rings, lo, {.x = 1000, .z = 1000});
    ATLAS_REQUIRE(small.size() >= 12U);
    CHECK(geo::thin_grid(p.points, p.rings, lo, {.x = 1000, .z = 1000}).side == geo::thin_most);
    // a level 0 tile's extent, the earth's girth: some 10^12 cells of thin_most
    const double girth = 2.0 * std::numbers::pi * 6378137.0;
    const geo::P2 hi{.x = girth, .z = girth};
    ATLAS_REQUIRE(cells(girth, geo::thin_most) * cells(girth, geo::thin_most) > 1e12);
    const geo::ThinGrid g = geo::thin_grid(p.points, p.rings, lo, hi);
    CAPTURE(g.side);
    CAPTURE(g.cells);
    CHECK(g.side > geo::thin_most);
    CHECK(g.cells <= geo::most_tile_thin_cells);
    CHECK(cells(girth, g.side) * cells(girth, g.side) == static_cast<double>(g.cells));
    // the first doubling within the bound: half its side would pass it
    CHECK(cells(girth, g.side / 2) * cells(girth, g.side / 2) > static_cast<double>(geo::most_tile_thin_cells));
    CHECK(same(geo::thin_edges(p.points, p.rings, lo, hi), small));
}

TEST_CASE("ground: banks whose boxes would make more than most_tile_thin_entries entries sort by cells doubled until "
          "they make at most that many, and measure the same") {
    // canals 6 m wide (4.24 m across) running 45 degrees across an L11 tile's extent, 80 m apart along x, in bands
    // 1,950 m long: each long bank's box some 2,500 cells of thin_most, the canals' all together past the bound
    constexpr double side = 16'000;
    constexpr double length = 1'950;
    constexpr double apart = 80;
    const geo::P2 lo{.x = 0, .z = 0};
    const geo::P2 hi{.x = side, .z = side};
    Pieces all;
    std::vector<Pieces> each;
    double boxes = 0; // the entries the long banks would make in cells of thin_most
    for (int zi = 0; 10 + (zi * (length + 40)) + length + 10 <= side; ++zi) {
        const double z0 = 10 + (zi * (length + 40));
        for (int xi = 0; 10 + (xi * apart) + length + 6 + 10 <= side; ++xi) {
            const double x0 = 10 + (xi * apart);
            const auto fill = static_cast<std::uint32_t>(all.rings.size());
            const std::vector<geo::P2> ring = {
                {x0, z0}, {x0 + 6, z0}, {x0 + 6 + length, z0 + length}, {x0 + length, z0 + length}};
            all.add(ring, false, fill);
            each.emplace_back().add(ring, false, fill);
            const double n = (std::floor((x0 + length) / geo::thin_most) - std::floor(x0 / geo::thin_most) + 1) *
                             (std::floor((z0 + length) / geo::thin_most) - std::floor(z0 / geo::thin_most) + 1);
            boxes += 2 * n;
        }
    }
    INFO(std::format("{} canals, their long banks' boxes {} cells of thin_most, the bound {}", all.rings.size(), boxes,
                     geo::most_tile_thin_entries));
    ATLAS_REQUIRE(boxes > 1.5 * static_cast<double>(geo::most_tile_thin_entries));
    ATLAS_REQUIRE(cells(side, geo::thin_most) * cells(side, geo::thin_most) <= geo::most_tile_thin_cells);
    const geo::ThinGrid g = geo::thin_grid(all.points, all.rings, lo, hi);
    CAPTURE(g.side);
    CAPTURE(g.entries);
    CHECK(g.side > geo::thin_most);
    CHECK(g.entries <= geo::most_tile_thin_entries);
    // each canal alone sorts by cells of thin_most, and its thin edges are those it has among all of them
    const std::vector<geo::ThinEdge> thin = geo::thin_edges(all.points, all.rings, lo, hi);
    std::vector<geo::ThinEdge> alone;
    for (const Pieces& c : each) {
        ATLAS_REQUIRE(geo::thin_grid(c.points, c.rings, lo, hi).side == geo::thin_most);
        const std::vector<geo::ThinEdge> t = geo::thin_edges(c.points, c.rings, lo, hi);
        alone.insert(alone.end(), t.begin(), t.end());
    }
    CHECK(same(thin, alone));
    // its long banks kept whole, 6 / sqrt 2 across
    std::size_t across = 0;
    for (const geo::ThinEdge& t : thin) {
        if (std::abs(t.ta - (6 / std::numbers::sqrt2)) < 1e-9 && std::abs(t.tb - (6 / std::numbers::sqrt2)) < 1e-9) {
            ++across;
        }
    }
    CHECK(across == 2 * all.rings.size());
}

TEST_CASE("ground: a tile of more one-cell banks than most_tile_thin_entries keeps its cells of thin_most: 2^18 + 4 "
          "banks sort as 2^18 - 4 do") {
    // squares 2 m a side, each inside a cell of thin_most of its own, 256 cells a row: an entry a bank in any cells, so
    // past the bound no coarser cells hold the tile within it
    const auto grid_of = [](std::size_t squares) {
        Pieces p;
        for (std::size_t k = 0; k < squares; ++k) {
            const std::size_t row = k / 256;
            const double x = (static_cast<double>(k % 256) * geo::thin_most) + 10.0;
            const double z = (static_cast<double>(row) * geo::thin_most) + 10.0;
            p.add({{x, z}, {x + 2, z}, {x + 2, z + 2}, {x, z + 2}}, false, static_cast<std::uint32_t>(k));
        }
        const double side = 256 * geo::thin_most;
        return geo::thin_grid(p.points, p.rings, {.x = 0, .z = 0}, {.x = side, .z = side + geo::thin_most});
    };
    constexpr std::size_t quarter = geo::most_tile_thin_entries / 4;
    const geo::ThinGrid under = grid_of(quarter - 1);
    const geo::ThinGrid past = grid_of(quarter + 1);
    MESSAGE(
        std::format("2^18 - 4 banks: cells {} m, {} of them, {} entries; 2^18 + 4: cells {} m, {} of them, {} entries",
                    under.side, under.cells, under.entries, past.side, past.cells, past.entries));
    ATLAS_REQUIRE(under.side == geo::thin_most);
    CHECK(past.side == geo::thin_most);
    CHECK(past.entries == 4 * (quarter + 1));
}
