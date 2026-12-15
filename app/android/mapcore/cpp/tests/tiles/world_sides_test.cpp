// The globe's resident levels closed along their sides (scene/WorldTiles.hpp's close_sides; ENGINE.md step 5, "The
// bend"): two tiles side by side have the same vertices on the side they share, whatever order they are built in, each
// cut into pieces that cover what it covered. With ATLAS_WORLD_DIR naming the packer's world, its globe's L0 to L3 too.
#include "load/PackStyle.hpp"
#include "scene/WorldTiles.hpp"
#include "tests/base/require.hpp"
#include "tests/tiles/support.hpp"
#include "tiles/Store.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace atlas;

constexpr std::uint32_t last = 65'535; // a side's far end, in a vertex word's fractions

/// A vertex word: `u` from the west edge and `v` from the north edge.
constexpr std::uint32_t at(std::uint32_t u, std::uint32_t v) { return u | (v << 16U); }

struct Triangle {
    std::array<std::uint32_t, 3> corners;
    std::uint32_t look;
};

/// Stage T's words for `triangles`, with a segment's and a light's words after them.
scene::WorldGeometry geometry_of(const std::vector<Triangle>& triangles) {
    scene::WorldGeometry g;
    for (const Triangle& t : triangles) g.words.insert(g.words.end(), t.corners.begin(), t.corners.end());
    for (const Triangle& t : triangles) g.words.push_back(t.look);
    g.words.insert(g.words.end(), {at(7, 8), at(9, 10), 11, at(12, 13), 14});
    g.triangles = static_cast<std::uint32_t>(triangles.size());
    g.segments = 1;
    g.lights = 1;
    return g;
}

std::vector<Triangle> triangles_of(const scene::WorldGeometry& g) {
    std::vector<Triangle> out;
    out.reserve(g.triangles);
    for (std::size_t t = 0; t < g.triangles; ++t) {
        out.push_back({.corners = {g.words[t * 3], g.words[(t * 3) + 1], g.words[(t * 3) + 2]},
                       .look = g.words[(std::size_t{g.triangles} * 3) + t]});
    }
    return out;
}

/// Twice a triangle's area in the box's fractions, its winding's sign.
std::int64_t doubled(const Triangle& t) {
    const auto u = [&t](std::size_t k) { return std::int64_t{t.corners.at(k) & 0xFFFFU}; };
    const auto v = [&t](std::size_t k) { return std::int64_t{t.corners.at(k) >> 16U}; };
    return ((u(1) - u(0)) * (v(2) - v(0))) - ((v(1) - v(0)) * (u(2) - u(0)));
}

std::vector<std::uint16_t> joined(const std::vector<std::uint16_t>& a, const std::vector<std::uint16_t>& b) {
    std::vector<std::uint16_t> out;
    std::ranges::set_union(a, b, std::back_inserter(out));
    return out;
}

std::string name_of(const tiles::TileKey& k) { return std::format("{}/{}/{}", k.z, k.x, k.y); }

} // namespace

