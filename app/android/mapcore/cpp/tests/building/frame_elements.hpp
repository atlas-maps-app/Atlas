// What a frame of the buildings draws, in its draws' order, for buildings_vk_test's exact raster: the tiles' primitives
// from their words in the walls heap (the runs of each list the frame draws, passes::building_runs), and the records
// the frame's decide stages wrote and its CPU laid (passes::Buildings::read_records), each handed to the functions its
// vertex stage in shaders/building/draw.slang hands it to: building.slangh's and windows.slangh's, the shader's own
// text compiled as C++ (passes/BuildingShader.hpp). It enumerates and decides nothing: which shapes are there, their
// corners, triangles, planes, leads, slots and paints are those functions'. A frame the raster of these agrees with was
// drawn from those words and records as that text says. What the decide stages wrote is taken as it stands: a fault of
// theirs is not seen here.
#pragma once

#include "frame/FrameBuilder.hpp"
#include "frame/Ranks.hpp"
#include "passes/BuildingShader.hpp"
#include "passes/Walls.hpp"
#include "scene/Cover.hpp"
#include "scene/Heaps.hpp"
#include "sun/BitTiles.hpp"
#include "twin/building/BuildingTile.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace atlas::test::building {

/// What a shape is of: the tiles' primitives by their lists, then the records by their draws.
enum class Part : std::uint8_t {
    wall,
    cell,
    roof,
    facade,
    beam,
    church,
    sill,
    frame,
    glass,
    reveal,
    shadow,
    fill,
    line,
};

/// A triangle a vertex stage gives: its corners' CSS points, each with its reciprocal depth there.
using Triangle = std::array<hlsl::float3, 3>;

/// A shape the frame fills.
struct FrameShape {
    Part part = Part::wall;
    std::vector<hlsl::float2> corners; ///< its outline (CSS px); a hoist beam's, its segment's two ends
    float grown = 0.0F;                ///< drawn this far beyond them, its joins round (a wall's stroke, a frame's)
    std::vector<hlsl::float2> hole;    ///< a window's frame's: its glass's corners, which it leaves out
    std::vector<Triangle> triangles;   ///< as its vertex stage gives them
    shaders::BuildingShape shape{};    ///< its plane, its lead and its painter slot and depth (building_depth's)
    bool on_plane = false;             ///< its triangles' depths are that plane's (building_plane_recip's)
    shaders::BuildingGlass paint{};    ///< its colour (`top`), or its gradient over `box`
    hlsl::float2 box = {0.0F, 0.0F};   ///< the gradient's top and bottom (CSS y)
    float opacity = 1.0F;              ///< a shadow's, a fill's and a line's, blended over what lies under them
    std::uint32_t flags = 0;           ///< a primitive's (building.slangh's)
    std::int64_t building = 0;         ///< a primitive's item's building (passes::BuildingTile::ids)
};

/// A line the frame blends over the rest: a kit's walls' board line, its roofs' tile course or lit ridge.
struct FrameLine {
    hlsl::float2 a = {0.0F, 0.0F}; ///< its ends (CSS px)
    hlsl::float2 b = {0.0F, 0.0F};
    float half = 0.0F;                   ///< half its width
    bool round = false;                  ///< its caps
    std::array<Triangle, 2> triangles{}; ///< its quad, as its vertex stage gives it
    shaders::BuildingShape shape{};      ///< its lead and its painter slot and depth
    hlsl::float3 colour = {0.0F, 0.0F, 0.0F};
    float opacity = 1.0F;
};

/// A segment of the roofs' thin edges: its ends and a third corner of its face (CSS px, each with its reciprocal
/// depth), its width (CSS px) and colour, its face's painter slot and lead.
struct FrameStroke {
    hlsl::float3 a = {0.0F, 0.0F, 0.0F};
    hlsl::float3 b = {0.0F, 0.0F, 0.0F};
    hlsl::float3 c = {0.0F, 0.0F, 0.0F};
    float width = 0.0F;
    hlsl::float4 colour = {0.0F, 0.0F, 0.0F, 0.0F};
    std::uint32_t slot = 0;
    float lead = 0.0F;
};

