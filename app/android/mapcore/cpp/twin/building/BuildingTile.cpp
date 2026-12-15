// The buildings' records in the walls heap (twin/building/BuildingTile.hpp).
#include "twin/building/BuildingTile.hpp"

#include "base/assert.hpp"
#include "base/pymath/PyMath.hpp"
#include "geometry/ChurchWindows.hpp"
#include "geometry/Ground.hpp"
#include "twin/building/BuildingShader.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace atlas::passes {

namespace {

using Words = std::array<std::uint32_t, 4>;

/// Whether a near cell's place on its wall fits the cells' record (a byte each of its wall's columns and rows).
[[nodiscard]] bool cells_record_holds(const geometry::Prim& q) noexcept {
    return q.ncol >= 1 && q.ncol <= 0xFF && q.nrow >= 1 && q.nrow <= 0xFF && q.part < q.ncol * q.nrow;
}

[[nodiscard]] std::uint32_t bits(float v) noexcept { return std::bit_cast<std::uint32_t>(v); }

[[nodiscard]] float f32(double v) noexcept { return static_cast<float>(v); }

static_assert(geometry::prim_flag::near == shaders::BUILDING_NEAR &&
                  geometry::prim_flag::far == shaders::BUILDING_FAR &&
                  geometry::prim_flag::weather == shaders::BUILDING_WEATHER &&
                  geometry::prim_flag::dry == shaders::BUILDING_DRY &&
                  geometry::prim_flag::eaves == shaders::BUILDING_EAVES &&
                  geometry::prim_flag::kit == shaders::BUILDING_KIT &&
                  geometry::prim_flag::edge == shaders::BUILDING_EDGE &&
                  geometry::prim_flag::triangle == shaders::BUILDING_TRIANGLE &&
                  geometry::prim_flag::polygon == shaders::BUILDING_POLYGON &&
                  geometry::prim_flag::stroke_fine == shaders::BUILDING_STROKE_FINE &&
                  geometry::prim_flag::stroke_wide == shaders::BUILDING_STROKE_WIDE &&
                  geometry::prim_flag::stroke_cabin == shaders::BUILDING_STROKE_CABIN &&
                  geometry::prim_flag::outline == shaders::BUILDING_OUTLINE &&
                  geometry::prim_flag::outline_last == shaders::BUILDING_OUTLINE_LAST,
              "geometry/Walls.hpp's prim_flag and building.slangh's flags");
static_assert(geometry::window_flag::shop_floor == shaders::BUILDING_WINDOW_SHOP_FLOOR &&
                  geometry::window_flag::warehouse == shaders::BUILDING_WINDOW_WAREHOUSE &&
                  geometry::window_flag::church == shaders::BUILDING_WINDOW_CHURCH &&
                  geometry::window_flag::plinth == shaders::BUILDING_WINDOW_PLINTH &&
                  geometry::window_flag::cornice == shaders::BUILDING_WINDOW_CORNICE &&
                  geometry::window_flag::glazing == shaders::BUILDING_WINDOW_GLAZING &&
                  geometry::no_facade == shaders::BUILDING_NO_FACADE &&
                  static_cast<std::uint32_t>(geometry::WindowStyle::plain) == shaders::BUILDING_WINDOW_PLAIN &&
                  static_cast<std::uint32_t>(geometry::WindowStyle::modern) == shaders::BUILDING_WINDOW_MODERN &&
                  static_cast<std::uint32_t>(geometry::WindowStyle::paris) == shaders::BUILDING_WINDOW_PARIS &&
                  static_cast<std::uint32_t>(geometry::WindowStyle::cabin) == shaders::BUILDING_WINDOW_CABIN &&
                  geometry::window_slots == shaders::BUILDING_WINDOW_SILLS + 1,
              "geometry/Walls.hpp's windows and windows.slangh's");

/// Two runs this close (primitives of cells not drawn between them) are drawn as one.
constexpr std::uint32_t run_gap = 512;

static_assert(shaders::BUILDING_LEAN_PRIM_VECTORS == 3 && shaders::BUILDING_LEAN_FACE_VECTORS == 1 &&
                  shaders::BUILDING_LIST_CELLS == 1 && shaders::BUILDING_LIST_LEAN == 2,
              "BuildingTile's prim_vectors, face_vectors and list_mode and building.slangh's");

/// A level's tile's grid (building.slangh's building_grid_point): per axis its points' least snapped down to a multiple
/// of its step, the least power of two from which each of them lies within 65535 steps and fewer than 2^24 steps from
/// 0, so that the float sums the GPU and the twin make of its steps are exact. Its points are those within grid_reach
/// of the tile's corner (heap_words' take): the others, which no building has (a height past 100 km from a pack's
/// value), are held at its edge (steps), so they neither coarsen every other building's grid nor leave it unbounded.
constexpr double grid_reach = 100'000.0;

struct Grid {
    std::array<double, 3> lo{};
    std::array<int, 3> e{};

    explicit Grid(const std::array<double, 3>& least, const std::array<double, 3>& most) {
        for (std::size_t i = 0; i < 3; ++i) {
            const double a = least.at(i) <= most.at(i) ? least.at(i) : 0.0; // no points: any grid
            const double z = least.at(i) <= most.at(i) ? most.at(i) : 0.0;
            int k = -24;
            for (; k <= 127; ++k) { // within grid_reach, a step of 4 m at most (k = 2)
                const double step = std::ldexp(1.0, k);
                const double from = std::floor(a / step) * step;
                if ((z - from) / step <= 65535.0 && std::max(std::abs(from), std::abs(z)) / step < 16'000'000.0) {
                    lo.at(i) = from;
                    break;
                }
            }
            ATLAS_ASSERT(k <= 127, "a level's tile too large for its grid's steps");
            e.at(i) = k;
        }
    }

