// The bounds of a world tile's pieces (scene/WorldTiles.hpp's most_tile_world_triangles and most_tile_world_segments):
// stage T cuts each triangle and segment to its level's length, and only the tile's coordinates bound their lengths
// (a triangle's pieces grow as the square of its edges', up to 4^16 a triangle). A feature's pieces are counted before
// any is made; a feature that would take the tile past its bound, and every one after it of its kind, is left out
// whole. A fill across the whole world and a river around it many times among small ones, at L11; fills that make
// the triangles' bound to the last.
#include "scene/WorldTiles.hpp"
#include "tests/base/require.hpp"
#include "tests/tiles/support.hpp"
#include "tests/tiles/world_support.hpp"
#include "tiles/Payload.hpp"
#include "tiles/layers/Ground.hpp"
#include "tiles/layers/Lines.hpp"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <vector>

namespace {

using namespace atlas::tiles;
using atlas::test::LayerBytes;
using atlas::test::Ring;
using atlas::test::TileBytes;

/// Amsterdam's L11 world tile, 11/1052/673: its cells some 4.9 km a side, its level's length 12.4 km.
constexpr std::uint8_t z = 11;
constexpr std::uint32_t x = 1052;
constexpr std::uint32_t y = 673;

/// A world tile whose land is `fills` (each a feature in cell 0) and whose rivers are `rivers` (each in cell 0).
TileBytes tile_of(const std::vector<Ring>& fills, const std::vector<Ring>& rivers) {
    TileBytes t;
    t.level = z;
    t.n = 4;
    t.x = x;
    t.y = y;
    LayerBytes ground{.id = static_cast<std::uint8_t>(LayerId::ground)};
    atlas::test::Sink source;
    atlas::test::Sink order;
    atlas::test::Sink kind;
    for (std::size_t i = 0; i < fills.size(); ++i) {
        ground.cells.push_back(0);
        source.u8(ground::source_land_base);
        order.varz(i == 0 ? 0 : 1);
        kind.varu(t.string("land") + 1U);
    }
    ground.columns = {{"source", Codec::u8, source.bytes},
                      {"index", Codec::delta, order.bytes},
                      {"ring", Codec::geom, atlas::test::columns::geom(fills)},
                      {"kind", Codec::str, kind.bytes}};
    LayerBytes line{.id = static_cast<std::uint8_t>(LayerId::line)};
    atlas::test::Sink line_source;
    atlas::test::Sink line_index;
    for (std::size_t i = 0; i < rivers.size(); ++i) {
        line.cells.push_back(0);
        line_source.u8(10); // the world's rivers
        line_index.varz(i == 0 ? 0 : 1);
    }
    line.columns = {{"source", Codec::u8, line_source.bytes},
                    {"index", Codec::delta, line_index.bytes},
                    {"line", Codec::geom, atlas::test::columns::geom(rivers)}};
    if (!fills.empty()) t.layers.push_back(ground);
    if (!rivers.empty()) t.layers.push_back(line);
    return t;
}

/// The world geometry of `t`.
atlas::scene::WorldGeometry built(TileBytes t) {
    atlas::Arena arena(1U << 20U, atlas::Growth::grows, "world bounds test");
    TileDecoder decoder;
    const auto raw = t.encode();
    auto decoded = decoder.decode(raw, arena);
    ATLAS_REQUIRE_OR_RETURN({}, decoded.has_value(), describe(decoded.error()));
    return atlas::scene::build_world_geometry(*decoded, nullptr);
}

/// The tile's first cell, a quad 4.9 km a side: two triangles, neither cut.
Ring small_fill() {
    TileBytes t;
    t.level = z;
    t.n = 4;
    t.x = x;
    t.y = y;
    TileHeader h;
    h.cells_per_side = 4;
    const auto box = t.grid_box();
    h.south = box[0];
    h.west = box[1];
    h.north = box[2];
    h.east = box[3];
    const auto b = atlas::test::cell_box(h, 0);
    return {.lat = {b[0], b[0], b[2], b[2]}, .lon = {b[1], b[3], b[3], b[1]}, .keep = {}};
}

/// A river of `n` reaches along the equator from 179° W to 179° E and back, each 39,853 km: 4,096 pieces a reach at
/// L11. With n = 0, one reach of 100 m.
Ring river(std::size_t n) {
    Ring r;
    if (n == 0) return {.lat = {0, 0}, .lon = {0, 10'000}, .keep = {}};
    for (std::size_t i = 0; i <= n; ++i) {
        r.lat.push_back(0);
        r.lon.push_back(i % 2 == 0 ? -1'790'000'000 : 1'790'000'000);
    }
    return r;
}

} // namespace

TEST_CASE("scene: a world tile's fills take at most most_tile_world_triangles triangles, the fills past them none") {
    // the land between 80° S and 80° N all round the world, in one quad: its two triangles cut into tens of millions
    const Ring world{.lat = {-800'000'000, -800'000'000, 800'000'000, 800'000'000},
                     .lon = {-1'790'000'000, 1'790'000'000, 1'790'000'000, -1'790'000'000},
                     .keep = {}};
    const atlas::scene::WorldGeometry alone = built(tile_of({world}, {}));
    ATLAS_REQUIRE(alone.triangles == 0);
    ATLAS_REQUIRE(alone.cut == 1);
    const atlas::scene::WorldGeometry small = built(tile_of({small_fill()}, {}));
    ATLAS_REQUIRE(small.triangles == 2);
    CHECK(small.cut == 0);
    // a small fill, the world, and another small fill: the first kept, the world and every fill after it left out
    const atlas::scene::WorldGeometry g = built(tile_of({small_fill(), world, small_fill()}, {}));
    CHECK(g.triangles == 2);
    CHECK(g.cut == 2);
    CHECK(g.words.size() == 4U * g.triangles);
}

TEST_CASE("scene: fills that make most_tile_world_triangles triangles to the last are kept, and one more is left "
          "out") {
    // the bound is what one tile's triangle words may take: four words a triangle, 64 MiB (2^23 would be 128 MiB)
    CHECK(atlas::scene::most_tile_world_triangles * 4U * sizeof(std::uint32_t) <= std::uint64_t{64} << 20U);
    // a fill a degree a side over Amsterdam, cut into some hundreds of triangles at L11
    const Ring degree{.lat = {520'000'000, 520'000'000, 530'000'000, 530'000'000},
                      .lon = {45'000'000, 55'000'000, 55'000'000, 45'000'000},
                      .keep = {}};
    const std::uint32_t each = built(tile_of({degree}, {})).triangles;
    INFO(std::format("a degree's fill: {} triangles", each));
    ATLAS_REQUIRE(each >= 64U);
    ATLAS_REQUIRE(each <= 65'536U);
    // as many of them as fit (an even number where each is odd), and small fills of two triangles to the last
    std::uint64_t k = atlas::scene::most_tile_world_triangles / each;
    if (each % 2 == 1 && k % 2 == 1) --k;
    const std::uint64_t left = atlas::scene::most_tile_world_triangles - (k * each);
    ATLAS_REQUIRE(left % 2 == 0);
    std::vector<Ring> fills(k, degree);
    fills.insert(fills.end(), left / 2, small_fill());
    {
        const atlas::scene::WorldGeometry full = built(tile_of(fills, {}));
        CHECK(full.triangles == atlas::scene::most_tile_world_triangles);
        CHECK(full.cut == 0);
    }
    // one small fill more: left out, the bound's triangles kept
    fills.push_back(small_fill());
    const atlas::scene::WorldGeometry past = built(tile_of(fills, {}));
    CHECK(past.triangles == atlas::scene::most_tile_world_triangles);
    CHECK(past.cut == 1);
}

TEST_CASE("scene: a world tile's lines take at most most_tile_world_segments segments, the lines past them none") {
    const std::uint32_t reach = built(tile_of({}, {river(1)})).segments;
    ATLAS_REQUIRE(reach == 4096U);
    CHECK(built(tile_of({}, {river(0)})).segments == 1U);
    // rivers that fill the bound to the last segment: kept, as every river within it
    const std::size_t full = (atlas::scene::most_tile_world_segments - 2) / reach;
    const std::uint64_t within = 2 + (full * reach);
    ATLAS_REQUIRE(within <= atlas::scene::most_tile_world_segments);
    ATLAS_REQUIRE(within + reach > atlas::scene::most_tile_world_segments);
    const atlas::scene::WorldGeometry kept = built(tile_of({}, {river(0), river(full), river(0)}));
    CHECK(kept.segments == within);
    CHECK(kept.cut == 0);
    // one reach more, and the rivers after it: left out
    const atlas::scene::WorldGeometry g = built(tile_of({}, {river(0), river(full), river(0), river(1), river(0)}));
    INFO(std::format("{} segments, {} rivers left out", g.segments, g.cut));
    CHECK(g.segments == within);
    CHECK(g.cut == 2);
    CHECK(g.words.size() == 3U * g.segments);
    // a river past the bound alone: none of it
    const atlas::scene::WorldGeometry past = built(tile_of({}, {river(200)}));
    CHECK(past.segments == 0);
    CHECK(past.cut == 1);
}