/// A frame's, in its draws' order: the opaque shapes; then, each blended over what is there, a kit's walls' lines, its
/// eaves' shadows and the walls' material faces' fills, their lines (a sample takes one of these), the roofs' thin
/// edges and a kit's roofs' lines.
struct FrameElements {
    std::vector<FrameShape> opaque;
    std::vector<FrameLine> kit_lines;
    std::vector<FrameShape> fills;
    std::vector<FrameShape> lines;
    std::vector<FrameStroke> strokes;
    std::vector<FrameLine> roof_lines;
    std::size_t primitives = 0; ///< the tiles' primitives among the opaque shapes
    std::size_t sunlit = 0;     ///< and those of them their sample's sun bit lights
    /// Each wall's shop glazing's glass's colour (its top's), of the walls that draw any.
    std::vector<hlsl::float3> glazings;
};

/// How many records a list holds, each its uint4s as the shaders' struct of them (or an array of them).
template <class Record>
[[nodiscard]] std::size_t records_in(std::span<const hlsl::uint4> list) noexcept {
    static_assert(std::is_trivially_copyable_v<Record> && sizeof(Record) % sizeof(hlsl::uint4) == 0);
    return list.size() / (sizeof(Record) / sizeof(hlsl::uint4));
}

/// Record `i` of them (past the last: one of zeros, which draws nothing).
template <class Record>
[[nodiscard]] Record record_at(std::span<const hlsl::uint4> list, std::size_t i) noexcept {
    Record r{};
    if (i < records_in<Record>(list)) {
        std::memcpy(&r, list.subspan(i * (sizeof(Record) / sizeof(hlsl::uint4))).data(), sizeof r);
    }
    return r;
}

/// The tiles' primitives and the records as the frame's vertex stages draw them, added to `out`.
class FrameWalk {
public:
    /// A tile the frame draws: its place in the cover, its records' layout and words, its items' rows, its faces'
    /// colours at the moment (lit, unlit) and its sun bits' texels (none: every face unlit).
    struct Tile {
        const scene::CoverTile* cover = nullptr;
        const passes::BuildingTile* built = nullptr;
        std::vector<hlsl::uint4> words;
        std::span<const std::uint32_t> rows;
        std::vector<std::uint32_t> lit;
        std::vector<std::uint32_t> sun;

        /// uint4 `at` of its range of the walls heap (walls_vector's, from the range's start).
        [[nodiscard]] hlsl::uint4 vector(std::size_t at) const {
            return at < words.size() ? words[at] : hlsl::uint4{0U, 0U, 0U, 0U};
        }
    };

    FrameWalk(const shaders::FrameBlock& block, FrameElements& out) noexcept : block_(block), out_(out) {}

    /// The tiles of `pass` that frame `state` draws, their primitives.
    void tiles(const passes::Buildings& pass, const frame::FrameState& state) {
        if (state.cover == nullptr || state.ranks == nullptr || state.heaps == nullptr) return;
        std::vector<Tile> drawn;
        for (const scene::CoverTile& t : state.cover->upright()) {
            if (t.drawn == nullptr || pass.index() >= t.drawn->passes.size()) continue;
            const scene::PassTile& mine = t.drawn->passes[pass.index()];
            const auto* b = mine.cpu_as<passes::BuildingTile>();
            if (b == nullptr || !mine.ranges[0]) continue;
            Tile tile{.cover = &t, .built = b};
            {
                const scene::Heaps::Writer held = state.heaps->writer(mine.ranges[0]);
                const std::span<const std::byte> bytes = held.bytes();
                tile.words.resize(bytes.size() / sizeof(hlsl::uint4));
                if (!tile.words.empty())
                    std::memcpy(tile.words.data(), bytes.data(), tile.words.size() * sizeof(hlsl::uint4));
            }
            const std::span<const std::uint32_t> rows(t.drawn->rows);
            tile.rows = rows.subspan(std::min<std::size_t>(passes::first_item(*t.drawn, pass.kind()), rows.size()));
            tile.lit.resize(std::size_t{b->faces} * 2);
            passes::building_colours(block_.theme, state.palette, b->lights, tile.lit);
            if (t.sun_base != scene::no_sun && t.sun && t.sun->now && t.sun->before) {
                sun::texels_of(*t.sun, tile.sun);
            }
            drawn.push_back(std::move(tile));
        }
        primitives(drawn, state.ranks->table());
    }

    /// The primitives of `tiles`, the nearest first, their items' ranks `ranks` by their rows: every tile's walls (its
    /// edged list), then every tile's near cells, then every tile's roofs (its plain list).
    void primitives(std::vector<Tile>& tiles, std::span<const std::uint32_t> ranks) {
        std::ranges::stable_sort(tiles, {}, [](const Tile& t) { return t.cover->distance; });
        for (const Part part : {Part::wall, Part::cell, Part::roof}) {
            for (const Tile& t : tiles) list(t, part, ranks);
        }
    }