TEST_CASE("scene: a world tile is cut at its sides' places, each triangle into pieces of its winding and its look that "
          "cover what it covered, in its place among the tile's, and nothing else of the tile changes") {
    // the box in two triangles, a lake in its south-east corner (two of its edges along two sides), one fill inside
    const std::vector<Triangle> whole{{.corners = {at(0, 0), at(0, last), at(last, last)}, .look = 1},
                                      {.corners = {at(0, 0), at(last, last), at(last, 0)}, .look = 2},
                                      {.corners = {at(40'000, last), at(last, last), at(last, 30'000)}, .look = 3},
                                      {.corners = {at(100, 100), at(200, 300), at(300, 100)}, .look = 4}};
    const scene::WorldPlaces own = scene::world_places(geometry_of(whole));
    CHECK(own.sides[0] == std::vector<std::uint16_t>{0, last});
    CHECK(own.sides[1] == std::vector<std::uint16_t>{0, 30'000, last});
    CHECK(own.sides[2] == std::vector<std::uint16_t>{0, 40'000, last});
    CHECK(own.sides[3] == std::vector<std::uint16_t>{0, last});

    scene::WorldPlaces places = own;
    places.sides[0] = joined(own.sides[0], {1'000, 2'000, 3'000});
    places.sides[1] = joined(own.sides[1], {1'637, 1'645, 50'000});
    places.sides[2] = joined(own.sides[2], {40'001, 65'534});
    scene::WorldGeometry cut = geometry_of(whole);
    const std::vector<std::uint32_t> after(cut.words.end() - 5, cut.words.end());
    scene::cut_at_places(cut, places);
    const std::vector<Triangle> pieces = triangles_of(cut);
    ATLAS_REQUIRE(cut.words.size() == (pieces.size() * 4) + 5);
    CHECK(std::vector<std::uint32_t>(cut.words.end() - 5, cut.words.end()) == after);
    CHECK(cut.segments == 1);
    CHECK(cut.lights == 1);
    // the first triangle's south edge takes 3 places, the second's east edge 4 and its north edge 3, the lake's 2 and 1
    CHECK(pieces.size() == (1 + 3) + (1 + 4 + 3) + (1 + 2 + 1) + 1);
    CHECK(std::ranges::is_sorted(pieces, {}, &Triangle::look));
    for (const Triangle& w : whole) {
        std::int64_t area = 0;
        for (const Triangle& p : pieces) {
            if (p.look != w.look) continue;
            CHECK((doubled(p) > 0) == (doubled(w) > 0));
            area += doubled(p);
        }
        CHECK(area == doubled(w));
    }
    CHECK(scene::world_places(cut) == places);

    // at its own places alone each layer is cut at the others': the land's east edge at the lake's place
    scene::WorldGeometry alone = geometry_of(whole);
    scene::cut_at_places(alone, own);
    CHECK(alone.triangles == 6);
    CHECK(scene::world_places(alone) == own);
    // and cut again there is nothing left to cut
    const std::vector<std::uint32_t> words = cut.words;
    scene::cut_at_places(cut, places);
    CHECK(cut.words == words);
}

TEST_CASE("scene: a world tile whose pieces would pass most_tile_world_triangles is not cut at its sides' places") {
    // triangles over the whole west side, and a place at each of its fractions: 65,535 pieces a triangle
    const std::size_t count = (scene::most_tile_world_triangles / last) + 1;
    const std::vector<Triangle> whole(count, {.corners = {at(0, 0), at(0, last), at(last, 0)}, .look = 1});
    scene::WorldPlaces places;
    for (std::uint32_t p = 0; p <= last; ++p) places.sides[3].push_back(static_cast<std::uint16_t>(p));
    scene::WorldGeometry g = geometry_of(whole);
    const std::vector<std::uint32_t> words = g.words;
    scene::cut_at_places(g, places);
    CHECK(g.triangles == count);
    CHECK(g.words == words);
    // one triangle's are within it
    scene::WorldGeometry one = geometry_of({whole.front()});
    scene::cut_at_places(one, places);
    CHECK(one.triangles == last);
}

TEST_CASE("scene: the globe's L0 to L3 as the world draws them have the same words whatever order they are built in, "
          "and two of a level side by side the same places on their side") {
    const std::string dir = test::environment("ATLAS_WORLD_DIR");
    if (dir.empty()) {
        MESSAGE("ATLAS_WORLD_DIR is not set: the globe's sides are not checked here");
        return;
    }
    tiles::Store store;
    auto added =
        store.add({.id = "world-globe", .kind = tiles::PackKind::world_base, .path = dir + "/world-globe.atlas"});
    ATLAS_REQUIRE(added, tiles::describe(added.error()));
    std::vector<tiles::TileKey> keys;
    std::string lacking;
    for (std::uint8_t z = 0; z <= scene::world_floor; ++z) {
        for (std::uint32_t y = 0; y < 1U << z; ++y) {
            for (std::uint32_t x = 0; x < 1U << z; ++x) {
                const tiles::TileKey key(z, x, y);
                if (store.find(key).empty()) {
                    lacking += " " + name_of(key);
                } else {
                    keys.push_back(key);
                }
            }
        }
    }
    ATLAS_REQUIRE(keys.size() > 64);

    // stage T as the world's worker runs it, over `order`: each tile's words, and the time it all took
    const tiles::Style* style = load::world_style();
    struct Built {
        std::map<std::uint64_t, scene::WorldGeometry> tiles;
        double ms = 0;
    };
    const auto build = [&](std::span<const tiles::TileKey> order, bool closes) {
        Built out;
        scene::WorldScratch scratch;
        const auto started = std::chrono::steady_clock::now();
        for (const tiles::TileKey& key : order) {
            const std::vector<tiles::StoreHit> hits = store.find(key);
            scratch.arena.reset();
            const auto tile = store.decode(hits.front(), scratch.zstd, scratch.decoder, scratch.arena, scratch.raw);
            ATLAS_REQUIRE_OR_RETURN(out, tile, name_of(key) << ": " << tiles::describe(tile.error()));
            scene::WorldGeometry g = scene::build_world_geometry(*tile, style);
            if (closes) scene::close_sides(g, key, hits.front(), store, scratch);
            out.tiles.emplace(key.packed(), std::move(g));
        }
        out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        return out;
    };
    const Built open = build(keys, false);
    const Built closed = build(keys, true);
    std::vector<tiles::TileKey> other = keys; // scattered over the levels and the globe, the same each run
    std::ranges::sort(other, {}, [](const tiles::TileKey& k) { return k.packed() * 0x9E37'79B9'7F4A'7C15U; });
    CHECK(other != keys);
    const Built shuffled = build(other, true);
    const auto same = [&](const Built& b) {
        std::string differ;
        for (const tiles::TileKey& key : keys) {
            if (b.tiles.at(key.packed()).words != closed.tiles.at(key.packed()).words) differ += " " + name_of(key);
        }
        return differ;
    };
    CHECK_MESSAGE(same(shuffled).empty(), "other words in the other order:" << same(shuffled));
    // each with nothing of another tile kept, as where it alone is built again
    Built alone;
    for (const tiles::TileKey& key : keys) alone.tiles.merge(build(std::span(&key, 1), true).tiles);
    CHECK_MESSAGE(same(alone).empty(), "other words built alone:" << same(alone));

    // the sides of a level's tiles, each once: the east one's west side and the south one's north side
    const auto apart = [&](const Built& b, std::size_t& sides) {
        std::string names;
        sides = 0;
        for (const tiles::TileKey& key : keys) {
            const std::uint32_t n = 1U << key.z;
            const scene::WorldPlaces own = scene::world_places(b.tiles.at(key.packed()));
            const auto against = [&](std::size_t side, const tiles::TileKey& beside) {
                const auto next = b.tiles.find(beside.packed());
                if (next == b.tiles.end()) return;
                ++sides;
                if (own.sides.at(side) != scene::world_places(next->second).sides.at((side + 2) % 4))
                    names += std::format(" {}|{}", name_of(key), name_of(beside));
            };
            against(1, tiles::TileKey(key.z, (key.x + 1) % n, key.y));
            if (key.y + 1 < n) against(2, tiles::TileKey(key.z, key.x, key.y + 1));
        }
        return names;
    };
    std::size_t sides = 0;
    const std::string before = apart(open, sides);
    const std::string left = apart(closed, sides);
    CHECK(!before.empty());
    CHECK_MESSAGE(left.empty(), "sides still apart:" << left);

    std::array<std::size_t, scene::world_floor + 1> had{};
    std::array<std::size_t, scene::world_floor + 1> has{};
    for (const tiles::TileKey& key : keys) {
        had.at(key.z) += open.tiles.at(key.packed()).triangles;
        has.at(key.z) += closed.tiles.at(key.packed()).triangles;
    }
    std::string levels;
    for (std::size_t z = 0; z < had.size(); ++z)
        levels += std::format(" L{} {} + {}", z, had.at(z), has.at(z) - had.at(z));
    MESSAGE(std::format("{} tiles (the pack lacks{}), their triangles and those the closing adds:{}; {} of their {} "
                        "sides had other places in the two tiles; built in {:.1f} ms, {:.1f} with their sides closed, "
                        "{:.1f} in the other order",
                        keys.size(), lacking.empty() ? " none" : lacking, levels, std::ranges::count(before, '|'),
                        sides, open.ms, closed.ms, shuffled.ms));
}
