// The shadows' grid and march (sun/Grid.hpp, sun/Shadows.hpp): the port's cell keys and floors, its even-odd rule, the
// grid's cells against every solid's box, and the march against a march that tests every solid at every step, over
// scenes drawn from PyRandom, in cells of cell_size and in the coarser cells a grid takes past most_tile_grid_pairs
// (a solid 2,000 km across among them); and the sun's check, which holds the march and hull2 to the port's own Shadows
// on every host (MT/sun/SunParityTest.kt computes the expected hash with the port).
#include "base/pymath/PyMath.hpp"
#include "base/pymath/PyRandom.hpp"
#include "sun/Buckets.hpp"
#include "sun/Grid.hpp"
#include "sun/Shadows.hpp"
#include "tests/base/require.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <string>
#include <vector>

namespace {

using namespace atlas::sun;
namespace pm = atlas::pymath;

/// A solid drawn for a scene: its footprint and height.
struct Drawn {
    std::vector<double> x;
    std::vector<double> z;
    double h = 0.0;
};

std::vector<Drawn> draw(pm::PyRandom& rnd, int n, double extent) {
    std::vector<Drawn> out;
    for (int k = 0; k < n; ++k) {
        const double cx = rnd.uniform(-extent, extent);
        const double cz = rnd.uniform(-extent, extent);
        const int nv = 3 + static_cast<int>(rnd.random() * 7);
        const double r = rnd.uniform(2.0, 30.0);
        Drawn d;
        d.h = rnd.uniform(2.0, 70.0);
        for (int i = 0; i < nv; ++i) {
            const double a = (((2 * pm::pi) * i) / nv) + rnd.uniform(-0.3, 0.3);
            const double rr = r * rnd.uniform(0.4, 1.0);
            d.x.push_back(cx + (rr * pm::cos(a)));
            d.z.push_back(cz + (rr * pm::sin(a)));
        }
        out.push_back(std::move(d));
    }
    return out;
}

/// Shadows.lit with every solid tested at every step: the grid only narrows which are tested.
bool brute(const std::vector<Drawn>& solids, double maxh, const Sun& sun, double px, double py, double pz,
           PrismId skip) {
    if (sun.y <= 0) return false;
    const double tmax = pm::min(reach, (maxh - py) / sun.y);
    double t = 0.8;
    while (t < tmax) {
        const double x = px + (sun.x * t);
        const double y = py + (sun.y * t);
        const double z = pz + (sun.z * t);
        for (std::size_t k = 0; k < solids.size(); ++k) {
            if (k == skip || y > solids[k].h) continue;
            std::vector<double> xz;
            for (std::size_t i = 0; i < solids[k].x.size(); ++i) {
                xz.push_back(solids[k].x[i]);
                xz.push_back(solids[k].z[i]);
            }
            if (inside(x, z, xz)) return false;
        }
        t += 1.6;
    }
    return true;
}

} // namespace