    /// The records `r` of the windows, the facades, the beams and the church windows, in their draws' order
    /// (passes::Buildings::record_windows), which comes before the tiles' primitives'.
    void details(const passes::Buildings::Records& r) {
        walls_ = r.walls;
        for (std::size_t i = 0; i < records_in<shaders::BuildingFacadeRecord>(r.facades); ++i) {
            facade(record_at<shaders::BuildingFacadeRecord>(r.facades, i));
        }
        for (std::size_t i = 0; i < records_in<Six>(r.beams); ++i) beam(record_at<Six>(r.beams, i));
        for (std::size_t i = 0; i < records_in<shaders::BuildingChurchRecord>(r.churches); ++i) {
            church(record_at<shaders::BuildingChurchRecord>(r.churches, i));
        }
        // (the near windows' sills and sash bars before the frames, their reveals after the glass)
        for (std::size_t i = 0; i < records_in<shaders::BuildingNearRecord>(r.nears); ++i) {
            near_parts(record_at<shaders::BuildingNearRecord>(r.nears, i), 9, shaders::BUILDING_WINDOW_NEAR_VERTICES);
        }
        for (const Part part : {Part::frame, Part::glass}) {
            std::uint32_t glazed = 0xFFFF'FFFFU; // the last wall whose shop's glazing is counted
            for (std::size_t i = 0; i < records_in<shaders::BuildingWindowRecord>(r.windows); ++i) {
                window(record_at<shaders::BuildingWindowRecord>(r.windows, i), part, glazed);
            }
        }
        for (std::size_t i = 0; i < records_in<shaders::BuildingNearRecord>(r.nears); ++i) {
            near_parts(record_at<shaders::BuildingNearRecord>(r.nears, i), 0, 9);
        }
    }

    /// The records blended over the opaque shapes: the kit's walls' lines and their eaves' shadows, the material faces'
    /// fills and lines, the roofs' thin edges, the kit's roofs' lines.
    void blended(const passes::Buildings::Records& r) {
        walls_ = r.walls;
        const std::size_t lines = records_in<Six>(r.lines);
        for (std::size_t i = 0; i < lines; ++i) {
            const Six v = record_at<Six>(r.lines, i);
            if (i < r.kit_lines) {
                line(v, out_.kit_lines);
            } else if (i < std::size_t{r.kit_lines} + r.kit_shadows) {
                shadow(v);
            } else {
                line(v, out_.roof_lines);
            }
        }
        for (std::size_t i = 0; i < records_in<shaders::BuildingMaterialFillRecord>(r.material_fills); ++i) {
            material_fill(record_at<shaders::BuildingMaterialFillRecord>(r.material_fills, i));
        }
        for (std::size_t i = 0; i < records_in<shaders::BuildingMaterialLineRecord>(r.material_lines); ++i) {
            material_line(record_at<shaders::BuildingMaterialLineRecord>(r.material_lines, i));
        }
        for (std::size_t i = 0; i < records_in<shaders::BuildingStrokeRecord>(r.strokes); ++i) {
            strokes(record_at<shaders::BuildingStrokeRecord>(r.strokes, i));
        }
    }

private:
    /// A beam's, a line's and a shadow's record.
    using Six = std::array<hlsl::uint4, shaders::BUILDING_BEAM_VECTORS>;
    static_assert(shaders::BUILDING_ROOF_LINE_VECTORS == shaders::BUILDING_BEAM_VECTORS &&
                  shaders::BUILDING_KIT_SHADOW_VECTORS == shaders::BUILDING_BEAM_VECTORS);

    struct Fetched {
        shaders::BuildingPrim prim{};
        shaders::BuildingFace face{};
    };

