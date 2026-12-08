// What the app has chosen as the core takes it (frame/Chosen.hpp): a block as MK/state/ChosenBlock.kt writes it read
// back field for field; the blocks it refuses whole (another magic, one cut short at any byte or running on, a flag
// or a zero byte that is none, counts larger than the block); what it leaves out with a line and keeps the rest of (a
// shape of no points, of a million, of points that are not places, a polygon's ring of two points, a width that is
// none, a building of no id, buildings and points past the bounds); and the pin's rule (pin_gives_way): a shape under
// the bound or not drawn shows its pin, over it none, never neither.
#include "base/pymath/PyMath.hpp"
#include "frame/Chosen.hpp"
#include "tests/base/require.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

using namespace atlas::frame;

namespace {

/// A ring of points, latitude and longitude.
using Ring = std::vector<std::array<double, 2>>;

/// A block as ChosenBlock.write writes it.
class Writer {
public:
    template <class T>
    Writer& put(T v) {
        const auto* p = reinterpret_cast<const std::byte*>(&v); // NOLINT: the value's bytes, little-endian here
        bytes.insert(bytes.end(), p, p + sizeof v);
        return *this;
    }
    Writer& head(std::uint32_t buildings, std::uint32_t shapes) {
        return put(chosen_block_magic).put(buildings).put(shapes);
    }
    Writer& building(const ChosenBuilding& b) {
        put(b.key).put(static_cast<std::uint8_t>(b.relation ? 1 : 0)).put(static_cast<std::uint8_t>(b.listed ? 1 : 0));
        return put(std::uint16_t{0}).put(b.id).put(b.rgb);
    }
    Writer& shape(std::uint32_t key, bool line, std::uint32_t fill, std::uint32_t stroke, float width,
                  const std::vector<Ring>& rings) {
        put(key).put(static_cast<std::uint8_t>(line ? 1 : 0)).put(std::uint8_t{0}).put(std::uint16_t{0});
        put(fill).put(stroke).put(width).put(static_cast<std::uint32_t>(rings.size()));
        for (const Ring& r : rings) {
            put(static_cast<std::uint32_t>(r.size()));
            for (const auto& p : r) put(p[0]).put(p[1]);
        }
        return *this;
    }
    std::vector<std::byte> bytes;
};

/// Wertheimpark's corner as a square with a square hole, closed by its first point.
const Ring park{{52.3683, 4.9089}, {52.3675, 4.9089}, {52.3675, 4.9077}, {52.3683, 4.9077}, {52.3683, 4.9089}};
const Ring pond{{52.3680, 4.9085}, {52.3678, 4.9085}, {52.3678, 4.9081}, {52.3680, 4.9081}};
/// The Prinsengracht's quay, two points.
const Ring quay{{52.374182, 4.8833605}, {52.3758034, 4.8844478}};

/// A chosen building, a listed one, a park with a pond and a street's run.
std::vector<std::byte> sample() {
    Writer w;
    w.head(2, 2);
    w.building({.key = 11, .id = 266616341, .relation = false, .rgb = 0x2E5BFF, .listed = false});
    w.building({.key = 12, .id = 1234, .relation = true, .rgb = 0xD32F2F, .listed = true});
    w.shape(21, false, 0x332E5BFFU, 0xFF2E5BFFU, 2.0F, {park, pond});
    w.shape(22, true, 0, 0xFF2E5BFFU, 4.0F, {quay});
    return w.bytes;
}

} // namespace

