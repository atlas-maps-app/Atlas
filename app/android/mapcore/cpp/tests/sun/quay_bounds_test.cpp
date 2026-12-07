// The bounds of a tile's quay walls in the sun (sun/Samples.hpp's most_tile_quay_samples and most_tile_quay_steps):
// only the tile's coordinates bound a quay edge's length, and a tall wall's bands take three samples every 5 m of it,
// an edge near a bridge's deck a step every 2 m. Their samples and steps are counted before any is made; an edge that
// would take the tile past either, and every quay edge after it, is left out whole, with no samples and no pieces.
#include "base/arena.hpp"
#include "sun/Samples.hpp"
#include "tests/base/require.hpp"
#include "tests/tiles/support.hpp"
#include "tiles/Payload.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <vector>

namespace {

using namespace atlas::sun;
namespace tl = atlas::tiles;
using atlas::test::LayerBytes;
using atlas::test::Ring;
using atlas::test::TileBytes;
namespace col = atlas::test::columns;

constexpr std::int32_t s0 = 523'740'000; // 52.374° N
constexpr std::int32_t w0 = 48'840'000;  // 4.884° E

/// The columns of `n` records: their indices (delta) and rings (varu) 0 to n - 1, and each true (boolean).
std::vector<std::byte> indices(std::uint32_t n) {
    atlas::test::Sink s;
    std::int64_t previous = 0;
    for (std::uint32_t k = 0; k < n; ++k) {
        s.varz(tl::wrap_sub(std::int64_t{k}, previous));
        previous = k;
    }
    return s.bytes;
}
std::vector<std::byte> rings(std::uint32_t n) {
    atlas::test::Sink s;
    for (std::uint64_t k = 0; k < n; ++k) s.varu(k);
    return s.bytes;
}
std::vector<std::byte> trues(std::uint32_t n) {
    atlas::test::Sink s;
    for (std::uint32_t k = 0; k < n; ++k) s.u8(2);
    return s.bytes;
}

/// `n` quay edges 1.2 km long from west to east, `apart` grid units of latitude apart, their water to the south; and
/// where `deck`, a bridge road 6 m wide across their middles.
TileBytes quays(std::uint32_t n, std::int32_t apart, bool deck) {
    TileBytes t;
    // 1 m is about 147 grid units of longitude and 90 of latitude here
    std::vector<Ring> edges;
    for (std::uint32_t k = 0; k < n; ++k) {
        const std::int32_t lat = s0 + (static_cast<std::int32_t>(k) * apart);
        edges.push_back({.lat = {lat, lat}, .lon = {w0 - 50'000, w0 + 126'400}, .keep = {}});
    }
    LayerBytes q;
    q.id = static_cast<std::uint8_t>(tl::LayerId::quay);
    q.cells.assign(n, 0);
    q.columns = {
        {"index", tl::Codec::delta, indices(n)},
        {"ring", tl::Codec::varu, rings(n)},
        {"edge", tl::Codec::geom, col::geom(edges)},
        {"flip", tl::Codec::boolean, trues(n)},
    };
    t.layers = {q};
    if (deck) {
        LayerBytes r;
        r.id = static_cast<std::uint8_t>(tl::LayerId::road);
        r.cells = {0};
        r.columns = {
            {"index", tl::Codec::delta, col::delta({0})},
            {"id", tl::Codec::delta, col::delta({500})},
            {"line", tl::Codec::geom,
             col::geom({Ring{.lat = {s0 - 1000, s0 + (static_cast<std::int32_t>(n) * apart) + 1000},
                             .lon = {w0 + 38'000, w0 + 38'000},
                             .keep = {}}})},
            {"w", tl::Codec::centi, col::centi({6.0})},
            {"bridge", tl::Codec::boolean, col::boolean({true})},
        };
        t.layers.push_back(r);
    }
    return t;
}

/// The quay samples each edge has (Kind::quay and Kind::quay_band, by record).
std::vector<std::uint64_t> per_edge(const SunTile& st, std::uint32_t n) {
    std::vector<std::uint64_t> out(n, 0);
    for (std::uint32_t i = 0; i < st.samples.size(); ++i) {
        const Kind k = st.samples.kind[i];
        if (k != Kind::quay && k != Kind::quay_band) continue;
        ATLAS_REQUIRE_OR_RETURN(out, st.samples.owner[i] < n);
        ++out[st.samples.owner[i]];
    }
    return out;
}

/// The edges with samples: a run from the first, each of them with a piece and every piece one of theirs.
std::uint32_t kept_run(const SunTile& st, const std::vector<std::uint64_t>& each) {
    const auto kept = static_cast<std::uint32_t>(std::ranges::find(each, 0U) - each.begin());
    CHECK(std::all_of(each.begin() + kept, each.end(), [](std::uint64_t c) { return c == 0; }));
    ATLAS_REQUIRE_OR_RETURN(0U, st.quays != nullptr);
    std::vector<std::uint8_t> pieced(each.size(), 0);
    for (const QuayPiece& p : *st.quays) {
        CHECK(p.record < kept);
        if (p.record < pieced.size()) pieced[p.record] = 1;
    }
    for (std::uint32_t k = 0; k < kept; ++k) CHECK(pieced[k] == 1);
    return kept;
}

} // namespace