    /// Primitive `index` of tile `t`'s list `part` and its face (draw.slang's fetched_at).
    [[nodiscard]] static Fetched fetched_at(const Tile& t, Part part, std::uint32_t index) {
        const passes::BuildingTile& b = *t.built;
        const std::size_t list = b.prims_at + (part == Part::roof ? std::size_t{b.edged} * b.prim_vectors() : 0);
        if (b.lean) {
            const hlsl::uint4 grid = t.vector(b.grid_at);
            const std::size_t at = list + (std::size_t{index} * shaders::BUILDING_LEAN_PRIM_VECTORS);
            const hlsl::uint4 c = t.vector(at + 2);
            const shaders::BuildingPrim p = shaders::building_lean_prim(grid, t.vector(at), t.vector(at + 1), c);
            const std::size_t face = b.faces_at + (std::size_t{p.face} * shaders::BUILDING_LEAN_FACE_VECTORS);
            return {.prim = p, .face = shaders::building_lean_face(grid, t.vector(face), c)};
        }
        const auto prim_at = [&](std::size_t at) {
            return shaders::building_prim(t.vector(at), t.vector(at + 1), t.vector(at + 2), t.vector(at + 3));
        };
        Fetched f;
        if (part == Part::cell) {
            // its wall in the edged list and its place on it, two words of a uint4 that holds two cells'
            const hlsl::uint4 pair = t.vector(b.cells_at + (index / 2));
            const bool odd = (index & 1U) != 0U;
            f.prim = shaders::building_cell_prim(
                prim_at(b.prims_at + (std::size_t{odd ? pair.z : pair.x} * shaders::BUILDING_PRIM_VECTORS)),
                odd ? pair.w : pair.y);
        } else {
            f.prim = prim_at(list + (std::size_t{index} * shaders::BUILDING_PRIM_VECTORS));
        }
        const std::size_t face = b.faces_at + (std::size_t{f.prim.face} * shaders::BUILDING_FACE_VECTORS);
        f.face = shaders::building_face(t.vector(face), t.vector(face + 1));
        return f;
    }

    /// Tile `t`'s primitives of list `part` in its visible cells, as walls_vs and roofs_vs draw them.
    void list(const Tile& t, Part part, std::span<const std::uint32_t> table) {
        const passes::BuildingTile& b = *t.built;
        std::vector<passes::BuildingRun> runs;
        passes::building_runs(t.cover->cells,
                              part == Part::wall   ? b.edged_first
                              : part == Part::cell ? b.cells_first
                                                   : b.plain_first,
                              runs);
        for (const passes::BuildingRun& run : runs) {
            for (std::uint32_t i = run.first; i < run.end; ++i) primitive(t, part, fetched_at(t, part, i), table);
        }
    }

    void primitive(const Tile& t, Part part, const Fetched& f, std::span<const std::uint32_t> table) {
        if (f.prim.item >= t.rows.size()) return;
        const std::uint32_t row = t.rows[f.prim.item];
        const shaders::BuildingShape s =
            shaders::building_shape(block_.camera, block_.theme.flags.x, block_.info.x, t.cover->place, f.prim, f.face,
                                    row < table.size() ? table[row] : shaders::RANK_NONE);
        if (s.count == 0) return;
        FrameShape e{.part = part, .shape = s, .on_plane = part != Part::roof, .flags = f.prim.flags};
        e.building = t.built->ids[f.prim.item];
        for (std::uint32_t c = 0; c < s.count; ++c) e.corners.push_back(shaders::building_corner(s, c));
        std::vector<hlsl::float3> points;
        if (part == Part::roof) {
            for (std::uint32_t v = 0; v < shaders::BUILDING_PLAIN_VERTICES; ++v) {
                points.push_back(shaders::building_fan_vertex(block_.camera, s, v));
            }
        } else {
            e.grown = shaders::building_edge_half(block_.strokes.widths);
            for (std::uint32_t v = 0; v < shaders::BUILDING_EDGED_VERTICES; ++v) {
                points.push_back(on_plane(s, shaders::building_outline(s, v, e.grown)));
            }
        }
        // (the pass's index buffers: a fan about the first point)
        for (std::size_t k = 1; k + 1 < points.size(); ++k) {
            e.triangles.push_back({points[0], points[k], points[k + 1]});
        }
        // its face's light, lit by its sample's sun bit (draw.slang's colour_at)
        const std::size_t texel = std::size_t{f.prim.sample / 32} * 2;
        const bool has = !t.sun.empty();
        hlsl::uint2 bits = {0U, 0U};
        if (has && f.prim.sample != shaders::BUILDING_NO_SAMPLE && texel + 1 < t.sun.size()) {
            bits = {t.sun[texel], t.sun[texel + 1]};
        }
        const float amount =
            shaders::building_sun_amount(f.face.flags, f.prim.sample, bits, has ? 1U : 0U, t.cover->sun_weight);
        const std::size_t lit = std::size_t{f.prim.face} * 2;
        e.paint = flat(shaders::building_colour(t.lit[lit], t.lit[lit + 1], amount));
        ++out_.primitives;
        if (has && amount > 0.0F && (f.face.flags & shaders::BUILDING_FACE_DAY) == 0U) ++out_.sunlit;
        out_.opaque.push_back(std::move(e));
    }