TEST_CASE("chosen block: what ChosenBlock.kt writes reads back field for field") {
    const std::vector<std::byte> block = sample();
    const auto read = read_chosen_block(block);
    ATLAS_REQUIRE(read.has_value());
    CHECK(read->left_out.empty());
    const Chosen& c = read->chosen;
    ATLAS_REQUIRE(c.buildings.size() == 2);
    CHECK(c.buildings[0] == ChosenBuilding{.key = 11, .id = 266616341, .relation = false, .rgb = 0x2E5BFF});
    CHECK(c.buildings[1] == ChosenBuilding{.key = 12, .id = 1234, .relation = true, .rgb = 0xD32F2F, .listed = true});
    ATLAS_REQUIRE(c.shapes.size() == 2);
    CHECK(c.shapes[0].key == 21);
    CHECK(!c.shapes[0].line);
    CHECK(c.shapes[0].fill == 0x332E5BFFU);
    CHECK(c.shapes[0].stroke == 0xFF2E5BFFU);
    CHECK(c.shapes[0].width_dp == 2.0F);
    ATLAS_REQUIRE(c.shapes[0].rings.size() == 2);
    CHECK(c.shapes[0].rings[0] == park);
    CHECK(c.shapes[0].rings[1] == pond);
    CHECK(c.shapes[1].key == 22);
    CHECK(c.shapes[1].line);
    ATLAS_REQUIRE(c.shapes[1].rings.size() == 1);
    CHECK(c.shapes[1].rings[0] == quay); // a line of two points is one
    // the look is the core's, never the app's
    CHECK(c.look == (chosen_look::rim | chosen_look::tint));
    // nothing chosen: an empty block
    Writer none;
    none.head(0, 0);
    const auto empty = read_chosen_block(none.bytes);
    ATLAS_REQUIRE(empty.has_value());
    CHECK(empty->chosen.buildings.empty());
    CHECK(empty->chosen.shapes.empty());
}

