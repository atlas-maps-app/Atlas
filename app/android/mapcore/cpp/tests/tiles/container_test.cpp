// The pack container (tiles/Directory.hpp, Chunks.hpp, Sections.hpp, Container.hpp) on packs written to D1's layout by
// the tests' writer: a pack opens, finds and unpacks its chunks, knows their reach, and verifies; each part refuses
// what it must, and skips what it does not know.
#include "tests/base/require.hpp"
#include "tests/tiles/support.hpp"
#include "tiles/Container.hpp"
#include "tiles/SectionWriter.hpp"
#include "tiles/Sections.hpp"
#include "tiles/Style.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace atlas::tiles;
using atlas::test::ChunkBytes;
using atlas::test::Sink;

constexpr std::array<std::uint8_t, 2> levels = {14, 12};

/// Two L14 chunks and one L12, raw bytes of any content (the container does not decode them), each with a reach.
std::vector<ChunkBytes> chunks() {
    std::vector<ChunkBytes> out;
    for (std::uint32_t i = 0; i < 2; ++i) {
        ChunkBytes c;
        c.tile = {14, 8414 + i, 5384};
        c.raw.assign(1000 + (i * 700), static_cast<std::byte>(i + 1));
        c.raw[7] = std::byte{0x42};
        c.count = 10 + i;
        const auto w = static_cast<std::int32_t>(48'800'000 + (i * 22'000));
        c.reach = {.box = {.south = 523'700'000, .west = w, .north = 523'720'000, .east = w + 25'000},
                   .top_cm = 2'400 + static_cast<std::int32_t>(i)};
        out.push_back(c);
    }
    ChunkBytes c;
    c.tile = {12, 2103, 1346};
    c.raw.assign(200'000, std::byte{9}); // two zstd blocks
    c.count = 3;
    c.reach = {.box = {.south = 523'500'000, .west = 48'700'000, .north = 523'800'000, .east = 49'100'000},
               .top_cm = 0};
    out.push_back(c);
    return out;
}

Result<Pack> open(std::vector<std::byte> bytes) { return Pack::open(std::make_unique<MemorySource>(std::move(bytes))); }

TEST_CASE("tiles: a render pack opens, finds and unpacks its chunks, and verifies") {
    const auto cs = chunks();
    auto pack = open(atlas::test::pack_bytes(cs, levels));
    ATLAS_REQUIRE(pack, describe(pack.error()));
    CHECK(pack->format() == format_render);
    CHECK(pack->is_render());
    CHECK(pack->sections().size() == 5);
    ATLAS_REQUIRE(pack->chunks().chunks().size() == 3);
    CHECK(pack->chunks().zooms().size() == 2);
    CHECK(pack->chunks().level(14).size() == 2);
    CHECK(pack->chunks().level(12).size() == 1);
    CHECK(pack->chunks().level(12)[0].tile == TileKey{12, 2103, 1346});
    CHECK(pack->chunks().level(13).empty());
    for (std::size_t i = 0; i < cs.size(); ++i) CHECK(pack->chunks().chunks()[i].reach == cs[i].reach);
    ATLAS_REQUIRE(pack->head() != nullptr);
    ATLAS_REQUIRE(!pack->head()->views().empty());
    CHECK(pack->head()->views()[0].tolerance == 0);
    ATLAS_REQUIRE(pack->head()->bands().size() == 1);
    CHECK(pack->head()->never_simplified());
    CHECK(pack->head()->profile == Profile::living);
    CHECK(pack->head()->levels == std::vector<std::uint8_t>{14, 12});
    CHECK(pack->head()->region == "amsterdam");
    CHECK(pack->head()->frame.kz == 110540.0);
    CHECK(atlas::test::held(atlas::test::held(pack->head()->view("home")).camera.find("dist")).real() == 430.0);
    CHECK(!pack->head()->view("away"));
    ATLAS_REQUIRE(pack->style_tables() != nullptr);
    CHECK(atlas::test::held(atlas::test::held(pack->style_tables()->table("LAND")).find("park")).string() == "#a8c890");
    CHECK(!pack->style_tables()->table("SURF"));
    ATLAS_REQUIRE(pack->style() != nullptr);
    CHECK(pack->style()->canal_names.weight == 700);
    Zstd zstd;
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    for (const auto& c : cs) {
        const ChunkRef* ref = pack->chunks().find(c.tile);
        ATLAS_REQUIRE(ref != nullptr);
        CHECK(ref->count == c.count);
        ATLAS_REQUIRE(pack->unpack(*ref, zstd, raw, scratch));
        CHECK(raw == c.raw);
    }
    CHECK(pack->chunks().find({14, 1, 1}) == nullptr);
    CHECK(pack->verify());
}

TEST_CASE("tiles: a damaged chunk, section or table is caught") {
    const auto cs = chunks();
    const auto bytes = atlas::test::pack_bytes(cs, levels);
    auto pack = open(bytes);
    ATLAS_REQUIRE(pack);
    const ChunkRef first = pack->chunks().chunks()[0];
    const Section chunk_section = *find_section(pack->sections(), section_chunks);

    SUBCASE("a byte of a chunk's data: its SHA-256 differs, and verify() names the chunks section") {
        auto b = bytes;
        b[static_cast<std::size_t>(first.offset) + 20] ^= std::byte{1}; // inside the first raw block's data
        auto damaged = open(b);
        ATLAS_REQUIRE(damaged); // the chunks section's CRC-32 is not read at open
        Zstd zstd;
        std::vector<std::byte> raw;
        std::vector<std::byte> scratch;
        auto u = damaged->unpack(first, zstd, raw, scratch);
        ATLAS_REQUIRE(!u);
        CHECK(u.error().fault == Fault::damaged);
        CHECK(u.error().site == Site::chunk);
        CHECK(u.error().detail == first.tile.packed());
        auto v = damaged->verify();
        ATLAS_REQUIRE(!v);
        CHECK(v.error().fault == Fault::damaged);
        CHECK(damaged->unpack(first, zstd, raw, scratch, false)); // unchecked, it decompresses
    }
    SUBCASE("a byte of the chunk table: its CRC-32 differs") {
        auto b = bytes;
        const Section t = *find_section(pack->sections(), section_tiles);
        b[static_cast<std::size_t>(t.offset) + 3] ^= std::byte{0x10};
        auto damaged = open(b);
        ATLAS_REQUIRE(!damaged);
        CHECK(damaged.error().fault == Fault::damaged);
        CHECK(damaged.error().site == Site::chunk_table);
    }
    SUBCASE("a byte of rhead") {
        auto b = bytes;
        const Section h = *find_section(pack->sections(), section_head);
        b[static_cast<std::size_t>(h.offset) + 10] ^= std::byte{0x10};
        auto damaged = open(b);
        ATLAS_REQUIRE(!damaged);
        CHECK(damaged.error().site == Site::head);
        CHECK(damaged.error().fault == Fault::damaged);
    }
    SUBCASE("a pack cut short") {
        auto b = bytes;
        b.resize(static_cast<std::size_t>(chunk_section.offset) + 10);
        auto damaged = open(b);
        ATLAS_REQUIRE(!damaged);
        CHECK(damaged.error().fault == Fault::truncated);
    }
}

TEST_CASE("tiles: the container's header refuses what is not a render or element pack") {
    auto bytes = atlas::test::pack_bytes(chunks(), levels);
    SUBCASE("magic") {
        bytes[0] = std::byte{'B'};
        CHECK(open(bytes).error().fault == Fault::bad_magic);
    }
    SUBCASE("format 1, the renders' layout without a chunk table") {
        bytes[9] = std::byte{1};
        CHECK(open(bytes).error().fault == Fault::unsupported);
    }
    SUBCASE("format 4") {
        bytes[9] = std::byte{4};
        CHECK(open(bytes).error().fault == Fault::bad_version);
    }
    SUBCASE("a manifest past the pack") {
        bytes[12] = std::byte{0x7F};
        CHECK(open(bytes).error().site == Site::header);
    }
    SUBCASE("less than a header") {
        bytes.resize(12);
        CHECK(open(bytes).error().fault == Fault::truncated);
    }
}

/// A pack of `cs` whose chunk table is `table` instead of its own (the section's CRC-32 made to match). Where the pack
/// cannot be edited so, the test case has failed and gets the pack unedited.
std::vector<std::byte> with_table(const std::vector<ChunkBytes>& cs, const Sink& table,
                                  std::uint8_t format = format_render) {
    auto bytes = atlas::test::pack_bytes(cs, levels, format);
    auto pack = open(bytes);
    ATLAS_REQUIRE_OR_RETURN(bytes, pack, describe(pack.error()));
    const Section* tiles = find_section(pack->sections(), section_tiles);
    ATLAS_REQUIRE_OR_RETURN(bytes, tiles != nullptr);
    const Section t = *tiles;
    ATLAS_REQUIRE_OR_RETURN(bytes, table.bytes.size() == t.stored); // the same length, so every offset stays
    std::ranges::copy(table.bytes, bytes.begin() + static_cast<std::ptrdiff_t>(t.offset));
    // the directory's CRC-32 of the table: the first entry is `tiles`, its CRC four bytes before its method byte
    const auto header = read_container_header(bytes, bytes.size());
    ATLAS_REQUIRE_OR_RETURN(bytes, header, describe(header.error()));
    const std::size_t crc_at = static_cast<std::size_t>(header->directory_offset()) + 1 + section_tiles.size() + 24;
    const std::uint32_t crc = crc32(table.bytes);
    for (std::size_t k = 0; k < 4; ++k) bytes[crc_at + k] = static_cast<std::byte>(crc >> (24U - (8U * k)));
    return bytes;
}

/// The table of `cs`, with `edit` applied to entry `i` before it is written.
Sink table(const std::vector<ChunkBytes>& cs, std::size_t i, const std::function<void(ChunkRef&)>& edit) {
    Sink t;
    t.varu(cs.size());
    for (std::size_t k = 0; k < cs.size(); ++k) {
        ChunkRef r;
        r.tile = cs[k].tile;
        r.stored = static_cast<std::uint32_t>(atlas::test::zstd_frame(cs[k].raw).size());
        r.raw = static_cast<std::uint32_t>(cs[k].raw.size());
        r.count = cs[k].count;
        r.sha256 = Sha256::of(cs[k].raw);
        if (k == i) edit(r);
        t.u8(r.tile.z);
        t.varu(r.tile.x);
        t.varu(r.tile.y);
        t.varu(r.stored);
        t.varu(r.raw);
        t.varu(r.count);
        t.raw(r.sha256);
    }
    return t;
}

TEST_CASE("tiles: the chunk table refuses tiles off the grid, levels out of order, duplicates and wrong sums") {
    const auto cs = chunks();
    auto refused = [&](const Sink& t, Fault fault) {
        auto p = open(with_table(cs, t));
        ATLAS_REQUIRE(!p);
        CHECK(p.error().site == Site::chunk_table);
        CHECK(p.error().fault == fault);
    };
    SUBCASE("unchanged, it opens") {
        CHECK(open(with_table(cs, table(cs, 0, [](ChunkRef&) {}))));
    }
    SUBCASE("a column past its zoom") {
        refused(table(cs, 2, [](ChunkRef& r) { r.tile.x = 4100; }), Fault::bad_value);
    } // 2^12 = 4096
    SUBCASE("a zoom rhead does not list") {
        refused(table(cs, 2, [](ChunkRef& r) { r.tile.z = 13; }), Fault::bad_value);
    }
    SUBCASE("a tile twice") {
        refused(table(cs, 1, [](ChunkRef& r) { r.tile.x = 8414; }), Fault::duplicate);
    }
    SUBCASE("stored lengths that do not fill the section") {
        refused(table(cs, 0, [](ChunkRef& r) { r.stored -= 1; }), Fault::bad_count);
    }
    SUBCASE("raw lengths that do not add up to the section's") {
        refused(table(cs, 0, [](ChunkRef& r) { r.raw += 1; }), Fault::bad_count);
    }
    SUBCASE("a zoom past the finest") {
        refused(table(cs, 2, [](ChunkRef& r) { r.tile.z = 25; }), Fault::bad_value);
    }
}

TEST_CASE("tiles: levels must come in rhead's order, each in one run") {
    auto cs = chunks();
    std::swap(cs[0], cs[2]); // L12 first, then L14: against rhead's [14, 12]
    auto p = open(atlas::test::pack_bytes(cs, levels));
    ATLAS_REQUIRE(!p);
    CHECK(p.error().site == Site::chunk_table);
    CHECK(p.error().fault == Fault::bad_value);
}

TEST_CASE("tiles: an element pack (format 2) opens as a container, and the core does not unpack its chunks") {
    const auto cs = chunks();
    auto pack = open(atlas::test::pack_bytes(cs, levels, format_elements));
    ATLAS_REQUIRE(pack, describe(pack.error()));
    CHECK(pack->format() == format_elements);
    CHECK(!pack->is_render());
    CHECK(pack->head() == nullptr);
    CHECK(pack->chunks().chunks().size() == 3);
    Zstd zstd;
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    auto u = pack->unpack(pack->chunks().chunks()[0], zstd, raw, scratch);
    ATLAS_REQUIRE(!u);
    CHECK(u.error().fault == Fault::unsupported);
}

TEST_CASE("tiles: reach gives every chunk its box and top, in the table's order, and refuses what it must") {
    const auto cs = chunks();
    const Reach& near = cs[0].reach;
    // a view that meets the first L14 chunk's box at its north-east corner, and one just past it
    const GridBox corner{
        .south = near.box.north, .west = near.box.east, .north = near.box.north + 10, .east = near.box.east + 10};
    CHECK(near.meets(corner));
    CHECK(!near.meets(
        {.south = near.box.north + 1, .west = near.box.west, .north = near.box.north + 9, .east = near.box.east}));
    CHECK(!near.meets(
        {.south = near.box.south, .west = near.box.east + 1, .north = near.box.north, .east = near.box.east + 9}));

    SUBCASE("entries longer than this payload's are read for their first twenty bytes") {
        auto p = open(atlas::test::pack_bytes(cs, levels, format_render, {.reach = atlas::test::reach_bytes(cs, 28)}));
        ATLAS_REQUIRE(p, describe(p.error()));
        for (std::size_t i = 0; i < cs.size(); ++i) CHECK(p->chunks().chunks()[i].reach == cs[i].reach);
    }
    auto refused = [&](const std::optional<std::vector<std::byte>>& reach, Fault fault, bool omit = false) {
        auto p = open(atlas::test::pack_bytes(cs, levels, format_render, {.reach = reach, .omit_reach = omit}));
        ATLAS_REQUIRE(!p);
        CHECK(p.error().site == Site::reach);
        CHECK(p.error().fault == fault);
    };
    SUBCASE("a render pack without it") { refused(std::nullopt, Fault::missing, true); }
    SUBCASE("another magic") {
        auto r = atlas::test::reach_bytes(cs);
        r[3] = std::byte{'S'};
        refused(r, Fault::bad_magic);
    }
    SUBCASE("a payload version past this reader") {
        auto r = atlas::test::reach_bytes(cs);
        r[4] = std::byte{2};
        refused(r, Fault::bad_version);
    }
    SUBCASE("entries shorter than twenty bytes") {
        auto r = atlas::test::reach_bytes(cs);
        r[6] = std::byte{19};
        refused(r, Fault::bad_value);
    }
    SUBCASE("an entry count other than the table's") {
        auto two = cs;
        two.pop_back();
        refused(atlas::test::reach_bytes(two), Fault::bad_count);
    }
    SUBCASE("a byte more or less than its entries") {
        auto r = atlas::test::reach_bytes(cs);
        r.push_back(std::byte{0});
        refused(r, Fault::bad_count);
        r.resize(r.size() - 2);
        refused(r, Fault::bad_count);
    }
    SUBCASE("less than its header") { refused(std::vector<std::byte>(11, std::byte{0}), Fault::truncated); }
    SUBCASE("an empty box: its south past its north, or its west past its east") {
        auto bad = cs;
        std::swap(bad[1].reach.box.south, bad[1].reach.box.north);
        refused(atlas::test::reach_bytes(bad), Fault::bad_value);
        bad = cs;
        std::swap(bad[2].reach.box.west, bad[2].reach.box.east);
        refused(atlas::test::reach_bytes(bad), Fault::bad_value);
    }
    SUBCASE("a damaged byte: its CRC-32 differs") {
        auto bytes = atlas::test::pack_bytes(cs, levels);
        auto p = open(bytes);
        ATLAS_REQUIRE(p);
        const Section r = *find_section(p->sections(), section_reach);
        bytes[static_cast<std::size_t>(r.offset) + 13] ^= std::byte{0x01};
        auto damaged = open(bytes);
        ATLAS_REQUIRE(!damaged);
        CHECK(damaged.error().site == Site::reach);
        CHECK(damaged.error().fault == Fault::damaged);
    }
}

TEST_CASE("tiles: a render pack's chunk is a tile of at most 4 MiB; an element pack's chunks may be larger") {
    auto big = chunks();
    big[2].raw.assign(std::size_t{max_tile_bytes} + 1, std::byte{9});
    auto p = open(atlas::test::pack_bytes(big, levels));
    ATLAS_REQUIRE(!p);
    CHECK(p.error().site == Site::chunk_table);
    CHECK(p.error().fault == Fault::too_big);
    auto e = open(atlas::test::pack_bytes(big, levels, format_elements));
    ATLAS_REQUIRE(e, describe(e.error()));
    CHECK(e->chunks().chunks()[2].raw == max_tile_bytes + 1);
}

TEST_CASE(
    "tiles: a section the reader does not know is skipped, whatever its method; a known one's method is checked") {
    const auto cs = chunks();
    atlas::test::SectionBytes aux{
        .name = "aux", .stored = std::vector<std::byte>(9, std::byte{7}), .raw = 9, .method = Method::zstd};
    aux.method = static_cast<Method>(7); // a method of a later format
    auto p = open(atlas::test::pack_bytes(cs, levels, format_render, {.extra = {aux}}));
    ATLAS_REQUIRE(p, describe(p.error()));
    CHECK(p->sections().size() == 6);
    CHECK(p->verify()); // its CRC-32 holds all the same
}

TEST_CASE("tiles: the directory refuses unknown methods, sections past the pack and a section twice") {
    Sink d;
    auto entry = [&](std::string_view name, std::uint64_t offset, std::uint64_t stored, std::uint8_t method) {
        d.utf8(name);
        d.u64be(offset);
        d.u64be(stored);
        d.u64be(stored);
        d.u32be(0);
        d.u8(method);
    };
    entry("tiles", 100, 10, 0);
    entry("chunks", 110, 50, 2);
    auto ok = read_directory(d.bytes, 1000);
    ATLAS_REQUIRE(ok);
    CHECK(ok->size() == 2);
    CHECK(find_section(*ok, "chunks")->method == Method::zstd);
    CHECK(read_directory(d.bytes, 159).error().fault == Fault::truncated); // the chunks run past a 159-byte pack
    entry("tiles", 160, 1, 0);
    CHECK(read_directory(d.bytes, 1000).error().fault == Fault::duplicate);
    Sink m;
    m.utf8("aux");
    m.u64be(0);
    m.u64be(0);
    m.u64be(0);
    m.u32be(0);
    m.u8(3);
    CHECK(read_directory(m.bytes, 1000)); // a section the core does not read keeps its method
    for (const std::string_view known : {section_tiles, section_reach, section_chunks, section_head, section_style}) {
        Sink k;
        k.utf8(known);
        k.u64be(0);
        k.u64be(0);
        k.u64be(0);
        k.u32be(0);
        k.u8(3);
        CHECK_MESSAGE(read_directory(k.bytes, 1000).error().fault == Fault::bad_value, known);
    }
    Sink cut = m;
    cut.bytes.resize(10);
    CHECK(read_directory(cut.bytes, 1000).error().fault == Fault::truncated);
}

TEST_CASE("tiles: rhead gives each view its tolerance and the live map its bands, and a frame its ladder index") {
    const std::vector<HeadBand> bands = {
        {.tolerance = 3, .up_to = 300.0}, {.tolerance = 7, .up_to = 900.0}, {.tolerance = 12, .up_to = std::nullopt}};
    auto h = read_head(atlas::test::head_bytes(levels, Profile::region, 5, bands));
    ATLAS_REQUIRE(h, describe(h.error()));
    ATLAS_REQUIRE(h->views().size() == 1);
    CHECK(h->views()[0].tolerance == 5);
    ATLAS_REQUIRE(h->bands().size() == 3);
    CHECK(h->bands()[0].tolerance == 3);
    CHECK(h->bands()[1].up_to == 900.0);
    CHECK(!h->bands()[2].up_to);
    CHECK(!h->never_simplified());
    // a camera snapped onto a view takes its index; any other the first band whose end its distance is below
    CHECK(h->tolerance_of("home", 5000.0) == 5);
    CHECK(!h->tolerance_of("away", 10.0));
    CHECK(h->tolerance_of(std::nullopt, 10.0) == 3);
    CHECK(h->tolerance_of(std::nullopt, 299.99) == 3);
    CHECK(h->tolerance_of(std::nullopt, 300.0) == 7);
    CHECK(h->tolerance_of(std::nullopt, 900.0) == 12);
    CHECK(h->tolerance_of(std::nullopt, 1e9) == 12);
    CHECK(h->tolerance_of(std::nullopt, std::nan("")) == 12);
    // the living map: one band at index 0, never simplified
    auto living = read_head(atlas::test::head_bytes(levels));
    ATLAS_REQUIRE(living);
    CHECK(living->never_simplified());
    CHECK(living->tolerance_of(std::nullopt, 50.0) == 0);

    SUBCASE("no band") {
        CHECK(read_head(atlas::test::head_bytes(levels, Profile::region, 0, {})).error().fault == Fault::missing);
    }
    SUBCASE("a view or a band past the ladder") {
        CHECK(read_head(atlas::test::head_bytes(levels, Profile::region, 14)).error().fault == Fault::bad_value);
        CHECK(read_head(atlas::test::head_bytes(levels, Profile::region, 0, {{.tolerance = 14, .up_to = std::nullopt}}))
                  .error()
                  .fault == Fault::bad_value);
    }
    SUBCASE("a band that ends at NaN") {
        const std::vector<HeadBand> nan = {{.tolerance = 1, .up_to = std::nan("")},
                                           {.tolerance = 2, .up_to = std::nullopt}};
        CHECK(read_head(atlas::test::head_bytes(levels, Profile::region, 0, nan)).error().fault == Fault::bad_value);
    }
    SUBCASE("a band's end cut off") {
        auto b = atlas::test::head_bytes(levels, Profile::region, 0, bands);
        b.resize(b.size() - 3);
        CHECK(read_head(b).error().fault == Fault::truncated);
    }
}

TEST_CASE("tiles: rhead and style refuse what they must") {
    auto head = atlas::test::head_bytes(levels);
    CHECK(read_head(head));
    // the living map's head ends: the camera's map (type byte, count, "dist", its double), the view's tolerance, one
    // band at index 0
    constexpr std::size_t tail = 1 + 1 + 1 + 4 + 1 + 8 + 1 + 1 + 1;
    SUBCASE("magic") {
        head[0] = std::byte{0};
        CHECK(read_head(head).error().fault == Fault::bad_magic);
    }
    SUBCASE("a payload version past this reader") {
        head[4] = std::byte{2};
        CHECK(read_head(head).error().fault == Fault::bad_version);
    }
    SUBCASE("an unknown profile") {
        head[6] = std::byte{5}; // one past the terrain's
        CHECK(read_head(head).error().fault == Fault::bad_value);
        head[6] = std::byte{4};
        const auto terrain = read_head(head);
        ATLAS_REQUIRE(terrain.has_value());
        CHECK(terrain->profile == Profile::terrain);
    }
    SUBCASE("levels from coarse to fine") {
        head[8] = std::byte{12};
        head[9] = std::byte{14};
        CHECK(read_head(head).error().fault == Fault::bad_value);
    }
    SUBCASE("a byte left over") {
        head.push_back(std::byte{0});
        CHECK(read_head(head).error().fault == Fault::left_over);
    }
    SUBCASE("a frame off the Earth, or of none or NaN metres a degree") {
        // its four doubles after the two levels: lat0, lon0, kx, kz
        constexpr std::size_t frame = 4 + 2 + 1 + 1 + 2;
        const auto put = [&head](std::size_t k, double v) {
            const auto bits = std::bit_cast<std::uint64_t>(v);
            for (std::size_t i = 0; i < 8; ++i) head[frame + (8 * k) + i] = std::byte((bits >> (8 * i)) & 0xFFU);
        };
        const std::vector<std::byte> good = head;
        constexpr double nan = std::numeric_limits<double>::quiet_NaN();
        constexpr double inf = std::numeric_limits<double>::infinity();
        for (const auto& [k, v] : std::to_array<std::pair<std::size_t, double>>(
                 {{0, nan}, {0, 91.0}, {1, -181.0}, {1, inf}, {2, nan}, {2, -1.0}, {2, 1e300}, {3, inf}, {3, 3e5}})) {
            head = good;
            put(k, v);
            INFO("double " << k << " = " << v);
            const auto read = read_head(head);
            REQUIRE_FALSE(read.has_value());
            CHECK(read.error().fault == Fault::bad_value);
        }
        // the poles' and the antimeridian's frames, and one of no metres a degree (a test's), are read
        for (const auto& [k, v] : std::to_array<std::pair<std::size_t, double>>({{0, 90.0}, {1, -180.0}, {2, 0.0}})) {
            head = good;
            put(k, v);
            CHECK(read_head(head).has_value());
        }
    }
    SUBCASE("after the bands, a window's data's box or nothing") {
        CHECK(!read_head(head)->data);
        const auto put = [&head](std::int32_t v) {
            for (unsigned i = 0; i < 4; ++i) {
                head.push_back(static_cast<std::byte>((static_cast<std::uint32_t>(v) >> (8U * i)) & 0xFFU));
            }
        };
        head.push_back(std::byte{1});
        CHECK(read_head(head).error().fault == Fault::truncated);
        put(523'700'000);
        put(48'800'000);
        put(523'750'000);
        CHECK(read_head(head).error().fault == Fault::truncated);
        put(48'850'000);
        const auto h = read_head(head);
        ATLAS_REQUIRE(h, describe(h.error()));
        CHECK(h->data == DataBox{.south = 523'700'000, .west = 48'800'000, .north = 523'750'000, .east = 48'850'000});
        // and encode_head writes it so
        std::vector<HeadViewOut> views;
        for (const HeadView& v : h->views()) {
            views.push_back({.name = v.name, .camera = v.camera, .tolerance = v.tolerance});
        }
        const auto again = encode_head({.profile = h->profile,
                                        .levels = h->levels,
                                        .frame = h->frame,
                                        .region = h->region,
                                        .engine_version = h->engine_version,
                                        .style_version = h->style_version,
                                        .source = h->source,
                                        .views = views,
                                        .bands = h->bands(),
                                        .data = h->data});
        ATLAS_REQUIRE(again, describe(again.error()));
        CHECK(std::ranges::equal(*again, head));
        head.push_back(std::byte{0});
        CHECK(read_head(head).error().fault == Fault::left_over);
    }
    SUBCASE("a data box without area") {
        head.push_back(std::byte{1});
        for (int i = 0; i < 16; ++i) head.push_back(std::byte{7}); // its south its north, its west its east
        CHECK(read_head(head).error().fault == Fault::bad_value);
    }
    SUBCASE("a view's camera that is not a map") {
        ATLAS_REQUIRE(head[head.size() - tail] == std::byte{8});
        head[head.size() - tail] = std::byte{7}; // the camera's type byte: a list, not a map
        CHECK(!read_head(head));
    }
    auto style = atlas::test::style_bytes();
    CHECK(read_style(style));
    style[4] = std::byte{9};
    CHECK(read_style(style).error().fault == Fault::bad_version);
}

TEST_CASE("tiles: a style's values, typed; one missing or of another kind is the pack's error, named") {
    namespace v = atlas::test::values;
    const auto typed = [](std::span<const v::Field> tables) -> Result<Style> {
        auto read = read_style(atlas::test::style_bytes(tables));
        if (!read) return std::unexpected(read.error());
        return Style::of(*read);
    };
    auto tables = atlas::test::style_tables();
    const auto set = [&tables](std::string_view name, v::ValueBytes value) {
        for (auto& [table, bytes] : tables) {
            if (table == name) {
                bytes = std::move(value);
                return;
            }
        }
    };
    set("land", v::map({{"park", v::list({v::text("#B2CA90"), v::integer(2)})},
                        {"sand", v::list({v::text("#E4D6B3"), v::integer(4)})}}));
    set("area", v::map({{"park", v::text("#A9C38A")}}));
    set("surf_colour", v::map({{"red", v::text("#C0665A")}}));
    set("state", v::map({{"water_y", v::real(-0.4)},
                         {"quay_col", v::text("#8C8A85")},
                         {"quay_course", v::null()},
                         {"tone", v::boolean(true)},
                         {"win_style", v::text("paris")}}));
    set("scene", v::map({{"no_shadows", v::integer(1)}}));
    const auto style = typed(tables);
    ATLAS_REQUIRE(style);
    CHECK(style->land_kind("sand") == std::uint16_t{1});
    CHECK(style->quay_colour == 0x8C8A85U); // the port's and Schiphol's QUAY_COL, without courses
    CHECK(!style->quay_course);
    CHECK(!style->land_kind("forest"));
    CHECK(style->land_colours == std::vector<StyleRgb>{0xB2CA90, 0xE4D6B3});
    CHECK(style->area_colour("park") == 0xA9C38AU);
    CHECK(style->area_colour("square") == 0xDCD3C4U); // area_other
    CHECK(!style->surface("asphalt"));
    CHECK(style->surface_colour("red") == StyleRgb{0xC0665A});
    CHECK(style->marine_of("pier")->width == 5.0);
    CHECK(style->marine_of("pier")->colour == 0xA89A86U);
    CHECK(style->marine_of("dock") == nullptr);
    CHECK(style->lane_dash == std::array<double, 2>{3.0, 9.0});
    CHECK(style->edges.roof.night == 0x2E3446U);
    CHECK(style->edges.cabin_width == 0.4F);
    CHECK(style->canal_names.size == 3.2);
    CHECK(style->water_y == -0.4);
    CHECK(style->tone);
    CHECK(style->paris);
    CHECK(style->no_shadows); // Python's truth of 1

    // the fault of the refusal (nothing when the style is taken), named `name`
    const auto refused = [&](std::string_view name) -> std::optional<Fault> {
        const auto s = typed(tables);
        if (s) return std::nullopt;
        CHECK(s.error().site == Site::style);
        CHECK(s.error().column_name() == name);
        return s.error().fault;
    };
    SUBCASE("a table missing") {
        std::erase_if(tables, [](const v::Field& t) { return t.first == "trams"; });
        CHECK(refused("trams") == Fault::missing);
        CHECK(describe(typed(tables).error()) == "style trams: " + std::string(name_of(Fault::missing)));
    }
    SUBCASE("a value missing") {
        set("houseboats",
            v::map({{"hull", v::text("#23272B")}, {"deck", v::text("#6E5E4C")}, {"cabin_edge", v::text("#2A2C30")}}));
        CHECK(refused("houseboats.cabin_edge_width") == Fault::missing);
    }
    SUBCASE("a colour that is not one") {
        set("ground", v::map({{"area_other", v::text("DCD3C4")}, {"cycleway", v::text("#C98A7A")}}));
        CHECK(refused("ground.area_other") == Fault::bad_value);
    }
    SUBCASE("a number that is not finite") {
        set("trams",
            v::map({{"day", v::text("#6E6A66")}, {"night", v::text("#2A2E3A")}, {"width", v::real(std::nan(""))}}));
        CHECK(refused("trams.width") == Fault::bad_value);
    }
    SUBCASE("a number that is a string") {
        set("bridges", v::map({{"lines", v::text("#5A4E44")}, {"lines_width", v::text("1.2")}}));
        CHECK(refused("bridges.lines_width") == Fault::bad_value);
    }
    SUBCASE("a weight that is not a whole number") {
        set("canal_names", v::map({{"fill", v::text("#EAF2FA")},
                                   {"opacity", v::real(0.85)},
                                   {"weight", v::real(700.0)},
                                   {"size", v::real(3.2)},
                                   {"spacing", v::real(0.3)}}));
        CHECK(refused("canal_names.weight") == Fault::bad_value);
    }
    SUBCASE("a land entry that is not a colour and an order") {
        set("land", v::map({{"park", v::text("#B2CA90")}}));
        CHECK(refused("land.park") == Fault::bad_value);
    }
    SUBCASE("a table that is not a map") {
        set("runways", v::list({}));
        CHECK(refused("runways") == Fault::bad_value);
    }
    SUBCASE("a lane dash of three") {
        set("big_roads", v::map({{"asphalt_day", v::text("#77777A")},
                                 {"asphalt_night", v::text("#22252E")},
                                 {"lines_day", v::text("#F2F1EC")},
                                 {"lines_night", v::text("#5A5E6A")},
                                 {"lines_width", v::real(0.18)},
                                 {"lane_dash", v::list({v::real(3.0), v::real(9.0), v::real(1.0)})}}));
        CHECK(refused("big_roads.lane_dash") == Fault::bad_value);
    }
}

TEST_CASE("tiles: a tradition's empty detail is none, as Python's truth reads it (read_tradition's truthy)") {
    namespace v = atlas::test::values;
    // the test pack's style with `tradition`, as a region's pack carries it whole
    const auto typed = [](v::ValueBytes tradition) -> Result<Style> {
        std::vector<v::Field> tables = atlas::test::style_tables();
        tables.emplace_back("tradition", std::move(tradition));
        auto read = read_style(atlas::test::style_bytes(tables));
        if (!read) return std::unexpected(read.error());
        return Style::of(*read);
    };
    // "boards": {} and "base_band": {}: P.get('boards') is falsy, so the renderer draws neither; the pack opens
    const auto empty = typed(v::map({{"eaves", v::real(0.4)}, {"boards", v::map({})}, {"base_band", v::map({})}}));
    ATLAS_REQUIRE(empty);
    ATLAS_REQUIRE(empty->kit);
    CHECK(empty->kit->eaves == 0.4);
    CHECK(!empty->kit->boards);
    CHECK(!empty->kit->band);
    // with their values, each is read
    const auto full = typed(v::map({{"boards", v::map({{"spacing", v::real(0.2)}, {"corner", v::text("#3A2E24")}})},
                                    {"base_band", v::map({{"h", v::real(0.6)}, {"colour", v::text("#5C5A55")}})}}));
    ATLAS_REQUIRE(full);
    ATLAS_REQUIRE(full->kit);
    ATLAS_REQUIRE(full->kit->boards);
    CHECK(full->kit->boards->spacing == 0.2);
    CHECK(full->kit->boards->corner == StyleRgb{0x3A2E24});
    ATLAS_REQUIRE(full->kit->band);
    CHECK(full->kit->band->h == 0.6);
    CHECK(full->kit->band->colour == StyleRgb{0x5C5A55});
    // a detail that is there but not a map is still the pack's error
    CHECK(!typed(v::map({{"boards", v::list({})}})));
}

TEST_CASE("tiles: a style's colours are #RRGGBB or #RGB") {
    CHECK(style_rgb("#6F695F") == StyleRgb{0x6F695F});
    CHECK(style_rgb("#eaf2fa") == StyleRgb{0xEAF2FA});
    CHECK(style_rgb("#000") == StyleRgb{0});
    CHECK(style_rgb("#abc") == StyleRgb{0xAABBCC});
    CHECK(!style_rgb("6F695F"));
    CHECK(!style_rgb("#6F695"));
    CHECK(!style_rgb("#6F695G"));
    CHECK(!style_rgb(""));
}

TEST_CASE("tiles: a zstd frame must be one frame that fills its chunk exactly") {
    Zstd zstd;
    std::vector<std::byte> raw(100, std::byte{3});
    const auto frame = atlas::test::zstd_frame(raw);
    std::vector<std::byte> out(100);
    CHECK(zstd.frame(frame, out, Site::chunk));
    CHECK(out == raw);
    std::vector<std::byte> small(99);
    CHECK(zstd.frame(frame, small, Site::chunk).error().fault == Fault::bad_count);
    auto two = frame;
    two.insert(two.end(), frame.begin(), frame.end());
    CHECK(zstd.frame(two, out, Site::chunk).error().fault == Fault::damaged);
    auto cut = frame;
    cut.resize(frame.size() - 1);
    CHECK(zstd.frame(cut, out, Site::chunk).error().fault == Fault::damaged);
    std::vector<std::byte> empty;
    const auto none = atlas::test::zstd_frame(empty);
    CHECK(zstd.frame(none, empty, Site::chunk));
}

} // namespace

TEST_CASE("tiles: a dash pattern whose period is not over 0 is refused, as dashes' walk would never end") {
    namespace v = atlas::test::values;
    // the test pack's style with its big roads' lane lines dashed `dash`
    const auto typed = [](v::ValueBytes dash) -> Result<Style> {
        std::vector<v::Field> tables = atlas::test::style_tables();
        for (v::Field& f : tables) {
            if (f.first != "big_roads") continue;
            f.second = v::map({{"asphalt_day", v::text("#77777A")},
                               {"asphalt_night", v::text("#22252E")},
                               {"lines_day", v::text("#F2F1EC")},
                               {"lines_night", v::text("#5A5E6A")},
                               {"lines_width", v::real(0.18)},
                               {"lane_dash", dash}});
        }
        auto read = read_style(atlas::test::style_bytes(tables));
        if (!read) return std::unexpected(read.error());
        return Style::of(*read);
    };
    const auto ok = typed(v::list({v::real(3.0), v::real(9.0)}));
    ATLAS_REQUIRE(ok);
    CHECK(ok->lane_dash == std::array<double, 2>{3.0, 9.0});
    CHECK(typed(v::list({v::real(3.0), v::real(0.0)}))); // painted whole: no gap
    CHECK(typed(v::list({v::real(0.0), v::real(9.0)}))); // nothing painted
    for (const auto& [on, off] :
         {std::pair{0.0, 0.0}, std::pair{-3.0, 9.0}, std::pair{3.0, -9.0}, std::pair{-6.0, 0.0}}) {
        CAPTURE(on);
        CAPTURE(off);
        const auto refused = typed(v::list({v::real(on), v::real(off)}));
        CHECK_FALSE(refused);
        if (!refused) CHECK(refused.error().fault == Fault::bad_value);
    }
}

TEST_CASE("tiles: a tradition's boards whose spacing is not over 0 are refused, as a wall's would be numberless") {
    namespace v = atlas::test::values;
    // the test pack's style with a tradition whose timber boards are `spacing` apart
    const auto typed = [](double spacing) -> Result<Style> {
        std::vector<v::Field> tables = atlas::test::style_tables();
        tables.emplace_back("tradition", v::map({{"eaves", v::real(0.45)},
                                                 {"boards", v::map({{"materials", v::list({v::text("wood")})},
                                                                    {"spacing", v::real(spacing)},
                                                                    {"corner", v::text("#F1EEE6")}})}}));
        auto read = read_style(atlas::test::style_bytes(tables));
        if (!read) return std::unexpected(read.error());
        return Style::of(*read);
    };
    const auto ok = typed(0.2);
    ATLAS_REQUIRE(ok);
    const std::optional<KitStyle>& kit = ok->kit;
    ATLAS_REQUIRE(kit.has_value());
    const std::optional<KitBoards>& boards = kit->boards;
    ATLAS_REQUIRE(boards.has_value());
    CHECK(boards->spacing == 0.2);
    for (const double spacing : {0.0, -0.2, -0.0}) {
        CAPTURE(spacing);
        const auto refused = typed(spacing);
        CHECK_FALSE(refused);
        if (!refused) CHECK(refused.error().fault == Fault::bad_value);
    }
}

TEST_CASE("tiles: a window the released writer made opens, verifies and unpacks with today's reader") {
    // tests/tiles/data/window-14-8413-5382.atlas, the canal ring's window, written by the stage P of the release
    // packs-20261119 (its tag's commit 6d158cf0) from the canal ring's extract; its .md says how. Today's reader must
    // read it as the app reads the windows the published packs hold
    const std::string path = std::string(ATLAS_TESTS_DIR) + "/tiles/data/window-14-8413-5382.atlas";
    auto pack = atlas::test::open_pack(path);
    ATLAS_REQUIRE(pack, describe(pack.error()));
    CHECK(pack->is_render());
    ATLAS_REQUIRE(pack->head() != nullptr);
    const RenderHead& head = *pack->head();
    CHECK(head.profile == Profile::region);
    CHECK(head.levels == std::vector<std::uint8_t>{14});
    CHECK(head.engine_version == "core-p14");
    CHECK(head.style_version == "s1.1-79eb7108ed00e1ec");
    CHECK(head.views().empty());
    CHECK(head.frame.lat0 == 52.3755);
    CHECK(head.frame.lon0 == 4.7461);
    CHECK(head.frame.kz == 110540.0);
    ATLAS_REQUIRE(pack->style() != nullptr);
    ATLAS_REQUIRE(pack->chunks().chunks().size() == 1);
    const ChunkRef& chunk = pack->chunks().chunks()[0];
    CHECK(chunk.tile == TileKey{14, 8413, 5382});
    CHECK(chunk.count == 2937);
    CHECK(pack->verify());
    Zstd zstd;
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    ATLAS_REQUIRE(pack->unpack(chunk, zstd, raw, scratch));
    CHECK(raw.size() == chunk.raw);
}