    /// One colour.
    [[nodiscard]] static shaders::BuildingGlass flat(hlsl::float3 colour) {
        shaders::BuildingGlass g{};
        g.top = colour;
        g.bottom = colour;
        g.gradient = false;
        return g;
    }

    /// A point of shape `s`, at its plane's reciprocal depth there.
    [[nodiscard]] hlsl::float3 on_plane(const shaders::BuildingShape& s, hlsl::float2 css) const {
        return {css.x, css.y, shaders::building_plane_recip(block_.camera, s, css)};
    }

    /// The frame's wall record `i` (window_wall_at).
    [[nodiscard]] shaders::BuildingWallRecord wall_at(std::uint32_t i) const {
        static_assert(shaders::BUILDING_WALL_RECORD_VECTORS == 4);
        const auto v = record_at<std::array<hlsl::uint4, shaders::BUILDING_WALL_RECORD_VECTORS>>(walls_, i);
        return shaders::building_wall_record_of(v[0], v[1], v[2], v[3]);
    }

    /// A shape of `part` with the corners of `s`, drawn as `shape` on its wall's plane, its triangles' points
    /// `point(0)` to `point(n - 1)`, three a triangle.
    template <class Point>
    [[nodiscard]] FrameShape on_wall(Part part, const shaders::BuildingWindowShape& s,
                                     const shaders::BuildingShape& shape, std::uint32_t n, const Point& point) const {
        FrameShape e{.part = part, .shape = shape, .on_plane = true};
        for (std::uint32_t c = 0; c < s.count; ++c) e.corners.push_back(shaders::building_window_corner(s, c));
        triangles(e, n, point);
        return e;
    }

    template <class Point>
    void triangles(FrameShape& e, std::uint32_t n, const Point& point) const {
        for (std::uint32_t v = 0; v + 2 < n; v += 3) {
            e.triangles.push_back(
                {on_plane(e.shape, point(v)), on_plane(e.shape, point(v + 1)), on_plane(e.shape, point(v + 2))});
        }
    }

    /// window_facade_vs's plinth and cornice.
    void facade(const shaders::BuildingFacadeRecord& r) {
        constexpr std::uint32_t half = shaders::BUILDING_FACADE_VERTICES / 2;
        for (std::uint32_t part = 0; part < 2; ++part) {
            const shaders::BuildingWindowShape s = shaders::building_facade_part(r, part);
            if (s.count == 0) continue;
            const shaders::BuildingShape shape =
                shaders::building_window_on_wall(block_.camera, wall_at(r.v0.y).plane, s, shaders::BUILDING_FACADE_LEAD,
                                                 shaders::building_facade_slot(r.v0.z, part));
            FrameShape e = on_wall(Part::facade, s, shape, half, [&](std::uint32_t v) {
                return shaders::building_facade_point(r, (part * half) + v);
            });
            e.paint = flat(shaders::building_facade_colour(block_.windows, block_.theme.flags.x, part));
            out_.opaque.push_back(std::move(e));
        }
    }

    /// A beam's quad's two triangles, each corner with `recip`'s reciprocal depth there.
    template <class Recip>
    [[nodiscard]] static std::array<Triangle, 2> quad(const shaders::BuildingBeam& b, const Recip& recip) {
        std::array<hlsl::float3, 4> k{};
        for (std::uint32_t c = 0; c < 4; ++c) {
            const hlsl::float2 p = shaders::building_beam_corner(b, c);
            k.at(c) = {p.x, p.y, recip(p)};
        }
        return {Triangle{k[0], k[1], k[2]}, Triangle{k[0], k[2], k[3]}};
    }

    /// What a segment's depth takes: its lead, its slot and its painter depth (no plane: its depth is along it).
    [[nodiscard]] shaders::BuildingShape along(const shaders::BuildingBeam& b, float lead) const {
        shaders::BuildingShape s = shaders::building_nothing();
        s.lead = lead;
        s.slot = b.slot;
        s.depth = shaders::painter_depth(block_.camera, b.slot);
        return s;
    }