TEST_CASE("chosen block: a block that does not read is refused whole, cut short at any byte or running on") {
    const std::vector<std::byte> block = sample();
    // cut short anywhere
    for (std::size_t n = 0; n < block.size(); ++n) {
        CAPTURE(n);
        CHECK(!read_chosen_block(std::span(block).first(n)).has_value());
    }
    // running on
    std::vector<std::byte> more = block;
    more.push_back(std::byte{0});
    CHECK(!read_chosen_block(more).has_value());
    // another magic
    std::vector<std::byte> other = block;
    other[0] = std::byte{'X'};
    CHECK(!read_chosen_block(other).has_value());
    // a flag that is none (a building's relation of 2, a shape's line of 2) and a zero byte that is not
    const auto with = [&](std::size_t at, std::uint8_t v) {
        std::vector<std::byte> b = block;
        b[at] = std::byte{v};
        return read_chosen_block(b).has_value();
    };
    constexpr std::size_t first_building = 12;
    constexpr std::size_t first_shape = 12 + (2 * 20);
    CHECK(with(first_building + 4, 1));  // a relation: reads
    CHECK(!with(first_building + 4, 2)); // relation
    CHECK(!with(first_building + 5, 2)); // listed
    CHECK(!with(first_building + 6, 1)); // its zero bytes
    CHECK(!with(first_building + 7, 1));
    CHECK(!with(first_shape + 4, 2)); // line
    CHECK(!with(first_shape + 5, 1)); // its zero bytes
    CHECK(!with(first_shape + 7, 1));
    // counts larger than the block: refused, nothing made of them
    for (const std::uint32_t claimed : {3U, 1000U, 0xFFFF'FFFFU}) {
        Writer w;
        w.head(claimed, 0);
        w.building({.key = 1, .id = 1, .rgb = 0});
        CHECK(!read_chosen_block(w.bytes).has_value());
        Writer s;
        s.head(0, claimed);
        s.shape(1, true, 0, 0xFF000000U, 2.0F, {quay});
        CHECK(!read_chosen_block(s.bytes).has_value());
        Writer r;
        r.head(0, 1);
        r.put(std::uint32_t{1}).put(std::uint8_t{1}).put(std::uint8_t{0}).put(std::uint16_t{0});
        r.put(std::uint32_t{0}).put(0xFF000000U).put(2.0F).put(claimed); // rings
        CHECK(!read_chosen_block(r.bytes).has_value());
        Writer p;
        p.head(0, 1);
        p.put(std::uint32_t{1}).put(std::uint8_t{1}).put(std::uint8_t{0}).put(std::uint16_t{0});
        p.put(std::uint32_t{0}).put(0xFF000000U).put(2.0F).put(std::uint32_t{1}).put(claimed); // points
        p.put(1.0).put(2.0);
        CHECK(!read_chosen_block(p.bytes).has_value());
    }
}

TEST_CASE("chosen block: a shape that cannot be drawn is left out with a line, the rest kept") {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    struct Case {
        const char* what;
        bool line;
        float width;
        std::vector<Ring> rings;
    };
    const std::vector<Case> cases{
        {"no rings", false, 2.0F, {}},
        {"a ring of no points", false, 2.0F, {Ring{}}},
        {"a line of one point", true, 4.0F, {Ring{{52.37, 4.88}}}},
        {"a polygon of two points", false, 2.0F, {Ring{{52.37, 4.88}, {52.38, 4.89}}}},
        {"a polygon of three, closed by its first", false, 2.0F, {Ring{{52.37, 4.88}, {52.38, 4.89}, {52.37, 4.88}}}},
        {"a latitude not a number", false, 2.0F, {Ring{{nan, 4.88}, {52.38, 4.89}, {52.37, 4.90}}}},
        {"a longitude not finite", true, 4.0F, {Ring{{52.37, inf}, {52.38, 4.89}}}},
        {"a latitude past the pole", true, 4.0F, {Ring{{91.0, 4.88}, {52.38, 4.89}}}},
        {"a longitude past the date line", true, 4.0F, {Ring{{52.37, 181.0}, {52.38, 4.89}}}},
        {"a width not a number", true, std::numeric_limits<float>::quiet_NaN(), {quay}},
        {"a width of none", true, 0.0F, {quay}},
        {"a width past the widest", false, Chosen::max_width_dp * 2, {park}},
    };
    for (const Case& c : cases) {
        CAPTURE(c.what);
        Writer w;
        w.head(0, 3);
        w.shape(1, false, 0x33000000U, 0xFF000000U, 2.0F, {park});
        w.shape(2, c.line, 0x33000000U, 0xFF000000U, c.width, c.rings);
        w.shape(3, true, 0, 0xFF000000U, 4.0F, {quay});
        const auto read = read_chosen_block(w.bytes);
        ATLAS_REQUIRE(read.has_value());
        ATLAS_REQUIRE(read->chosen.shapes.size() == 2);
        CHECK(read->chosen.shapes[0].key == 1);
        CHECK(read->chosen.shapes[1].key == 3);
        ATLAS_REQUIRE(read->left_out.size() == 1);
        CHECK(read->left_out[0].find("key 2") != std::string::npos);
    }
    // a polygon's hole of two points is left out, its outer ring kept
    Writer w;
    w.head(0, 1);
    w.shape(5, false, 0x33000000U, 0xFF000000U, 2.0F, {park, Ring{{52.3680, 4.9085}, {52.3678, 4.9085}}});
    const auto read = read_chosen_block(w.bytes);
    ATLAS_REQUIRE(read.has_value());
    ATLAS_REQUIRE(read->chosen.shapes.size() == 1);
    CHECK(read->chosen.shapes[0].rings.size() == 1);
    CHECK(read->left_out.size() == 1);
}

TEST_CASE("chosen block: a million points, and points and buildings past the bounds, are left out, the block read") {
    // a shape of a million points: left out whole, quickly, its neighbours kept
    Ring million;
    million.reserve(1'000'000);
    for (int i = 0; i < 1'000'000; ++i)
        million.push_back({52.0 + (i * 1e-7), 4.0 + atlas::pymath::sin(i * 1e-3) * 1e-3});
    Writer w;
    w.head(1, 3);
    w.building({.key = 1, .id = 266616341, .rgb = 0x2E5BFF});
    w.shape(2, false, 0x33000000U, 0xFF000000U, 2.0F, {park});
    w.shape(3, true, 0, 0xFF000000U, 4.0F, {million});
    w.shape(4, true, 0, 0xFF000000U, 4.0F, {quay});
    const auto started = std::chrono::steady_clock::now();
    const auto read = read_chosen_block(w.bytes);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    ATLAS_REQUIRE(read.has_value());
    CHECK(read->chosen.buildings.size() == 1);
    ATLAS_REQUIRE(read->chosen.shapes.size() == 2);
    CHECK(read->chosen.shapes[0].key == 2);
    CHECK(read->chosen.shapes[1].key == 4);
    ATLAS_REQUIRE(read->left_out.size() == 1);
    CHECK(read->left_out[0].find("key 3") != std::string::npos);
    MESSAGE("a million points read past in " << ms << " ms");
    CHECK(ms < 2000.0);
    // shapes past the bound of points altogether: the first ones kept while they fit, each one past it left out
    Ring half;
    for (std::size_t i = 0; i < (Chosen::max_points / 2) - 1; ++i)
        half.push_back({52.0 + (static_cast<double>(i) * 1e-6), 4.0});
    Writer p;
    p.head(0, 4);
    p.shape(1, true, 0, 0xFF000000U, 4.0F, {half});
    p.shape(2, true, 0, 0xFF000000U, 4.0F, {half});
    p.shape(3, true, 0, 0xFF000000U, 4.0F, {half}); // past the bound
    p.shape(4, true, 0, 0xFF000000U, 4.0F, {quay}); // fits after it
    const auto points = read_chosen_block(p.bytes);
    ATLAS_REQUIRE(points.has_value());
    ATLAS_REQUIRE(points->chosen.shapes.size() == 3);
    CHECK(points->chosen.shapes[0].key == 1);
    CHECK(points->chosen.shapes[1].key == 2);
    CHECK(points->chosen.shapes[2].key == 4);
    std::size_t total = 0;
    for (const GroundShape& g : points->chosen.shapes) {
        for (const Ring& r : g.rings) total += r.size();
    }
    CHECK(total <= Chosen::max_points);
    ATLAS_REQUIRE(points->left_out.size() == 1);
    CHECK(points->left_out[0].find("key 3") != std::string::npos);
    // buildings past their bound, and one of no id: left out, one line for those past the bound
    Writer b;
    const std::uint32_t many = Chosen::max_buildings + 10;
    b.head(many + 1, 0);
    b.building({.key = 99, .id = 0, .rgb = 0});
    for (std::uint32_t i = 0; i < many; ++i) {
        b.building({.key = i + 1, .id = 1000 + i, .rgb = 0x2E5BFF, .listed = i > 0});
    }
    const auto buildings = read_chosen_block(b.bytes);
    ATLAS_REQUIRE(buildings.has_value());
    ATLAS_REQUIRE(buildings->chosen.buildings.size() == Chosen::max_buildings);
    CHECK(buildings->chosen.buildings.front().key == 1);
    CHECK(buildings->chosen.buildings.back().key == Chosen::max_buildings);
    CHECK(buildings->left_out.size() == 2);
}

TEST_CASE("chosen block: the pin's rule: a shape under the bound or not drawn shows its pin, over it none") {
    const std::vector<ShownShape> shown{{.key = 7, .span_px = 200.0F}, {.key = 8, .span_px = 40.0F}};
    constexpr double bound = 78.0;          // 30 dp at 2.6
    CHECK(pin_gives_way(shown, 7, bound));  // drawn, over the bound: no pin
    CHECK(!pin_gives_way(shown, 8, bound)); // drawn, under it: the pin
    CHECK(!pin_gives_way(shown, 9, bound)); // not drawn: the pin
    CHECK(!pin_gives_way(shown, 0, bound)); // a marker naming no shape: the pin
    CHECK(!pin_gives_way({}, 7, bound));    // nothing drawn
    // at the bound itself the shape stands for it
    const std::vector<ShownShape> at{{.key = 7, .span_px = 78.0F}};
    CHECK(pin_gives_way(at, 7, bound));
    // never neither: whatever is drawn, a pin that gives way has its shape drawn over the bound
    for (const float span : {0.0F, 1.0F, 77.9F, 78.0F, 500.0F, std::numeric_limits<float>::quiet_NaN()}) {
        for (const bool drawn : {false, true}) {
            std::vector<ShownShape> s;
            if (drawn) s.push_back({.key = 3, .span_px = span});
            CAPTURE(span);
            CAPTURE(drawn);
            CHECK(pin_gives_way(s, 3, bound) == (drawn && static_cast<double>(span) >= bound));
        }
    }
}
