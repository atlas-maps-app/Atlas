// Which of the buildings' near cells can draw this frame (passes/Walls.hpp): the tiles with a building nearer than the
// cells' reach, found in the frame's ranks, and in such a tile the cells with one of those buildings. Plain loops over
// the ranks' and the items' columns, apart from the pass, so a test gives them columns of its own.
#pragma once

#include "base/column.hpp"
#include "geometry/Walls.hpp"
#include "twin/building/BuildingShader.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <vector>

namespace atlas::passes {

/// Whether rank table entry `rank` draws its building's near variant (the cells' reach: building.slangh's
/// BUILDING_DETAIL_NEAR, which building_shape tests).
[[nodiscard]] inline bool near_rank(std::uint32_t rank) noexcept {
    return rank != shaders::RANK_NONE && (shaders::rank_detail(rank) & shaders::BUILDING_DETAIL_NEAR) != 0U;
}

/// The columns the near tiles are found in, each by the items' rows: the frame's ranks' (frame::Ranks) and the items'
/// own (scene::ItemTable).
struct NearColumns {
    std::span<const double> depth;
    std::span<const std::uint32_t> table;
    std::span<const std::uint16_t> kinds;
    std::span<const std::uint32_t> tiles;
};

/// The tiles with an item of kind `kind` nearer than the cells' reach (its rank draws the near variant), each once,
/// into `out`: only theirs can draw their near cells. `order` is the ranks', far to near, so those items are among its
/// last rows. A column shorter than the depths stops before the walk; a row of the order is checked once, at its depth.
inline void near_tiles(std::span<const std::uint32_t> order, const NearColumns& columns, std::uint16_t kind,
                       std::vector<std::uint32_t>& out) {
    out.clear();
    const std::span<const double> depths = columns.depth;
    const std::size_t rows = depths.size();
    const std::uint32_t* const table = column(columns.table, rows);
    const std::uint16_t* const kinds = column(columns.kinds, rows);
    const std::uint32_t* const tiles = column(columns.tiles, rows);
    for (const std::uint32_t row : std::views::reverse(order)) {
        const double depth = depths[row];          // the row's one check, against the columns' length
        if (depth >= geometry::cells_reach) break; // so is every row before it: no near variant there
        if (kinds[row] != kind || !near_rank(table[row])) continue;
        if (std::ranges::find(out, tiles[row]) == out.end()) out.push_back(tiles[row]);
    }
}

/// The cells of `cells` whose near cells can draw this frame: those with an item (`items`, cell c's from first[c] to
/// first[c + 1]: BuildingTile::near_items) whose rank entry, through the tile's item rows `rows` and the frame's rank
/// table `ranks`, draws the near variant. An item the frame cannot look up counts as near, so its cell's near cells
/// are drawn as before. A cell's items are checked once, all of them, before they are read.
[[nodiscard]] inline std::uint64_t near_cells(std::span<const std::uint32_t> first,
                                              std::span<const std::uint16_t> items, std::uint64_t cells,
                                              std::span<const std::uint32_t> rows,
                                              std::span<const std::uint32_t> ranks) noexcept {
    std::uint64_t out = 0;
    const std::size_t n = !first.empty() ? first.size() - 1 : 0;
    for (std::size_t c = 0; c < n && c < 64; ++c) {
        if (((cells >> c) & 1U) == 0) continue;
        for (const std::uint16_t item : items.subspan(first[c], first[c + 1] - first[c])) {
            if (item >= rows.size() || rows[item] >= ranks.size() || near_rank(ranks[rows[item]])) {
                out |= std::uint64_t{1} << c;
                break;
            }
        }
    }
    return out;
}

} // namespace atlas::passes
