// The buildings' near tiles and near cells (passes/NearCells.hpp): what the two loops find, and that a row or a column
// that does not fit stops them. The columns lie in arrays a row longer than they are, so nothing but the checks has a
// reason to stop a read past a column's end.
#include "passes/NearCells.hpp"
#include "tests/base/death.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

using namespace atlas;

namespace {

constexpr std::uint16_t building = 7;
constexpr std::size_t rows = 5;

/// Five rows and one past them, far to near as the ranks' order has them: a building beyond the cells' reach, two near
/// ones of tile 21, a tree, a near building of tile 23; the sixth a near building of tile 24.
struct Rows {
    std::uint32_t near = shaders::rank_entry(100U, shaders::BUILDING_DETAIL_NEAR);
    std::array<double, rows + 1> depth{500.0, 400.0, 300.0, 200.0, 100.0, 50.0};
    std::array<std::uint32_t, rows + 1> table{shaders::rank_entry(99U, 0U), near, near, near, near, near};
    std::array<std::uint16_t, rows + 1> kinds{building, building, building, 3, building, building};
    std::array<std::uint32_t, rows + 1> tiles{20, 21, 21, 22, 23, 24};

    [[nodiscard]] passes::NearColumns columns() const {
        return {.depth = std::span(depth).first(rows),
                .table = std::span(table).first(rows),
                .kinds = std::span(kinds).first(rows),
                .tiles = std::span(tiles).first(rows)};
    }
};

/// How the walk over `order` ends in a child.
[[nodiscard]] test::Death walk(std::span<const std::uint32_t> order, const passes::NearColumns& columns) {
    return test::run_in_child([&] {
        std::vector<std::uint32_t> out;
        passes::near_tiles(order, columns, building, out);
    });
}

} // namespace

TEST_CASE("near tiles: each tile with a building nearer than the cells' reach once, the nearest first") {
    const Rows r;
    const std::array<std::uint32_t, rows> order{0, 1, 2, 3, 4};
    std::vector<std::uint32_t> out{99};
    passes::near_tiles(order, r.columns(), building, out);
    CHECK(out == std::vector<std::uint32_t>{23, 21});
    passes::near_tiles({}, r.columns(), building, out);
    CHECK(out.empty());
}

TEST_CASE("near tiles: a row equal to the columns' length stops the walk, and the last row does not") {
    const Rows r;
    const std::array<std::uint32_t, 2> last{0, rows - 1};
    const std::array<std::uint32_t, 2> past{0, rows};
    CHECK(walk(last, r.columns()).signal == 0);
    const auto death = walk(past, r.columns());
    INFO("signal " << death.signal << ", stderr: " << death.stderr_text);
    CHECK(death.trapped());
}

TEST_CASE("near tiles: a column a row shorter than the depths stops before the walk, though no row reads its end") {
    const Rows r;
    const std::array<std::uint32_t, 1> order{1}; // the short columns hold it
    CHECK(walk(order, r.columns()).signal == 0);
    for (int column = 0; column < 3; ++column) {
        passes::NearColumns c = r.columns();
        if (column == 0) c.table = c.table.first(rows - 1);
        if (column == 1) c.kinds = c.kinds.first(rows - 1);
        if (column == 2) c.tiles = c.tiles.first(rows - 1);
        const auto death = walk(order, c);
        INFO("column " << column << ", signal " << death.signal << ", stderr: " << death.stderr_text);
        CHECK(death.trapped());
    }
}

TEST_CASE("near cells: a cell with a near item, or one the frame cannot look up, and no other") {
    const Rows r;
    // the tile's items by their rows; cell 0 has the far one, cell 1 the far and a near one, cell 2 one past the
    // tile's rows, cell 3 none
    const std::array<std::uint32_t, 2> item_rows{0, 1};
    const std::array<std::uint32_t, 5> first{0, 1, 3, 4, 4};
    const std::array<std::uint16_t, 4> items{0, 0, 1, 2};
    CHECK(passes::near_cells(first, items, 0b1111U, item_rows, r.columns().table) == 0b0110U);
    CHECK(passes::near_cells(first, items, 0b1101U, item_rows, r.columns().table) == 0b0100U);
    CHECK(passes::near_cells({}, {}, 0b1111U, item_rows, r.columns().table) == 0U);
}

TEST_CASE("near cells: a list an item short of its cell's end stops before the cell, though its first item is near") {
    const Rows r;
    const std::array<std::uint32_t, 1> item_rows{1};
    const std::array<std::uint32_t, 2> first{0, 2};
    const std::array<std::uint16_t, 2> items{0, 0};
    const auto cells = [&](std::size_t held) {
        return test::run_in_child([&, held] {
            const volatile std::uint64_t out =
                passes::near_cells(first, std::span(items).first(held), 1U, item_rows, r.columns().table);
            (void)out;
        });
    };
    CHECK(cells(2).signal == 0);
    const auto death = cells(1);
    INFO("signal " << death.signal << ", stderr: " << death.stderr_text);
    CHECK(death.trapped());
}