    /// beam_vs's, its fragments' round caps (building_beam_covers) its segment grown by half its width.
    void beam(const Six& v) {
        const shaders::BuildingBeam b = shaders::building_beam(block_.camera, v[0], v[1], v[2], v[3], v[4], v[5]);
        if (!b.drawn) return;
        FrameShape e{.part = Part::beam, .corners = {b.p0, b.p1}, .grown = b.half};
        for (const Triangle& t : quad(b, [&](hlsl::float2 p) { return shaders::building_beam_recip(b, p); })) {
            e.triangles.push_back(t);
        }
        e.shape = along(b, shaders::BUILDING_BEAM_LEAD);
        e.paint = flat(shaders::building_rgb(shaders::BUILDING_BEAM_RGB));
        out_.opaque.push_back(std::move(e));
    }

    /// church_window_at's stone, reveal, glass and leading.
    void church(const shaders::BuildingChurchRecord& r) {
        if (r.v[0].x == 0) return;
        const std::uint32_t theme_flags = block_.theme.flags.x;
        const shaders::BuildingWallRecord wall = wall_at(r.v[0].y);
        const auto placed = [&](shaders::BuildingShape shape, std::uint32_t part) {
            shape.slot = shaders::building_church_slot(r.v[0].z, part);
            shape.depth = shaders::painter_depth(block_.camera, shape.slot);
            return shape;
        };
        for (std::uint32_t part = 0; part < 3; ++part) {
            const shaders::BuildingArch a = shaders::building_church_arch(r, part);
            if (a.count == 0) continue;
            FrameShape e{.part = Part::church, .on_plane = true};
            e.shape = placed(shaders::building_arch_as_shape(a, wall.plane, shaders::building_church_lead(part)), part);
            for (std::uint32_t c = 0; c < a.count; ++c) e.corners.push_back(a.p[c]);
            triangles(e, shaders::BUILDING_ARCH_VERTICES,
                      [&](std::uint32_t v) { return shaders::building_arch_fan_point(a, v); });
            e.paint = part == 0   ? flat(shaders::building_church_stone(theme_flags))
                      : part == 1 ? flat(shaders::building_bgr(wall.reveal))
                                  : shaders::building_church_veiled(block_.windows, theme_flags);
            e.box = wall.dark;
            out_.opaque.push_back(std::move(e));
        }
        for (std::uint32_t j = 0; shaders::building_church_leading_drawn(r) && j <= r.v[0].w; ++j) {
            const shaders::BuildingWindowShape bar = shaders::building_church_bar(block_.camera, wall, r, j);
            if (bar.count == 0) continue;
            const shaders::BuildingShape shape =
                placed(shaders::building_window_as_shape(bar, wall.plane, shaders::BUILDING_SASH_LEAD), 3);
            FrameShape e =
                on_wall(Part::church, bar, shape, shaders::BUILDING_CHURCH_SEGMENT_VERTICES, [&](std::uint32_t v) {
                    return shaders::building_window_corner(bar, shaders::building_bar_corner(v));
                });
            e.paint = flat(shaders::building_church_leading(theme_flags));
            out_.opaque.push_back(std::move(e));
        }
    }

    /// window_near_vs's parts of its vertices `from` to `to`: each stretch of them that draws one shape (its reveal,
    /// its sill, each of its sash bars) a shape.
    void near_parts(const shaders::BuildingNearRecord& r, std::uint32_t from, std::uint32_t to) {
        if (r.v0.x == 0) return;
        const shaders::BuildingWallRecord wall = wall_at(r.v0.y);
        for (std::uint32_t v = from; v < to;) {
            const std::uint32_t part = shaders::building_near_part(v);
            const std::uint32_t n = part == 2 ? 6 : 9; // a bar's quad's, or a fan of three triangles'
            const bool drawn = part == 0   ? (r.v0.x & 7U) != 0U
                               : part == 1 ? ((r.v0.x >> shaders::BUILDING_NEAR_SILL_SHIFT) & 7U) != 0U
                                           : (r.v0.x & shaders::BUILDING_NEAR_SASH) != 0U;
            const shaders::BuildingWindowShape s = shaders::building_near_shape_of(r, v, wall.sash_half);
            if (drawn && s.count != 0) {
                const shaders::BuildingNearPaint p =
                    shaders::building_near_paint(block_.windows, block_.theme.flags.x, wall, r.v0.z, part);
                FrameShape e =
                    on_wall(part == 0 ? Part::reveal : Part::sill, s,
                            shaders::building_window_on_wall(block_.camera, wall.plane, s, p.lead, p.slot), n,
                            [&](std::uint32_t k) { return shaders::building_near_point(r, v + k, wall.sash_half); });
                e.paint = flat(p.colour);
                out_.opaque.push_back(std::move(e));
            }
            v += n;
        }
    }