    [[nodiscard]] double step(std::size_t i) const { return std::ldexp(1.0, e.at(i)); }
    /// The steps of tile-local coordinate `v` along axis i.
    [[nodiscard]] std::uint32_t steps(std::size_t i, double v) const {
        const double q = std::round((v - lo.at(i)) / step(i));
        if (!(q > 0.0)) return 0; // NaN too
        return q < 65535.0 ? static_cast<std::uint32_t>(q) : 65535U;
    }
    /// The point `q` steps along axis i, as the GPU's float sum makes it (exact).
    [[nodiscard]] float point(std::size_t i, std::uint32_t q) const {
        return f32(lo.at(i) + (static_cast<double>(q) * step(i)));
    }
    [[nodiscard]] Words words() const {
        const auto byte = [this](std::size_t i) { return static_cast<std::uint32_t>(e.at(i) + 128); };
        return {bits(f32(lo[0])), bits(f32(lo[1])), bits(f32(lo[2])), byte(0) | (byte(1) << 8U) | (byte(2) << 16U)};
    }
};

} // namespace

std::vector<std::array<std::uint32_t, 4>> heap_words(const geometry::TileBuildings& g, double origin_x, double origin_z,
                                                     BuildingTile& layout) {
    namespace gm = atlas::geometry;
    // The edged list without the near cells, which the frame cuts from their walls (stage T writes a wall's one cell,
    // then its cells), and the near cells' records: per tile cell, its edged primitives and its near cells.
    const std::size_t grid = !g.edged_first.empty() ? g.edged_first.size() - 1 : 0;
    std::vector<const gm::Prim*> edged;
    edged.reserve(g.edged.size());
    std::vector<std::uint16_t> wall_near; // per edged record: its near slot as the heap holds it
    std::vector<std::uint16_t> wall_also; // per edged record: the flags it is drawn with besides its own
    std::vector<std::array<std::uint32_t, 2>> cells;
    // per primitive of stage T's edged list, its place in the heap's (the near cells leave it), for the windowed walls
    std::vector<std::uint32_t> heap_of(g.edged.size(), 0);
    layout.edged_first.assign(grid + 1, 0);
    layout.cells_first.assign(grid + 1, 0);
    layout.near_items_first.assign(grid + 1, 0);
    layout.near_items.clear();
    for (std::size_t c = 0; c < grid; ++c) {
        layout.edged_first[c] = static_cast<std::uint32_t>(edged.size());
        layout.cells_first[c] = static_cast<std::uint32_t>(cells.size());
        layout.near_items_first[c] = static_cast<std::uint32_t>(layout.near_items.size());
        std::size_t wall = SIZE_MAX; // the edged record of the last wall drawn only far
        for (std::uint32_t i = g.edged_first[c]; i < g.edged_first[c + 1]; ++i) {
            const gm::Prim& q = g.edged[i];
            const bool near_cell = q.kind == gm::PrimKind::cell && (q.flags & gm::prim_flag::near) != 0 &&
                                   (q.flags & gm::prim_flag::far) == 0;
            if (!near_cell) {
                if (q.kind == gm::PrimKind::cell && (q.flags & gm::prim_flag::near) == 0) wall = edged.size();
                heap_of[i] = static_cast<std::uint32_t>(edged.size());
                edged.push_back(&q);
                wall_near.push_back(q.near_slot);
                wall_also.push_back(0);
                continue;
            }
            ATLAS_ASSERT(wall != SIZE_MAX, "a near cell before its wall");
            const gm::Prim& w = *edged[wall];
            ATLAS_ASSERT(w.item == q.item && w.face == q.face && q.sample == w.sample + 1 + q.part,
                         "a near cell that is not its wall's: its item, face and sample after the wall's");
            if (!cells_record_holds(q)) {
                // a wall of more cells than the cells' record holds (over 255 bays of 9 m: a wall past 2.3 km, a
                // node mapped a degree off): its cells left out, its one cell drawn near too at the first cell's slot,
                // as a wall of one cell is (the shader draws a far wall's cells, never the far wall, up close)
                if (q.part == 0) {
                    wall_near[wall] = q.near_slot;
                    wall_also[wall] = gm::prim_flag::near;
                }
                continue;
            }
            if (q.part == 0) wall_near[wall] = q.near_slot;
            ATLAS_ASSERT(q.near_slot == wall_near[wall] + q.part, "a wall's cells' slots not in a run");
            cells.push_back({static_cast<std::uint32_t>(wall),
                             std::uint32_t{q.part} | (std::uint32_t{q.ncol} << 16U) | (std::uint32_t{q.nrow} << 24U)});
            layout.near_items.push_back(static_cast<std::uint16_t>(q.item)); // below the 0x10000 items asserted
        }
        // the cell's items with near cells, once each
        const auto from = layout.near_items.begin() + layout.near_items_first[c];
        std::ranges::sort(from, layout.near_items.end());
        const auto repeated = std::ranges::unique(from, layout.near_items.end());
        layout.near_items.erase(repeated.begin(), repeated.end());
    }
    layout.edged_first[grid] = static_cast<std::uint32_t>(edged.size());
    layout.cells_first[grid] = static_cast<std::uint32_t>(cells.size());
    layout.near_items_first[grid] = static_cast<std::uint32_t>(layout.near_items.size());
    layout.plain_first = g.plain_first;
    layout.windows_first = g.window_walls_first;
    const auto e = static_cast<std::uint32_t>(edged.size());
    const auto p = static_cast<std::uint32_t>(g.plain.size());
    const auto n = static_cast<std::uint32_t>(cells.size());
    const auto ww = static_cast<std::uint32_t>(g.window_walls.size());
    const auto f = static_cast<std::uint32_t>(g.faces.size());
    const auto k = static_cast<std::uint32_t>(g.items.size());
    ATLAS_ASSERT(k <= 0x1'0000U, "a tile with more buildings than the primitives' 16 bits of item hold");
    ATLAS_ASSERT(e <= shaders::BUILDING_WINDOW_WALL_BITS, "a tile with more walls than a windowed wall's 24 bits hold");
    ATLAS_ASSERT(!g.lean || (n == 0 && ww == 0), "a level's tile with near cells or windowed walls (its records lean)");
    layout.lean = g.lean;
    const std::uint32_t pv = layout.prim_vectors();
    layout.edged = e;
    layout.plain = p;
    layout.cells = n;
    layout.window_walls = ww;
    layout.windows = g.windows;
    layout.faces = f;
    layout.items = k;
    layout.grid_at = 0;
    layout.prims_at = g.lean ? 1 : 0; // a lean tile's grid first
    layout.cells_at = layout.prims_at + ((e + p) * pv);
    layout.windows_at = layout.cells_at + ((n + 1) / 2);
    layout.faces_at = layout.windows_at + ww;
    layout.colours_at = layout.faces_at + (f * layout.face_vectors());
    layout.reveals_at = layout.colours_at + f;                  // two areas of two words a face: f uint4
    layout.facades_at = layout.reveals_at + ((2 * ww) + 3) / 4; // two areas of a word a windowed wall
    layout.rows_at = layout.facades_at + ((k + 3) / 4);         // a word an item
    layout.vectors = layout.rows_at + ((k + 3) / 4);
    std::vector<Words> out(layout.vectors, Words{0, 0, 0, 0});
    const auto local = [&](const gm::V3& v) {
        return std::array<std::uint32_t, 3>{bits(f32(v.x - origin_x)), bits(f32(v.y)), bits(f32(v.z - origin_z))};
    };
    // each face's flags (the vertex stage's)
    std::vector<std::uint32_t> face_flags(f, 0);
    for (std::uint32_t i = 0; i < f; ++i) {
        const gm::Face& face = g.faces[i];
        std::uint32_t flags = 0;
        if (face.lit == gm::Lit::day) flags |= shaders::BUILDING_FACE_DAY;
        if (face.lit == gm::Lit::level) flags |= shaders::BUILDING_FACE_LEVEL;
        if (!face.facing) flags |= shaders::BUILDING_FACE_BOTH;
        if (face.kit == gm::KitPart::band) flags |= shaders::BUILDING_FACE_BAND;
        if (face.kit == gm::KitPart::corner) flags |= shaders::BUILDING_FACE_CORNER;
        if (face.shape == gm::ShapeGuess::guessed) flags |= shaders::BUILDING_FACE_SHAPE_GUESSED;
        if (face.shape == gm::ShapeGuess::plain) flags |= shaders::BUILDING_FACE_SHAPE_PLAIN;
        if (face.shape == gm::ShapeGuess::box_wall) flags |= shaders::BUILDING_FACE_BOX_WALL;
        face_flags[i] = flags;
    }
    // a level's grid: over every corner, test point and ring point it holds, tile-local
    constexpr double inf = std::numeric_limits<double>::infinity();
    std::array<double, 3> lowest{inf, inf, inf};
    std::array<double, 3> highest{-inf, -inf, -inf};
    if (g.lean) {
        const auto take = [&](const gm::V3& v) {
            const std::array<double, 3> l{v.x - origin_x, v.y, v.z - origin_z};
            for (std::size_t i = 0; i < 3; ++i) {
                if (!(std::abs(l.at(i)) <= grid_reach)) continue; // held at the grid's edge (Grid), NaN too
                lowest.at(i) = std::min(lowest.at(i), l.at(i));
                highest.at(i) = std::max(highest.at(i), l.at(i));
            }
        };
        for (const gm::Prim* q : edged) std::ranges::for_each(q->p, take);
        for (const gm::Prim& q : g.plain) std::ranges::for_each(q.p, take);
        for (const gm::Face& face : g.faces) take(face.test);
        for (const gm::Polygon& poly : g.polygons) std::ranges::for_each(poly.ring, take);
    }
    const Grid lattice(lowest, highest);
    const auto steps = [&](const gm::V3& v) {
        return std::array<std::uint32_t, 3>{lattice.steps(0, v.x - origin_x), lattice.steps(1, v.y),
                                            lattice.steps(2, v.z - origin_z)};
    };
    if (g.lean) {
        out[layout.grid_at] = lattice.words();
        layout.grid_steps = lattice.e;
    }
    const auto put_prim = [&](std::uint32_t at, const gm::Prim& q, std::uint16_t near_slot, std::uint16_t also) {
        const std::array<std::uint32_t, 4> w{q.face, q.sample,
                                             (q.item & 0xFFFFU) | ((std::uint32_t{q.flags} | also) << 16U),
                                             std::uint32_t{near_slot} | (std::uint32_t{q.far_slot} << 16U)};
        if (g.lean) {
            // building_lean_prim's: the corners' steps two a word, then the words, its face's test point and flags
            std::array<std::uint32_t, 12> c{};
            for (std::size_t i = 0; i < 4; ++i) {
                const auto xyz = steps(q.p[i]);
                std::ranges::copy(xyz, c.begin() + static_cast<std::ptrdiff_t>(3 * i));
            }
            const std::array<std::uint32_t, 3> t =
                q.face < f ? steps(g.faces[q.face].test) : std::array<std::uint32_t, 3>{0, 0, 0};
            const std::uint32_t flags = q.face < f ? face_flags[q.face] : 0U;
            out[at] = {c[0] | (c[1] << 16U), c[2] | (c[3] << 16U), c[4] | (c[5] << 16U), w[0]};
            out[at + 1] = {c[6] | (c[7] << 16U), c[8] | (c[9] << 16U), c[10] | (c[11] << 16U), w[1]};
            out[at + 2] = {w[2], w[3], t[0] | (t[2] << 16U), t[1] | (flags << 16U)};
            return;
        }
        for (std::size_t c = 0; c < 4; ++c) {
            const auto xyz = local(q.p[c]);
            out[at + c] = {xyz[0], xyz[1], xyz[2], w[c]};
        }
    };
    for (std::uint32_t i = 0; i < e; ++i) put_prim(layout.prims_at + (i * pv), *edged[i], wall_near[i], wall_also[i]);
    for (std::uint32_t i = 0; i < p; ++i)
        put_prim(layout.prims_at + ((e + i) * pv), g.plain[i], g.plain[i].near_slot, 0);
    for (std::uint32_t i = 0; i < n; ++i) {
        Words& w = out[layout.cells_at + (i / 2)];
        const std::size_t at = std::size_t{2} * (i % 2);
        w[at] = cells[i][0];
        w[at + 1] = cells[i][1];
    }
    // the windowed walls (windows.slangh's BuildingWindowWall), each naming its wall in the heap's edged list, and its
    // windows' place among the tile's by cell and its item (the CPU keeps them for the frame's jobs)
    layout.window_at.assign(std::size_t{ww} + 1, 0);
    layout.window_items.assign(ww, 0);
    layout.window_faces.assign(ww, 0);
    layout.window_flags.assign(ww, 0);
    layout.window_styles.assign(ww, gm::WindowStyle::plain);
    layout.window_churches.assign(ww, 0);
    layout.window_materials.assign(ww, {});
    for (std::uint32_t i = 0; i < ww; ++i) {
        const gm::WindowWall& w = g.window_walls[i];
        layout.window_at[i + 1] = layout.window_at[i] + (std::uint32_t{w.levels} * w.cols);
        layout.window_items[i] = static_cast<std::uint16_t>(g.edged[w.wall].item); // below the 0x10000 items asserted
        layout.window_faces[i] = g.edged[w.wall].face;
        layout.window_flags[i] = w.flags;
        layout.window_styles[i] = w.style;
        // a church's windows' counts in a byte each (the jobs' church word): a wall over 1.5 km or 380 m tall keeps 255
        constexpr std::uint32_t most = gm::most_drawn_church_count;
        if (w.church_windows > 0) {
            layout.window_churches[i] = std::min<std::uint32_t>(w.church_windows, most) |
                                        (std::min<std::uint32_t>(w.church_transoms, most) << 16U);
        }
        if (w.material != gm::Material::none) {
            layout.window_materials[i] = {
                .kind = w.material, .levels = w.levels, .fh = w.fh, .elen = w.elen, .ribs = w.ribs};
        }
        out[layout.windows_at + i] = {
            heap_of[w.wall] | (static_cast<std::uint32_t>(w.style) << shaders::BUILDING_WINDOW_STYLE_SHIFT) |
                (std::uint32_t{w.flags} << shaders::BUILDING_WINDOW_FLAGS_SHIFT),
            w.first,
            std::uint32_t{w.levels} |
                (static_cast<std::uint32_t>(w.material) << shaders::BUILDING_WINDOW_MATERIAL_SHIFT) |
                (std::uint32_t{w.cols} << 16U),
            std::uint32_t{w.near_slot} | (std::uint32_t{w.far_slot} << 16U)};
    }
    // each item's plinth's and cornice's slots (the CPU keeps them for the twin)
    layout.item_facades = g.item_facades;
    layout.item_facades.resize(k, geometry::no_facade);
    for (std::uint32_t i = 0; i < k; ++i) out[layout.facades_at + (i / 4)][i % 4] = layout.item_facades[i];
    // the shop floors' hours (the frame's jobs and the twin light their glazing at night by them)
    layout.hours = g.hours;
    layout.item_hours_first = g.item_hours_first;
    layout.item_hours = g.item_hours;
    // the n-gons whole, for the twin: their rings in the pieces' floats
    layout.rings.clear();
    layout.ring_points.clear();
    layout.ring_off.clear();
    for (const gm::Polygon& poly : g.polygons) {
        if (poly.count == 0) continue; // the frame draws nothing of it
        layout.ring_off.insert(layout.ring_off.end(), poly.off.begin(), poly.off.end());
        if (poly.off.empty()) layout.ring_off.resize(layout.ring_off.size() + poly.ring.size(), 0);
        layout.rings.push_back({.first = static_cast<std::uint32_t>(layout.ring_points.size() / 3),
                                .points = static_cast<std::uint32_t>(poly.ring.size()),
                                .prim = poly.first,
                                .prims = poly.count});
        for (const gm::V3& v : poly.ring) {
            if (g.lean) {
                // on the grid, as its triangles' corners are
                const auto q = steps(v);
                for (std::size_t i = 0; i < 3; ++i) layout.ring_points.push_back(lattice.point(i, q.at(i)));
                continue;
            }
            layout.ring_points.push_back(f32(v.x - origin_x));
            layout.ring_points.push_back(f32(v.y));
            layout.ring_points.push_back(f32(v.z - origin_z));
        }
    }
    // in their pieces' order (stage T sorts the primitives by cell, not the n-gons), as the twin looks them up
    std::ranges::sort(layout.rings, {}, &BuildingRing::prim);
    // each face's geometry for the vertex stage, its light inputs for the CPU's light: an n-gon's area, or a box wall's
    // roof's top (on a level's grid, as the plain top's corners are) in its place
    std::vector<double> areas(f, 0.0);
    for (const gm::Polygon& poly : g.polygons) areas[poly.face] = poly.area;
    for (std::uint32_t i = 0; i < f; ++i) {
        const gm::Face& face = g.faces[i];
        if (face.shape != gm::ShapeGuess::box_wall) continue;
        areas[i] = g.lean ? static_cast<double>(lattice.point(1, lattice.steps(1, face.top))) : face.top;
    }
    layout.lights.resize(f);
    for (std::uint32_t i = 0; i < f; ++i) {
        const gm::Face& face = g.faces[i];
        const std::uint32_t flags = face_flags[i];
        const Words shape{bits(f32(face.normal.x)), bits(f32(face.normal.y)), bits(f32(face.normal.z)),
                          bits(f32(areas[i]))};
        if (g.lean) {
            out[layout.faces_at + i] = shape; // its test point and flags in its primitives'
        } else {
            const auto t = local(face.test);
            out[layout.faces_at + (i * 2)] = shape;
            out[layout.faces_at + (i * 2) + 1] = {t[0], t[1], t[2], flags};
        }
        layout.lights[i] = {.normal = {face.normal.x, face.normal.y, face.normal.z},
                            .base = face.base,
                            .flags = flags,
                            .slot = face.slot};
    }
    // the hoist beams, their ends and their gables' faces in the heap's floats
    layout.beams.clear();
    layout.beams.reserve(g.beams.size());
    const auto floats = [&](const gm::V3& v) {
        return std::array<float, 3>{f32(v.x - origin_x), f32(v.y), f32(v.z - origin_z)};
    };
    for (const gm::RoofBeam& beam : g.beams) {
        if (beam.face >= f) continue;
        const gm::Face& face = g.faces[beam.face];
        layout.beams.push_back({.item = beam.item,
                                .from = floats(beam.from),
                                .to = floats(beam.to),
                                .normal = {f32(face.normal.x), f32(face.normal.y), f32(face.normal.z)},
                                .test = floats(face.test),
                                .near_slot = beam.near_slot,
                                .far_slot = beam.far_slot});
    }
    // a kit roof's tile courses (their corners in frame metres) and its lit ridges
    layout.courses.clear();
    layout.courses.reserve(g.courses.size());
    for (const gm::RoofCourses& c : g.courses) {
        if (c.face >= f) continue;
        const gm::Face& face = g.faces[c.face];
        layout.courses.push_back({.item = c.item,
                                  .pa = {c.pa.x, c.pa.y, c.pa.z},
                                  .pb = {c.pb.x, c.pb.y, c.pb.z},
                                  .qa = {c.qa.x, c.qa.y, c.qa.z},
                                  .qe = {c.qe.x, c.qe.y, c.qe.z},
                                  .origin_x = origin_x,
                                  .origin_z = origin_z,
                                  .normal = {f32(face.normal.x), f32(face.normal.y), f32(face.normal.z)},
                                  .test = floats(face.test),
                                  .k = c.k,
                                  .rstep = c.rstep,
                                  .rgb = c.rgb,
                                  .light = c.face,
                                  .near_slot = c.near_slot,
                                  .far_slot = c.far_slot});
    }
    layout.ridges.clear();
    layout.ridges.reserve(g.ridges.size());
    for (const gm::RoofRidge& r : g.ridges) {
        layout.ridges.push_back({.item = r.item,
                                 .from = floats(r.from),
                                 .to = floats(r.to),
                                 .near_slot = r.near_slot,
                                 .far_slot = r.far_slot});
    }
    // a kit's walls' boards' lines (their walls in frame metres) and eaves' shadows (their corners in the heap's
    // floats)
    layout.kit_walls.clear();
    layout.kit_walls.reserve(g.kit_walls.size());
    // a wall not drawn in its own colour has its lines in the kit's neutral grey, darkened (geometry/Walls.cpp)
    const std::uint32_t neutral_lines = [] {
        const gm::Rgba c = gm::darken(gm::rgba(0x888888U), 0.62);
        return (std::uint32_t{c.r} << 16U) | (std::uint32_t{c.g} << 8U) | std::uint32_t{c.b};
    }();
    for (const gm::KitWall& w : g.kit_walls) {
        if (w.face >= f) continue;
        const gm::Face& face = g.faces[w.face];
        layout.kit_walls.push_back(
            {.item = w.item,
             .a = {w.a.x, w.a.z},
             .ex = w.ex,
             .ez = w.ez,
             .nrm = {w.nrm.x, w.nrm.y, w.nrm.z},
             .y0 = w.y0,
             .top = w.top,
             .origin_x = origin_x,
             .origin_z = origin_z,
             .normal = {f32(face.normal.x), f32(face.normal.y), f32(face.normal.z)},
             .test = floats(face.test),
             .boards = w.boards,
             .spacing = w.spacing,
             .rgb = w.rgb,
             .light = w.rgb == neutral_lines ? no_light : w.face,
             .shadow = w.shadow,
             .shade = {floats(w.shade[0]), floats(w.shade[1]), floats(w.shade[2]), floats(w.shade[3])},
             .lines_near = w.lines_near,
             .lines_far = w.lines_far,
             .shadow_near = w.shadow_near,
             .shadow_far = w.shadow_far});
    }
    // each face's item and whether it is a wall's, from the primitives that draw it
    layout.face_items.assign(f, 0);
    layout.face_walls.assign(f, 0);
    for (const auto* list : {&g.edged, &g.plain}) {
        for (const gm::Prim& q : *list) {
            if (q.face >= f) continue;
            layout.face_items[q.face] = static_cast<std::uint16_t>(q.item); // below the 0x10000 items asserted
            const bool wall = q.kind == gm::PrimKind::cell || q.kind == gm::PrimKind::skillion_wall ||
                              q.kind == gm::PrimKind::hull_wall || q.kind == gm::PrimKind::cabin_wall ||
                              q.kind == gm::PrimKind::gable;
            if (wall) layout.face_walls[q.face] = 1;
        }
    }
    return out;
}

std::uint32_t painted(const style::PaletteBlock* palette, const BuildingLight& light) noexcept {
    if (palette == nullptr) return light.base;
    const std::uint32_t code = light.slot & 0xFFU;
    const bool mapped = (light.slot & style::slot_mapped) != 0U;
    // Atlas's guesses off: a guessed colour, with a slot or without one (a houseboat's paint), is the plain clay
    if (!mapped && (code != 0U || (light.slot & style::slot_guessed) != 0U) &&
        palette->has(style::palette_flag::no_guesses)) {
        return style::plain_building;
    }
    if (code == 0U) return light.base;
    const std::uint32_t own = style::building_today(code);
    // the flat greys: a guessed flat roof moves from its own slot's colour to its mid grey's, the user's or today's
    if (const std::uint32_t grey = (light.slot >> style::slot_grey_shift) & 3U;
        grey != 0U && palette->has(style::palette_flag::flat_greys)) {
        const std::size_t g = style::palette_slot::flat_grey_1 + grey - 1U;
        const std::uint32_t to = palette->colour(g).value_or(style::building_today(static_cast<std::uint32_t>(g)));
        return to == own ? light.base : style::palette_move(light.base, own, to);
    }
    if (mapped && !palette->has(style::palette_flag::mapped_follow)) return light.base;
    return style::paint(palette, code, own, light.base);
}

std::uint32_t repainted(const style::PaletteBlock* palette, const BuildingLight* light, std::uint32_t made) noexcept {
    if (palette == nullptr || light == nullptr) return made;
    const std::uint32_t to = painted(palette, *light);
    return to == light->base ? made : style::palette_move(made, light->base, to);
}

void building_colours(const shaders::Theme& theme, const style::PaletteBlock* palette,
                      std::span<const BuildingLight> lights, std::span<std::uint32_t> out) {
    for (std::size_t i = 0; i < lights.size() && (2 * i) + 1 < out.size(); ++i) {
        const BuildingLight& l = lights[i];
        const std::uint32_t base = painted(palette, l);
        const shaders::double3 rgb{static_cast<double>((base >> 16U) & 0xFFU),
                                   static_cast<double>((base >> 8U) & 0xFFU), static_cast<double>(base & 0xFFU)};
        const shaders::double3 n{l.normal[0], l.normal[1], l.normal[2]};
        const hlsl::uint3 lit = shaders::light_bytes(theme, rgb, n, true);
        const hlsl::uint3 unlit = shaders::light_bytes(theme, rgb, n, false);
        out[2 * i] = lit.x | (lit.y << 8U) | (lit.z << 16U);
        out[(2 * i) + 1] = unlit.x | (unlit.y << 8U) | (unlit.z << 16U);
    }
}

void building_reveals(const shaders::Theme& theme, const style::PaletteBlock* palette,
                      std::span<const BuildingLight> lights, std::span<const std::uint32_t> faces,
                      std::span<std::uint32_t> out) {
    for (std::size_t i = 0; i < faces.size() && i < out.size(); ++i) {
        if (faces[i] >= lights.size()) continue;
        const BuildingLight& l = lights[faces[i]];
        const std::uint32_t base = painted(palette, l);
        // amsterdam.py: tohex(light(th, mulc(base, 0.55), nrm, False))
        const shaders::double3 rgb{static_cast<double>((base >> 16U) & 0xFFU) * 0.55,
                                   static_cast<double>((base >> 8U) & 0xFFU) * 0.55,
                                   static_cast<double>(base & 0xFFU) * 0.55};
        const shaders::double3 n{l.normal[0], l.normal[1], l.normal[2]};
        const hlsl::uint3 c = shaders::light_bytes(theme, rgb, n, false);
        out[i] = c.x | (c.y << 8U) | (c.z << 16U);
    }
}

WindowWidths window_widths(std::uint32_t detail, bool weather, double depth, double focal, double frame_width) {
    // amsterdam.py: fw = max(0.7, 0.07 * cam.focal / max(d, 1)) if deep else 0.7, and the sash bars' max(0.7, 0.045 *
    // cam.focal / max(d, 1)) if deep else max(0.7, 9 / max(d, 1)), each printed '%.1f'
    const auto tenths = [](double v) { return static_cast<std::uint16_t>(std::llround(pymath::round(v, 1) * 10.0)); };
    const bool deep = weather && (detail & shaders::BUILDING_DETAIL_DEEP) != 0U;
    const double d = pymath::max(depth, 1.0);
    WindowWidths w{.frame = tenths(deep ? pymath::max(frame_width, 0.07 * focal / d) : frame_width), .sash = 0};
    if ((detail & shaders::BUILDING_DETAIL_SASH) != 0U) {
        w.sash = tenths(deep ? pymath::max(sash_least, 0.045 * focal / d) : pymath::max(sash_least, 9.0 / d));
    }
    return w;
}

MaterialChoice material_choice(const BuildingTile::MaterialWall& m, bool night, double depth, double focal) {
    // amsterdam.py's material_face: ppm = cam.focal / max(d, 1); lv = max(1, b['levels']); fh = (top - y0) / lv
    using M = geometry::Material;
    constexpr std::int64_t most = 0xF'FFFF; // n's 20 bits: a wall of 1,500 km
    const double ppm = focal / pymath::max(depth, 1.0);
    const std::uint32_t lv = std::max<std::uint32_t>(1, m.levels);
    MaterialChoice c;
    switch (m.kind) {
    case M::glass: {
        // its glass; its floors `for r in range(1, lv)` where fh * ppm > 2.4; its mullions: step = 1.5 if 1.5 * ppm >=
        // 3.2 else (3.0 if 3.0 * ppm >= 3.2 else None), n = int(elen / step), `for k in range(1, n)` where n > 1
        c.fills = 1;
        const std::uint32_t floors = m.fh * ppm > 2.4 ? lv - 1 : 0;
        const double step = 1.5 * ppm >= 3.2 ? 1.5 : (3.0 * ppm >= 3.2 ? 3.0 : 0.0);
        const std::int64_t n = step != 0.0 ? std::min(static_cast<std::int64_t>(m.elen / step), most) : 0;
        c.lines = floors + (n > 1 ? static_cast<std::uint32_t>(n - 1) : 0U);
        c.counts = floors | (static_cast<std::uint32_t>(n) << 12U);
        break;
    }
    case M::metal: {
        // by day: step = 1.0 if ppm >= 2.6 else (2.0 if ppm >= 1.4 else None), n = int(elen / step), `for k in
        // range(1, n)`, the path where any
        const double step = ppm >= 2.6 ? 1.0 : (ppm >= 1.4 ? 2.0 : 0.0);
        if (night || step == 0.0) break;
        const std::int64_t n = std::min(static_cast<std::int64_t>(m.elen / step), most);
        if (n <= 1) break;
        c.lines = static_cast<std::uint32_t>(n - 1);
        c.counts = static_cast<std::uint32_t>(n) << 12U;
        c.ribs = m.ribs;
        break;
    }
    case M::balconies: {
        // where fh * ppm > 2.2: rows = [2] + ([lv - 1] if lv >= 6 else []), stroke-width "%.2f" % max(0.6, 0.14 * ppm)
        if (!(m.fh * ppm > 2.2)) break;
        c.lines = lv >= 6 ? 2U : 1U;
        const auto width = static_cast<std::uint32_t>(
            std::min<std::int64_t>(std::llround(pymath::round(pymath::max(0.6, 0.14 * ppm), 2) * 100.0), most));
        c.counts = c.lines | (width << 12U);
        break;
    }
    case M::parking:
        // where fh * ppm > 2.0: a deck `for r in range(lv)`
        if (!(m.fh * ppm > 2.0)) break;
        c.fills = lv;
        c.counts = lv;
        break;
    case M::none: break;
    }
    return c;
}

std::uint32_t beam_width(double depth, double focal) {
    // amsterdam.py: stroke-width="%.2f" % max(0.5, 0.12 * cam.focal / d)
    const double width = pymath::max(0.5, 0.12 * focal / depth);
    return static_cast<std::uint32_t>(std::llround(pymath::round(width, 2) * 100.0));
}

bool courses_shown(double depth, double focal, double rstep) {
    // trad_roof: ppm = cam.focal / max(d, 1); `if tiles and ppm * rstep > 2.0`
    const double ppm = focal / pymath::max(depth, 1.0);
    return ppm * rstep > 2.0;
}

std::uint32_t courses_width(double depth, double focal) {
    // stroke-width="%.2f" % max(0.35, ppm * 0.03)
    const double ppm = focal / pymath::max(depth, 1.0);
    return static_cast<std::uint32_t>(std::llround(pymath::round(pymath::max(0.35, ppm * 0.03), 2) * 100.0));
}

std::uint32_t ridge_width(double depth, double focal) {
    // stroke-width="%.2f" % max(0.45, ppm * 0.08)
    const double ppm = focal / pymath::max(depth, 1.0);
    return static_cast<std::uint32_t>(std::llround(pymath::round(pymath::max(0.45, ppm * 0.08), 2) * 100.0));
}

std::array<std::array<float, 3>, 2> course_ends(const BuildingTile::Courses& c, std::uint32_t j) {
    // t = j / k; A = pa + (qa - pa) t, B = pb + (qe - pb) t, coordinate by coordinate as the port's V3s
    const double t = static_cast<double>(j) / static_cast<double>(c.k);
    std::array<double, 3> a{};
    std::array<double, 3> b{};
    for (std::size_t i = 0; i < 3; ++i) {
        a.at(i) = c.pa.at(i) + ((c.qa.at(i) - c.pa.at(i)) * t);
        b.at(i) = c.pb.at(i) + ((c.qe.at(i) - c.pb.at(i)) * t);
    }
    const auto local = [&c](const std::array<double, 3>& p) {
        return std::array<float, 3>{static_cast<float>(p[0] - c.origin_x), static_cast<float>(p[1]),
                                    static_cast<float>(p[2] - c.origin_z)};
    };
    return {local(a), local(b)};
}

bool kit_lines_shown(double depth, double focal, double spacing) {
    // trad_wall: ppm = cam.focal / max(d, 1); `if ppm * bo['spacing'] > 2.2 and not night`
    const double ppm = focal / pymath::max(depth, 1.0);
    return ppm * spacing > 2.2;
}

std::array<std::array<float, 3>, 2> kit_line_ends(const BuildingTile::KitWall& w, std::uint32_t k) {
    // u = k / nb; (a[0] + ex * u + nrm[0] * .02, y0 + 0.25, a[1] + ez * u + nrm[2] * .02), its top's wall_top - 0.05
    const double u = static_cast<double>(k) / static_cast<double>(w.boards);
    const double x = (w.a[0] + (w.ex * u)) + (w.nrm[0] * .02);
    const double z = (w.a[1] + (w.ez * u)) + (w.nrm[2] * .02);
    const auto fx = static_cast<float>(x - w.origin_x);
    const auto fz = static_cast<float>(z - w.origin_z);
    return {std::array<float, 3>{fx, static_cast<float>(w.y0 + 0.25), fz},
            std::array<float, 3>{fx, static_cast<float>(w.top - 0.05), fz}};
}

double corner_boards_reach(double focal) {
    // trad_wall: ppm = cam.focal / max(d, 1); `if ppm * 0.16 > 0.5`, which falls as d grows (each operation
    // correctly rounded, so monotone): the least d it fails at, found among the doubles between two that bound it
    const auto shown = [focal](double d) { return (focal / pymath::max(d, 1.0)) * 0.16 > 0.5; };
    if (!shown(1.0)) return -std::numeric_limits<double>::infinity();
    double hi = 2.0;
    while (shown(hi) && hi < std::numeric_limits<double>::max()) hi *= 2.0;
    if (shown(hi)) return std::numeric_limits<double>::infinity();
    // positive doubles order as their bits: bisect the bits from lo (shown) to hi (not)
    auto lo_bits = std::bit_cast<std::uint64_t>(1.0);
    auto hi_bits = std::bit_cast<std::uint64_t>(hi);
    while (hi_bits - lo_bits > 1) {
        const std::uint64_t mid = lo_bits + ((hi_bits - lo_bits) / 2);
        if (shown(std::bit_cast<double>(mid))) {
            lo_bits = mid;
        } else {
            hi_bits = mid;
        }
    }
    return std::bit_cast<double>(hi_bits);
}

bool shop_open(const BuildingTile& b, std::uint32_t item, std::span<const std::int8_t> answers) noexcept {
    if (item + 1 >= b.item_hours_first.size()) return false;
    for (std::uint32_t k = b.item_hours_first[item]; k < b.item_hours_first[item + 1]; ++k) {
        const std::uint32_t h = b.item_hours[k];
        if (h < answers.size() && answers[h] == 1) return true;
    }
    return false;
}

std::uint16_t church_leading(double depth, double focal) {
    // closeup.py: s = cam.focal / max(d, 1); stroke-width="%.2f" % max(0.4, 0.05 * s)
    const double width = pymath::max(0.4, 0.05 * (focal / pymath::max(depth, 1.0)));
    return static_cast<std::uint16_t>(std::llround(pymath::round(width, 2) * 100.0));
}

void building_runs(std::uint64_t cells, std::span<const std::uint32_t> first, std::vector<BuildingRun>& out) {
    const std::size_t n = !first.empty() ? first.size() - 1 : 0;
    const std::size_t own = out.size(); // the runs before are another list's: never joined
    for (std::size_t c = 0; c < n && c < 64; ++c) {
        if (((cells >> c) & 1U) == 0) continue;
        const std::uint32_t a = first[c];
        const std::uint32_t z = first[c + 1];
        if (a == z) continue;
        if (out.size() > own && a <= out.back().end + run_gap && a >= out.back().first) {
            out.back().end = std::max(out.back().end, z);
        } else {
            out.push_back({.first = a, .end = z});
        }
    }
}

} // namespace atlas::passes