TEST_CASE("sun: a tile's quay walls take at most most_tile_quay_samples samples, the edges past them none") {
    // a tall wall in a region that draws its bands: some 720 samples an edge, the edges together past the bound
    constexpr std::uint32_t n = (most_tile_quay_samples / 700) + 15;
    TileBytes t = quays(n, 1350, false);
    atlas::Arena arena(4U << 20U, atlas::Growth::grows, "quay bounds test");
    tl::TileDecoder decoder;
    const std::vector<std::byte> raw = t.encode();
    auto tile = decoder.decode(raw, arena);
    ATLAS_REQUIRE(tile.has_value(), tl::describe(tile.error()));
    tl::RenderHead head;
    head.frame = tl::Frame{.lat0 = 52.374, .lon0 = 4.884, .kx = 67'908.9, .kz = 111'318.8};
    Region region;
    region.tone = true;
    region.water_y = -3.0;
    const SunTile st = make_tile(*tile, head, region, 0, {});
    const std::vector<std::uint64_t> each = per_edge(st, n);
    const std::uint32_t kept = kept_run(st, each);
    std::uint64_t all = 0;
    for (const std::uint64_t c : each) all += c;
    INFO(std::format("{} edges, {} kept, {} samples an edge, {} in all, the bound {}", n, kept, each[0], all,
                     most_tile_quay_samples));
    ATLAS_REQUIRE(kept > 0);
    ATLAS_REQUIRE(kept < n);
    CHECK(each[0] > 700);
    CHECK(st.quays_cut == n - kept);
    CHECK(all <= most_tile_quay_samples);
    // the first edge left out, as long as the others, would have taken it past the bound
    CHECK(all + each[0] > most_tile_quay_samples);
    // fewer edges, within the bound: none left out
    TileBytes few = quays(kept, 1350, false);
    const std::vector<std::byte> raw_few = few.encode();
    auto tile_few = decoder.decode(raw_few, arena);
    ATLAS_REQUIRE(tile_few.has_value(), tl::describe(tile_few.error()));
    const SunTile within = make_tile(*tile_few, head, region, 0, {});
    CHECK(within.quays_cut == 0);
    CHECK(per_edge(within, kept) == std::vector<std::uint64_t>(each.begin(), each.begin() + kept));
}

TEST_CASE("sun: a tile's quay edges near a bridge's deck take at most most_tile_quay_steps steps, the edges past them "
          "none") {
    // edges near a deck, some 600 steps each, the edges together past the bound
    constexpr std::uint32_t n = (most_tile_quay_steps / 580) + 15;
    TileBytes t = quays(n, 450, true);
    atlas::Arena arena(8U << 20U, atlas::Growth::grows, "quay bounds test");
    tl::TileDecoder decoder;
    const std::vector<std::byte> raw = t.encode();
    auto tile = decoder.decode(raw, arena);
    ATLAS_REQUIRE(tile.has_value(), tl::describe(tile.error()));
    tl::RenderHead head;
    head.frame = tl::Frame{.lat0 = 52.374, .lon0 = 4.884, .kx = 67'908.9, .kz = 111'318.8};
    std::vector<Deck> decks;
    collect_decks(*tile, head, 0, decks);
    ATLAS_REQUIRE(decks.size() == 1);
    const Region region;
    const TileStart start = start_tile(*tile, head, region, 0, all_cells);
    const std::vector<QuayMark> marks = quay_marks(start);
    ATLAS_REQUIRE(marks.size() == n);
    for (const QuayMark& m : marks) ATLAS_REQUIRE(deck_near(m, decks[0]));
    const auto k = static_cast<std::uint64_t>(std::max(1.0, std::floor(marks[0].el / 2.0)));
    for (const QuayMark& m : marks)
        ATLAS_REQUIRE(static_cast<std::uint64_t>(std::max(1.0, std::floor(m.el / 2.0))) == k);
    ATLAS_REQUIRE(n * k > most_tile_quay_steps);
    const SunTile st = make_tile(*tile, head, region, 0, decks);
    const std::vector<std::uint64_t> each = per_edge(st, n);
    const std::uint32_t kept = kept_run(st, each);
    INFO(std::format("{} edges, {} kept, {} steps an edge, the bound {}", n, kept, k, most_tile_quay_steps));
    CHECK(kept == most_tile_quay_steps / k);
    CHECK(st.quays_cut == n - kept);
    // the deck cuts each kept edge in two
    for (std::uint32_t e = 0; e < kept; ++e) CHECK(each[e] == 2);
}