    /// A window's frame (window_frames_vs's, its fragments its outline's band with round joins) or its glass
    /// (window_glass_at's); `glazed`, the last wall whose shop's glazing went into the list of them.
    void window(const shaders::BuildingWindowRecord& r, Part part, std::uint32_t& glazed) {
        const shaders::BuildingWindowShape s = shaders::building_window_of(r);
        if (s.count == 0) return;
        const shaders::BuildingWallRecord wall = wall_at(r.v0.y);
        const bool shop = (r.v0.x & shaders::BUILDING_WINDOW_RECORD_SHOP) != 0U;
        const bool glass = (r.v0.x & shaders::BUILDING_WINDOW_RECORD_GLASS) != 0U;
        const bool lit = (r.v0.x & shaders::BUILDING_WINDOW_LIT) != 0U;
        const float half = shaders::building_record_frame_half(block_.windows, wall, shop);
        const auto pane = [&](std::uint32_t c) { return shaders::building_glass_corner(s, c, half); };
        if (part == Part::frame) {
            const shaders::BuildingShape shape = shaders::building_window_on_wall(
                block_.camera, wall.plane, s, shaders::building_record_frame_lead(shop), r.v0.z);
            FrameShape e = on_wall(part, s, shape, shaders::BUILDING_WINDOW_FRAME_VERTICES, [&](std::uint32_t v) {
                return shaders::building_window_frame_point(s, v, half, glass);
            });
            e.grown = half;
            for (std::uint32_t c = 0; glass && c < s.count; ++c) e.hole.push_back(pane(c));
            e.paint = flat(shaders::building_record_frame(block_.windows, block_.theme, r.v0.x, shop));
            out_.opaque.push_back(std::move(e));
            return;
        }
        const shaders::BuildingGlass paint =
            shaders::building_record_glass(block_.windows, block_.theme, r.v0.x, wall, shop, lit);
        if (shop && glazed != r.v0.y) {
            glazed = r.v0.y;
            out_.glazings.push_back(paint.top);
        }
        if (!glass) return;
        FrameShape e{.part = part, .on_plane = true, .paint = paint};
        e.shape = shaders::building_window_on_wall(block_.camera, wall.plane, s,
                                                   shaders::building_record_glass_lead(shop), r.v0.z);
        for (std::uint32_t c = 0; c < s.count; ++c) e.corners.push_back(pane(c));
        // (the roofs' index buffer: a fan of 3 triangles about its first point, its last corner repeated)
        std::array<hlsl::float3, shaders::BUILDING_WINDOW_GLASS_VERTICES> points{};
        for (std::uint32_t v = 0; v < points.size(); ++v) {
            points.at(v) = on_plane(e.shape, pane(v < s.count ? v : s.count - 1));
        }
        for (std::size_t k = 1; k + 1 < points.size(); ++k) {
            e.triangles.push_back({points[0], points.at(k), points.at(k + 1)});
        }
        e.box = shaders::building_record_box(wall, s, shop, lit);
        out_.opaque.push_back(std::move(e));
    }

    /// roof_line_vs's: a kit's wall's board line, a course or a ridge.
    void line(const Six& v, std::vector<FrameLine>& to) const {
        const shaders::BuildingRoofLine r =
            shaders::building_roof_line(block_.camera, v[0], v[1], v[2], v[3], v[4], v[5]);
        if (!r.line.drawn) return;
        const auto recip = [&](hlsl::float2 p) { return shaders::building_roof_line_recip(block_.camera, r, p); };
        to.push_back({.a = r.line.p0,
                      .b = r.line.p1,
                      .half = r.line.half,
                      .round = r.round,
                      .triangles = quad(r.line, recip),
                      .shape = along(r.line, shaders::building_roof_line_lead(r)),
                      .colour = shaders::building_rgb(r.rgb),
                      .opacity = r.opacity});
    }

    /// Point `v` of the fan of 3 triangles about shape `s`'s first corner, its last repeated past its count
    /// (material_fill_vs's and kit_shadow_vs's).
    [[nodiscard]] static hlsl::float2 fan_point(const shaders::BuildingWindowShape& s, std::uint32_t v) {
        const std::uint32_t corner = v % 3 == 0 ? 0 : (v / 3) + (v % 3);
        return shaders::building_window_corner(s, corner < s.count ? corner : s.count - 1);
    }