TEST_CASE("sun: cells are the port's floors and GridMap keys") {
    CHECK(cell_of(0.0) == 0);
    CHECK(cell_of(15.999) == 0);
    CHECK(cell_of(16.0) == 1);
    CHECK(cell_of(-0.0) == 0);
    CHECK(cell_of(-1e-9) == -1);
    CHECK(cell_of(-16.0) == -1);
    CHECK(cell_of(-16.000001) == -2);
    CHECK(cell_key(0, 0) == 0);
    CHECK(cell_key(1, 2) == 0x0000'0001'0000'0002ULL);
    CHECK(cell_key(-1, 2) == 0xFFFF'FFFF'0000'0002ULL);
    CHECK(cell_key(3, -1) == 0x0000'0003'FFFF'FFFFULL); // (i shl 32) xor (j and 0xffffffff)
    CHECK(cell_key(-2, -3) == 0xFFFF'FFFE'FFFF'FFFDULL);
}

TEST_CASE("sun: the even-odd rule over a footprint") {
    // a square, and a U whose notch is outside
    const std::vector<double> square{0, 0, 10, 0, 10, 10, 0, 10};
    CHECK(inside(5, 5, square));
    CHECK(!inside(11, 5, square));
    CHECK(!inside(5, -0.1, square));
    const std::vector<double> u{0, 0, 30, 0, 30, 20, 20, 20, 20, 10, 10, 10, 10, 20, 0, 20};
    CHECK(inside(5, 15, u));
    CHECK(!inside(15, 15, u));
    CHECK(inside(15, 5, u));
}

TEST_CASE("sun: every solid is in the cells its box covers, and only there") {
    pm::PyRandom rnd(7);
    const std::vector<Drawn> solids = draw(rnd, 300, 400.0);
    Grid::Builder b;
    for (const Drawn& d : solids) (void)b.add(d.x, d.z, d.h);
    CHECK(b.size() == solids.size());
    const double maxh = b.maxh();
    const Grid g = std::move(b).build(maxh);
    CHECK(g.maxh() == maxh);
    std::size_t entries = 0;
    for (std::int64_t i = -30; i <= 30; ++i) {
        for (std::int64_t j = -30; j <= 30; ++j) {
            std::vector<PrismId> want;
            for (std::size_t k = 0; k < solids.size(); ++k) {
                double x0 = solids[k].x[0];
                double x1 = x0;
                double z0 = solids[k].z[0];
                double z1 = z0;
                for (std::size_t v = 1; v < solids[k].x.size(); ++v) {
                    x0 = pm::min(x0, solids[k].x[v]);
                    x1 = pm::max(x1, solids[k].x[v]);
                    z0 = pm::min(z0, solids[k].z[v]);
                    z1 = pm::max(z1, solids[k].z[v]);
                }
                if (cell_of(x0) <= i && i <= cell_of(x1) && cell_of(z0) <= j && j <= cell_of(z1)) {
                    want.push_back(static_cast<PrismId>(k));
                }
            }
            std::vector<PrismId> got;
            for (const CellEntry& e : g.cell(cell_key(i, j))) {
                got.push_back(e.id);
                CHECK(e.h == solids[e.id].h);
            }
            CHECK(got == want); // each cell's solids in their order
            entries += got.size();
        }
    }
    CHECK(entries > 0);
    CHECK(g.cell(cell_key(1000, 1000)).empty());
}

TEST_CASE("sun: the march through the grid answers as a march that tests every solid") {
    pm::PyRandom rnd(2026);
    const std::vector<Drawn> solids = draw(rnd, 250, 250.0);
    Grid::Builder b;
    for (const Drawn& d : solids) (void)b.add(d.x, d.z, d.h);
    const double maxh = b.maxh();
    const Grid g = std::move(b).build(maxh);
    std::size_t lit_count = 0;
    std::size_t n = 0;
    MarchCount count;
    for (const auto& [az, el] :
         std::array<std::array<double, 2>, 4>{{{140.0, 30.0}, {230.0, 8.0}, {60.0, 60.0}, {0.0, 1.0}}}) {
        const Sun sun = sun_vector(az, el);
        for (int i = 0; i < 1500; ++i) {
            const double x = rnd.uniform(-260.0, 260.0);
            const double y = rnd.uniform(0.0, 40.0);
            const double z = rnd.uniform(-260.0, 260.0);
            const PrismId skip = rnd.random() < 0.3 ? static_cast<PrismId>(rnd.random() * 250) : no_prism;
            const bool a = lit(g, sun, x, y, z, skip);
            CHECK(a == brute(solids, maxh, sun, x, y, z, skip));
            CHECK(a == lit_counted(g, sun, x, y, z, skip, count));
            lit_count += a ? 1 : 0;
            ++n;
        }
    }
    MESSAGE(lit_count, " of ", n, " lit; ", count.steps, " steps, ", count.cells, " cells, ", count.tests,
            " footprints");
    CHECK(lit_count > n / 10);
    CHECK(lit_count < n);
}

TEST_CASE("sun: a march leaves out the building it is skipped for, and nothing marches with the sun down") {
    Grid::Builder b;
    const std::vector<double> x{0, 10, 10, 0};
    const std::vector<double> z{0, 0, 10, 10};
    const PrismId own = b.add(x, z, 20.0);
    const Grid g = std::move(b).build(20.0);
    const Sun high = sun_vector(180.0, 45.0);
    CHECK(!lit(g, high, 5, 1, 5));     // inside its own building
    CHECK(lit(g, high, 5, 1, 5, own)); // its own building left out
    CHECK(lit(g, high, 5, 25, 5));     // above every top: no step at all
    CHECK(!lit(g, Sun{.x = 0.0, .y = -1.0, .z = 0.0}, 50, 1, 50));
    const Grid empty = Grid::Builder{}.build(0.0);
    CHECK(lit(empty, high, 0, 0, 0));
}

TEST_CASE("sun: the sun's check is the port's") {
    const std::uint64_t h = march_check();
    const std::string line = march_check_line();
    MESSAGE(line);
    (void)std::printf("%s\n", line.c_str()); // NOLINT: the line CI's logs keep
    CHECK(h == march_check_expected);
    CHECK(line.ends_with(" ok"));
    CHECK(march_check() == h);
}

namespace {

/// A solid's box as Index's init writes it: min x, max x, min z, max z.
std::array<double, 4> box_of(const Drawn& d) {
    std::array<double, 4> b{d.x[0], d.x[0], d.z[0], d.z[0]};
    for (std::size_t v = 1; v < d.x.size(); ++v) {
        b[0] = pm::min(b[0], d.x[v]);
        b[1] = pm::max(b[1], d.x[v]);
        b[2] = pm::min(b[2], d.z[v]);
        b[3] = pm::max(b[3], d.z[v]);
    }
    return b;
}

/// The pairs the solids make in cells of cell_size * 2^s, each in every cell its box covers.
std::uint64_t pairs_at(const std::vector<Drawn>& solids, unsigned s) {
    std::uint64_t n = 0;
    for (const Drawn& d : solids) {
        const std::array<double, 4> b = box_of(d);
        n += static_cast<std::uint64_t>(((cell_of(b[1]) >> s) - (cell_of(b[0]) >> s)) + 1) *
             static_cast<std::uint64_t>(((cell_of(b[3]) >> s) - (cell_of(b[2]) >> s)) + 1);
    }
    return n;
}

/// The march through `g` against the march that tests every solid, from points drawn over [-extent, extent].
void marches_as_brute(const Grid& g, const std::vector<Drawn>& solids, pm::PyRandom& rnd, double extent) {
    std::size_t lit_count = 0;
    std::size_t n = 0;
    for (const auto& [az, el] : std::array<std::array<double, 2>, 3>{{{140.0, 30.0}, {230.0, 8.0}, {60.0, 60.0}}}) {
        const Sun sun = sun_vector(az, el);
        for (int i = 0; i < 800; ++i) {
            const double x = rnd.uniform(-extent, extent);
            const double y = rnd.uniform(0.0, 40.0);
            const double z = rnd.uniform(-extent, extent);
            const PrismId skip =
                rnd.random() < 0.3 ? static_cast<PrismId>(rnd.random() * static_cast<double>(solids.size())) : no_prism;
            const bool a = lit(g, sun, x, y, z, skip);
            CHECK(a == brute(solids, g.maxh(), sun, x, y, z, skip));
            lit_count += a ? 1 : 0;
            ++n;
        }
    }
    CHECK(lit_count > n / 10);
    CHECK(lit_count < n);
}

} // namespace

TEST_CASE("sun: a grid whose solids would make more pairs than its bound takes cells of cell_size * 2^s for the least "
          "s within it, each solid in the cells its box covers there, and the march answers the same") {
    pm::PyRandom rnd(7);
    const std::vector<Drawn> solids = draw(rnd, 300, 400.0);
    constexpr std::uint64_t most = 600;
    ATLAS_REQUIRE(pairs_at(solids, 0) > most);
    Grid::Builder b;
    for (const Drawn& d : solids) (void)b.add(d.x, d.z, d.h);
    const double maxh = b.maxh();
    const Grid g = std::move(b).build(maxh, most);
    const unsigned s = g.shift();
    CAPTURE(s);
    ATLAS_REQUIRE(s > 0);
    CHECK(pairs_at(solids, s) <= most);
    CHECK(pairs_at(solids, s - 1) > most);
    CHECK(g.entries() == pairs_at(solids, s));
    // each cell of the coarser grid lists the solids whose boxes cover it, in their order
    const std::int64_t far = (cell_of(500.0) >> s) + 1;
    for (std::int64_t i = -far; i <= far; ++i) {
        for (std::int64_t j = -far; j <= far; ++j) {
            std::vector<PrismId> want;
            for (std::size_t k = 0; k < solids.size(); ++k) {
                const std::array<double, 4> bx = box_of(solids[k]);
                if ((cell_of(bx[0]) >> s) <= i && i <= (cell_of(bx[1]) >> s) && (cell_of(bx[2]) >> s) <= j &&
                    j <= (cell_of(bx[3]) >> s)) {
                    want.push_back(static_cast<PrismId>(k));
                }
            }
            std::vector<PrismId> got;
            for (const CellEntry& e : g.cell(cell_key(i, j))) got.push_back(e.id);
            CHECK(got == want);
        }
    }
    // a point's key is its cell's in the coarser grid
    CHECK(g.key_of(-0.5, 17.0) == cell_key(std::int64_t{-1} >> s, std::int64_t{1} >> s));
    marches_as_brute(g, solids, rnd, 420.0);
}

TEST_CASE("sun: a solid 2,000 km across takes the grid's cells to the least size within most_tile_grid_pairs, and the "
          "march answers the same") {
    pm::PyRandom rnd(2026);
    std::vector<Drawn> solids = draw(rnd, 250, 250.0);
    // a footprint 2,000 km across, 3 m tall: some 1.6 * 10^10 pairs in cells of cell_size
    solids.push_back({.x = {-1e6, 1e6, 1e6, -1e6}, .z = {-1e6, -1e6, 1e6, 1e6}, .h = 3.0});
    ATLAS_REQUIRE(pairs_at(solids, 0) > std::uint64_t{10'000'000'000});
    Grid::Builder b;
    for (const Drawn& d : solids) (void)b.add(d.x, d.z, d.h);
    const double maxh = b.maxh();
    const Grid g = std::move(b).build(maxh);
    const unsigned s = g.shift();
    CAPTURE(s);
    ATLAS_REQUIRE(s > 0);
    CHECK(g.entries() == pairs_at(solids, s));
    CHECK(g.entries() <= most_tile_grid_pairs);
    CHECK(pairs_at(solids, s - 1) > most_tile_grid_pairs);
    marches_as_brute(g, solids, rnd, 260.0);
}

TEST_CASE("sun: a tile of more one-cell solids than most_tile_grid_pairs keeps its cells: 2^19 + 1 of them take a "
          "shift within one of 2^19 - 1's, and are built and marched in time near their size") {
    // triangles 4 m a side, each inside a cell of cell_size of its own, 1,024 cells a row: a pair a solid at any shift,
    // so past the bound no coarser cells hold the tile within it
    struct Made {
        unsigned shift = 0;
        std::uint64_t entries = 0;
        std::size_t widest = 0; // the most solids a march's first cell lists
        double build_ms = 0;
        double march_ms = 0;
    };
    const auto made = [](std::uint64_t n) {
        using clock = std::chrono::steady_clock;
        const auto t0 = clock::now();
        Grid::Builder b;
        for (std::uint64_t k = 0; k < n; ++k) {
            const std::uint64_t row = k / 1024;
            const double x = (static_cast<double>(k % 1024) * cell_size) + 6.0;
            const double z = (static_cast<double>(row) * cell_size) + 6.0;
            const std::array<double, 3> xs{x, x + 4.0, x};
            const std::array<double, 3> zs{z, z, z + 4.0};
            (void)b.add(xs, zs, 12.0);
        }
        const double maxh = b.maxh();
        const Grid g = std::move(b).build(maxh);
        const auto t1 = clock::now();
        // 128 marches from points among the solids, the sun low in the south-east: some 20 steps each
        Made m{.shift = g.shift(), .entries = g.entries()};
        pm::PyRandom rnd(19);
        const Sun sun = sun_vector(140.0, 20.0);
        const std::uint64_t full_rows = n / 1024;
        const double rows = static_cast<double>(full_rows) * cell_size;
        std::size_t lit_count = 0;
        for (int i = 0; i < 128; ++i) {
            const double x = rnd.uniform(0.0, 1024.0 * cell_size);
            const double z = rnd.uniform(0.0, rows);
            m.widest = std::max(m.widest, g.cell(g.key_of(x, z)).size());
            lit_count += lit(g, sun, x, 1.0, z) ? 1 : 0;
        }
        const auto t2 = clock::now();
        m.build_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        m.march_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
        CHECK(lit_count < 128U);
        return m;
    };
    const Made under = made(most_tile_grid_pairs - 1);
    const Made past = made(most_tile_grid_pairs + 1);
    MESSAGE(std::format("2^19 - 1 solids: shift {}, {} entries, a march's cell {} at most, built in {:.1f} ms, 128 "
                        "marches in {:.1f} ms; 2^19 + 1: shift {}, {} entries, {} at most, {:.1f} ms, {:.1f} ms",
                        under.shift, under.entries, under.widest, under.build_ms, under.march_ms, past.shift,
                        past.entries, past.widest, past.build_ms, past.march_ms));
    ATLAS_REQUIRE(under.shift == 0);
    CHECK(past.shift <= under.shift + 1);
    CHECK(past.entries == most_tile_grid_pairs + 1);
    CHECK(past.widest <= 4U);
    CHECK(past.build_ms < (4.0 * under.build_ms) + 100.0);
    CHECK(past.march_ms < (4.0 * under.march_ms) + 100.0);
}

TEST_CASE("sun: each tile's solids make their pairs apart, the grid's cells coarser only where one tile's pass the "
          "bound") {
    pm::PyRandom rnd(11);
    const std::vector<Drawn> solids = draw(rnd, 200, 300.0);
    const std::uint64_t one = pairs_at(solids, 0);
    // the same solids twice as two tiles: each within `one`, the grid's cells cell_size
    Grid::Builder two;
    for (const Drawn& d : solids) (void)two.add(d.x, d.z, d.h);
    two.part();
    for (const Drawn& d : solids) (void)two.add(d.x, d.z, d.h);
    const double maxh = two.maxh();
    const Grid apart = std::move(two).build(maxh, one);
    CHECK(apart.shift() == 0);
    CHECK(apart.entries() == 2 * one);
    // as one tile they pass it
    Grid::Builder whole;
    for (int k = 0; k < 2; ++k) {
        for (const Drawn& d : solids) (void)whole.add(d.x, d.z, d.h);
    }
    const Grid together = std::move(whole).build(maxh, one);
    CHECK(together.shift() > 0);
    CHECK(together.entries() <= one);
}