    /// kit_shadow_vs's.
    void shadow(const Six& v) {
        const shaders::BuildingKitShadow k =
            shaders::building_kit_shadow(block_.camera, v[0], v[1], v[2], v[3], v[4], v[5]);
        if (k.shape.count == 0) return;
        const shaders::BuildingShape shape = shaders::building_window_on_wall(
            block_.camera, k.plane, k.shape, shaders::BUILDING_KIT_SHADOW_LEAD, k.slot);
        FrameShape e = on_wall(Part::shadow, k.shape, shape, shaders::BUILDING_KIT_SHADOW_VERTICES,
                               [&](std::uint32_t i) { return fan_point(k.shape, i); });
        e.paint = flat(shaders::building_rgb(k.rgb));
        e.opacity = k.opacity;
        out_.fills.push_back(std::move(e));
    }

    /// material_fill_vs's.
    void material_fill(const shaders::BuildingMaterialFillRecord& r) {
        const shaders::BuildingWindowShape s = shaders::building_material_fill_shape(r);
        if (s.count == 0) return;
        const std::uint32_t material = shaders::building_record_material(r.v0.x);
        const shaders::BuildingShape shape = shaders::building_window_on_wall(
            block_.camera, wall_at(r.v0.y).plane, s, shaders::building_material_lead(material), r.v0.z);
        FrameShape e = on_wall(Part::fill, s, shape, shaders::BUILDING_MATERIAL_FILL_VERTICES,
                               [&](std::uint32_t v) { return fan_point(s, v); });
        const shaders::BuildingMaterialPaint p =
            shaders::building_material_fill(block_.windows, block_.theme.flags.x, material);
        e.paint = p.paint;
        e.box = shaders::building_fill_box(s);
        e.opacity = p.opacity;
        out_.fills.push_back(std::move(e));
    }

    /// material_line_vs's.
    void material_line(const shaders::BuildingMaterialLineRecord& r) {
        const shaders::BuildingWindowShape s = shaders::building_material_line_shape(r);
        if (s.count == 0) return;
        const std::uint32_t material = shaders::building_record_material(r.v0.x);
        const shaders::BuildingShape shape = shaders::building_window_on_wall(
            block_.camera, wall_at(r.v0.y).plane, s, shaders::building_material_lead(material), r.v0.z);
        FrameShape e = on_wall(Part::line, s, shape, shaders::BUILDING_MATERIAL_LINE_VERTICES, [&](std::uint32_t v) {
            return shaders::building_window_corner(s, shaders::building_bar_corner(v));
        });
        const shaders::BuildingMaterialPaint p =
            shaders::building_material_lines(block_.theme.flags.x, material, r.v0.w);
        e.paint = p.paint;
        e.opacity = p.opacity;
        out_.lines.push_back(std::move(e));
    }

    /// roof_stroke_vertex's segments, one along each edge of its record's shape its stroke follows.
    void strokes(const shaders::BuildingStrokeRecord& r) {
        const std::uint32_t header = r.v0.x;
        const std::uint32_t count = shaders::building_stroke_count(header);
        const std::uint32_t style = shaders::building_stroke_style(header);
        const shaders::FrameStrokes& s = block_.strokes;
        for (std::uint32_t k = 0; k < shaders::BUILDING_STROKE_VERTICES / 6; ++k) {
            if ((shaders::building_stroke_edges(header) & (1U << k)) == 0U) continue;
            out_.strokes.push_back(
                {.a = shaders::building_stroke_corner(r, k),
                 .b = shaders::building_stroke_corner(r, k + 1 < count ? k + 1 : 0),
                 .c = shaders::building_stroke_corner(r, shaders::building_stroke_third(count, k)),
                 .width = shaders::building_stroke_width(s.widths, style),
                 .colour = shaders::building_stroke_colour(s.roof_day, s.roof_night, s.cabin, block_.theme, style),
                 .slot = shaders::building_stroke_slot(header),
                 .lead = shaders::building_stroke_face_lead(header)});
        }
    }

    const shaders::FrameBlock& block_;
    FrameElements& out_;
    std::span<const hlsl::uint4> walls_; ///< the frame's wall records
};

/// What the last frame of `pass` (its records readable: set_readable) drew, `state` that frame's.
[[nodiscard]] inline FrameElements frame_elements(const passes::Buildings& pass, const frame::FrameState& state) {
    FrameElements out;
    const passes::Buildings::Records records = pass.read_records();
    FrameWalk walk(state.block, out);
    walk.details(records);
    walk.tiles(pass, state);
    walk.blended(records);
    return out;
}

} // namespace atlas::test::building
