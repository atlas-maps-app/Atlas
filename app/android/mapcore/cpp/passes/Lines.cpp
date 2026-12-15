// The ground's lines (passes/Ground.hpp; plan-vector D10 "Roads: thin edges by exact area", "Region overlays", "Tram
// tracks", "Bridges ... lines without [weather]"; D5.12's thin strokes and lines): draw_over's rails (two at .7), a big
// road's edge lines and lane lines (px(0.18) wide where that is over 0.3, render/regions.py:587), the tram tracks (.9,
// amsterdam.py:715), a bridge's lines (1.2, by day without weather, amsterdam.py:691) and a sett road's courses (.4 at
// opacity .6, by day not at eye level, amsterdam.py:702), each the port's path: its polylines' runs of points ahead of
// the near plane (line_d), butt caps, miter joins; a sett road's lines each where both its ends are, the path one layer
// (shaders/ground/setts.slangh).
//
// Each frame (on the render thread): every stroke of the visible cells is decided as the port decides it (draw_over's
// radius cut in engine mode, a big road's lines only with its asphalt and over 0.3 px, a bridge's only by day without
// weather) and takes its width (a fixed one, or px at its line's middle point, printed '%.2f' at rest); the drawn ones
// become runs (a polyline each, its tile, its points' first word in the lines heap, its height, width, colour and
// painter slot) and the runs' segments instances, in the renders' order: draw_over's in the over phase, the marks in
// theirs. One instanced draw each: every segment a quad whose coverage the line stage finds as RefRaster does
// (shaders/ground/ground.slang). A polyline of more segments than an instance word holds (16,384: a national park's
// edge, which stage P files whole) is drawn in pieces, a run each, its joins and dashes running on across a cut
// (passes/LinePieces.hpp); a sett road's courses that many are left out (lines_left_out).
//
// In the app's map (GroundFrame::grounded) a line px wide (a big road's edge and lane lines, a runway's centre line, a
// taxiway's line, a stand's lead-in) is a painted line on the ground instead: its run holds its metres (LINE_METRES)
// and the line stage takes px at each of its points' own depth, a big road's lines drawn where that is over 0.3. The
// renders' one width at the line's middle point is the px of wherever that point lies, so where it lay beside or
// behind the camera every metre of the line took w · focal px (a taxiway's 0.3 m some 390 dp on a phone) and the line
// covered the ground about it (the user, 2 November: the yellow at Schiphol "glitches out and covers and takes over
// much more area", and the N245's lines at 52.69297, 4.77424, a way of five points over 1.8 km). A coaster track's
// shadow is such a line there too (passes/Shadows.cpp's decide_tracks): the renders' 1.1 · focal / the depth of the
// track's middle point, 1.1 m on the ground at each of its points (a post's 0.5 m), at least 0.5 px. A line of a fixed
// width (the rails, a tram track, a bridge's line, a sett road's course, a park's edge) is drawn there from the near
// plane on as well (ground_flag::near_clip), where the renders leave out a segment with an end behind it, so such a
// line stopped short of the screen's bottom edge wherever it passed under the camera. A bridge's lines lie at the edges
// of its street, which the app's map lays as wide as its way (ground_flag::wide): each point twice as far from the
// middle of it and its mirror on the other line (its words on where a dashed run's table would be).
#include "base/assert.hpp"
#include "base/pymath/PyMath.hpp"
#include "frame/FrameBuilder.hpp"
#include "frame/FrameLayout.hpp"
#include "gen/layouts.hpp"
#include "passes/Ground.hpp"
#include "passes/LinePieces.hpp"
#include "scene/Residency.hpp"
#include "twin/ground/LineShader.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace atlas::passes {

namespace geo = atlas::geometry;
namespace pm = atlas::pymath;

static_assert(geo::setts_back == shaders::SETTS_BACK, "stage T's reach and the line stage's look back alike");

namespace {

/// Whether a stroke draws in the over phase (draw_over's), else in the marks phase.
[[nodiscard]] bool over_phase(const geo::Stroke& s) noexcept {
    return s.group >= geo::group::over && s.group < geo::group::marks;
}

[[nodiscard]] std::uint32_t rgba_of(const geo::Paint& paint, bool night) noexcept {
    return (night ? paint.night : paint.day).packed();
}

/// The px a line px wide is drawn over: a big road's lines' 0.3 (regions.py: `if sw > 0.3`), else 0 (drawn however
/// thin, at px's least 0.25).
[[nodiscard]] double px_cut(geo::StrokeKind kind) noexcept {
    return kind == geo::StrokeKind::edges || kind == geo::StrokeKind::lanes ? 0.3 : 0.0;
}

/// The least depth of a fill's box on the ground at its height: a corner's, as depth goes affinely over the plane.
[[nodiscard]] double nearest_depth(const view::Camera& cam, const geo::Fill& f) noexcept {
    double least = std::numeric_limits<double>::infinity();
    for (const double x : {f.x0, f.x1}) {
        for (const double z : {f.z0, f.z1}) least = std::min(least, cam.depth({x, f.y, z}));
    }
    return least;
}

/// A dashed polyline's dash table (stroke_vs reads it; dash_head words, then one a point): its dash and the pattern's
/// period (metres on the ground: ground_dash's), the doubled pattern's share (dash_twice's), then each point's place,
/// its distance from the line's first point along its points (the tile's metres) modulo twice the period, so both
/// patterns count from the line's first point. The pattern is the ground's (G2): stroke_vs goes on from a point's place
/// by the tile's metres too, from the run's own points (never a length in the frame drawn's, whose scale along x, a
/// neighbouring frame cell's or a blend's, would move it), so it lies still on the ground, runs on along the whole line
/// wherever the near plane, the screen's edge or a cut into pieces ends a run, and changes with nothing but the zoom.
void dash_table(std::span<const geo::P2> line, const std::array<double, 2>& dash, double twice,
                std::vector<std::uint32_t>& out) {
    const double period = dash[1];
    out.push_back(std::bit_cast<std::uint32_t>(static_cast<float>(dash[0])));
    out.push_back(std::bit_cast<std::uint32_t>(static_cast<float>(period)));
    out.push_back(std::bit_cast<std::uint32_t>(static_cast<float>(twice)));
    double along = 0.0;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (i > 0) {
            along = std::fmod(along + pm::hypot(line[i].x - line[i - 1].x, line[i].z - line[i - 1].z), 2.0 * period);
        }
        out.push_back(std::bit_cast<std::uint32_t>(static_cast<float>(along)));
    }
}

/// Where the zoom stands about a step's threshold, the mantissa 1/√2 (`m`, frexp's, in [0.5, 1)): 0 a twelfth of an
/// octave below it, 1 a twelfth above, linear in log2 between (dash_twice's band).
[[nodiscard]] double dash_band(double m) noexcept { return (pm::log2(m) + 0.5 + (1.0 / 12.0)) * 6.0; }

} // namespace

std::array<double, 2> ground_dash(double metres_per_px, const std::array<double, 2>& dash) noexcept {
    // the power of two nearest in log2 (2^e where the mantissa is at least 1/√2, else 2^(e - 1): exact, as frexp is),
    // but within the band about the threshold the finer, the doubled pattern drawn with it by dash_twice's share
    int e = 0;
    const double m = std::frexp(std::max(metres_per_px, 1e-6), &e);
    const double step = std::ldexp(1.0, m < 0.70710678118654752 ? e - 1 : e); // RED (mend 3): the step flips
    return {dash[0] * step, (dash[0] + dash[1]) * step};
}

double dash_twice(double metres_per_px) noexcept {
    int e = 0;
    const double u = dash_band(std::frexp(std::max(metres_per_px, 1e-6), &e));
    return 0.0 * u; // RED (mend 3): no dissolve
}

void Ground::decide_strokes(const view::Camera& cam, const DrawnTile& t, TileDecisions& d) const {
    const GroundFrame& f = frame_;
    const geo::GroundTile& g = *t.ground;
    d.stroke_drawn.assign(g.strokes.size(), 0);
    d.stroke_width.assign(g.strokes.size(), 0.0);
    for (std::uint32_t i = 0; i < g.strokes.size(); ++i) {
        const geo::Stroke& s = g.strokes[i];
        if ((t.cells & (std::uint64_t{1} << s.cell)) == 0) continue;
        // the sett roads' courses and the other lines, unless the map leaves them out
        if (f.out(s.kind == geo::StrokeKind::setts ? style::camera_part::setts : style::camera_part::ground_lines)) {
            continue;
        }
        if (s.kind == geo::StrokeKind::bridge && (f.weather || f.night)) continue;
        // a sett road's courses: `not night and not eye and cam.depth((pts[0][0], 0, pts[0][1])) < min(500, sett_d)`
        if (s.kind == geo::StrokeKind::setts && (f.night || (f.weather && cam.spec().pitch < 10) ||
                                                 !(cam.depth({s.from.x, 0.0, s.from.z}) < geo::setts_depth))) {
            continue;
        }
        // draw_over's radius cut, in engine mode
        if (f.engine && s.line_count > 0 && !near_line(f, std::span(g.points).subspan(s.line, s.line_count), s.near)) {
            continue;
        }
        // a big road's lines: with its asphalt (`if not d: continue`)
        if (s.fill && (d.drawn[*s.fill] & drawn_bit::street) == 0) continue;
        double width = s.width.css;
        if (width == 0.0) {
            // regions.py's px(cam, w, p): max(0.25, w * focal / max(depth at the ground, 1))
            const view::Vec3 k = cam.cam({s.width.at.x, 0.0, s.width.at.z});
            width = pm::max(0.25, (s.width.metres * cam.focal()) / pm::max(k.z, 1.0));
            // a big road's lines: `if sw > 0.3`; in the app's map the line stage cuts them by each point's own px,
            // so a road under the camera keeps its lines however far its middle point lies, and they are left out
            // here only where all of their asphalt lies beyond the depth of that px (2 m spare for the GPU's floats)
            const double cut = px_cut(s.kind);
            if (cut > 0 && !f.grounded && !(width > cut)) continue;
            if (cut > 0 && f.grounded && s.fill &&
                !(nearest_depth(cam, g.fills[*s.fill]) - 2.0 <= (s.width.metres * cam.focal()) / cut)) {
                continue;
            }
            if (f.exact) width = printed(width, 2);
        }
        d.stroke_drawn[i] = 1;
        d.stroke_width[i] = width;
    }
}

gpu::Result<void> Ground::make_line_pipelines(const frame::PassContext& context, Pipelines& p) const {
    gpu::GraphicsDesc line = ground_desc(context, p, "ground lines", "stroke_vs", "stroke_fs");
    translucent(line);
    ATLAS_GPU_LET(l, frame::make_pipeline(context, line, frame::Overdraw::translucent));
    p.line = std::move(l);
    return {};
}

void Ground::write_lines(const frame::FrameState& state, std::vector<std::uint32_t>& words, std::uint32_t& runs,
                         std::array<std::uint32_t, 2>& instances) {
    // the drawn strokes in the renders' order: their phase, then their painter slot (ties as emitted); the coaster
    // tracks' shadows among draw_over's
    constexpr std::uint32_t none = std::numeric_limits<std::uint32_t>::max();
    struct Drawn {
        bool marks;
        std::uint32_t slot;
        std::uint32_t tile;
        std::uint32_t stroke;
        std::uint32_t shadow = none;
    };
    std::vector<Drawn> drawn;
    for (std::uint32_t t = 0; t < frame_.tiles.size(); ++t) {
        const DrawnTile& tile = frame_.tiles[t];
        const geo::GroundTile& g = *tile.ground;
        if (!tile.pass->ranges[1]) continue;
        for (std::uint32_t i = 0; i < g.strokes.size(); ++i) {
            if (frame_.stroke_drawn[tile.strokes + i] == 0) continue;
            const geo::Stroke& s = g.strokes[i];
            drawn.push_back(
                {.marks = !over_phase(s), .slot = slot(s.group, stroke_order(tile, i), s.sub), .tile = t, .stroke = i});
        }
    }
    for (std::uint32_t j = 0; j < frame_.track_shadows.size(); ++j) {
        const TrackShadow& e = frame_.track_shadows[j];
        if (!frame_.tiles[e.tile].pass->ranges[1]) continue;
        drawn.push_back(
            {.marks = false, .slot = slot(geo::group::over + 4, 1 + j, 0), .tile = e.tile, .stroke = 0, .shadow = j});
    }
    std::ranges::stable_sort(
        drawn, [](const Drawn& a, const Drawn& b) { return a.marks != b.marks ? b.marks : a.slot < b.slot; });
    // the quay walls' courses' lines' ends first (Quays.cpp): their runs follow the others'
    std::vector<CoursePath> courses;
    write_course_points(words, courses);
    // the runs: one per polyline, 8 words each; a dashed one's table after the segments
    runs = static_cast<std::uint32_t>(words.size());
    std::array<std::vector<std::uint32_t>, 2> segments;
    std::uint32_t run = 0;
    std::vector<std::uint32_t> tables;
    std::vector<std::pair<std::size_t, std::size_t>> dashed; // a dashed run's flags word, its table's first word
    // the metres a CSS px takes at the camera's target, whose step a park's edge's dashes on the ground take (none
    // without a view: nothing dashed)
    const std::optional<double> metres_per_px =
        state.view ? std::optional<double>(state.view->camera().spec().dist / state.view->camera().focal())
                   : std::nullopt;
    // the woods' shadows' union is drawn between the over lines before its slot and those after
    const std::uint32_t woods_slot = slot(geo::group::over + 4, 0, 0);
    std::optional<std::uint32_t> woods_split;
    // the tracks' shadows in th['shadow'] at shadow_op · .9 as the SVG prints it
    const style::ThemeBlock& th = state.theme;
    const geo::Rgba shade{.r = th.shadow.r,
                          .g = th.shadow.g,
                          .b = th.shadow.b,
                          .a = static_cast<std::uint8_t>(std::lround(printed(th.shadow_opacity * 0.9, 2) * 255.0))};
    // an instance word holds 18 bits of its run (and 14 of its segment): the runs past them are left out, never
    // wrapped onto another run's words; a polyline of more segments than a run holds is drawn in pieces, a run each
    // (passes/LinePieces.hpp), but a pair polyline, which is left out
    constexpr std::uint32_t max_runs = 1U << 18U;
#if defined(ATLAS_TESTS)
    const std::uint32_t most = lines_most_;
#else
    constexpr std::uint32_t most = run_segments_most;
#endif
    std::uint32_t left_out = 0;
    std::vector<std::uint32_t> whole; // a dashed polyline's table, cut into its pieces' slices
    for (const Drawn& d : drawn) {
        if (run >= max_runs) break;
        if (!d.marks && !woods_split && d.slot > woods_slot) {
            woods_split = static_cast<std::uint32_t>(segments[0].size());
        }
        if (d.shadow != none) {
            // a coaster track's shadow: its points (x, z, height) moved by the sun's offset in the line stage; a post's
            // from its point's foot to its point moved; round-capped; in the app's map in its metres, each end px at
            // its own depth (LINE_METRES: no cut)
            const TrackShadow& e = frame_.track_shadows[d.shadow];
            const DrawnTile& tile = frame_.tiles[d.tile];
            const geo::GroundTile& g = *tile.ground;
            const std::uint32_t polyline = g.tracks[e.track].polyline;
            const std::uint32_t at =
                (tile.pass->ranges[1].offset / 4) + g.layout.points.first + g.polyline_words[polyline];
            // a post: its one point; a stretch: its segments in pieces, each its points' (x, z, height) from its own
            // first, the joins across a cut the stretch's
            const std::uint32_t n = e.count < 2 ? 0 : e.count - 1;
            LinePiece piece = e.post ? LinePiece{.from = 0, .points = e.count, .first = 0, .segments = 1}
                                     : next_line_piece({}, n, most);
            for (; piece.segments > 0 && run < max_runs;
                 piece = e.post ? LinePiece{} : next_line_piece(piece, n, most)) {
                words.push_back(d.tile);
                words.push_back(at + (3 * (e.first + piece.from)));
                words.push_back(piece.points);
                words.push_back(std::bit_cast<std::uint32_t>(static_cast<float>(g.polylines[polyline].y)));
                words.push_back(std::bit_cast<std::uint32_t>(static_cast<float>(e.width)));
                words.push_back(shade.packed());
                words.push_back(d.slot);
                words.push_back(shaders::LINE_SHADOW | shaders::LINE_CAP_ROUND | (e.post ? shaders::LINE_POST : 0U) |
                                (frame_.grounded ? shaders::LINE_METRES : 0U));
                for (std::uint32_t k = 0; k < piece.segments; ++k) {
                    segments[0].push_back((run << 14U) | (piece.first + k));
                }
                ++run;
            }
            continue;
        }
        const DrawnTile& tile = frame_.tiles[d.tile];
        const geo::GroundTile& g = *tile.ground;
        const geo::Stroke& s = g.strokes[d.stroke];
        const std::uint32_t base = (tile.pass->ranges[1].offset / 4) + g.layout.points.first;
        // the app's map: a line px wide in its metres, each point px at its own depth (LINE_METRES), drawn over its cut
        // (hundredths of a CSS px where a dashed run's table would be: such a line is never dashed)
        const bool metres = frame_.grounded && s.width.css == 0.0;
        ATLAS_ASSERT(!metres || s.dash[0] == 0);
        const std::uint32_t in_metres =
            metres ? shaders::LINE_METRES |
                         (static_cast<std::uint32_t>(std::lround(px_cut(s.kind) * 100.0)) << shaders::LINE_DASH_SHIFT)
                   : 0U;
        const auto width = static_cast<float>(metres ? s.width.metres : frame_.stroke_width[tile.strokes + d.stroke]);
        for (std::uint32_t p = s.first; p < s.first + s.count && run < max_runs; ++p) {
            const geo::Polyline& pl = g.polylines[p];
            // its segments: a polyline's between its points, a pair polyline's lines
            const std::uint32_t n = pl.pairs ? pl.count / 2 : (pl.count < 2 ? 0 : pl.count - 1);
            if (n == 0) continue;
            // a pair polyline is never cut: each of its lines looks back at the lines before it in its run (the line
            // stage's sett_before), and its reaches lie after its points (first + 2 · count + its line); one of more
            // lines than a run holds (a sett road's courses along 9.8 km of one way) is left out, counted
            if (pl.pairs && n > run_segments_most) {
                ++left_out;
                continue;
            }
            // butt caps, miter joins (limit 4): the SVG's defaults; a sett road's courses: lines of their own, the
            // path's opacity a layer (the paint's alpha); a park's edge dashed on the ground (G2)
            std::uint32_t flags = (pl.pairs ? shaders::LINE_PAIRS | shaders::LINE_LAYER : 0U) | in_metres;
            // the app's map: a bridge's lines at the edges of its street as wide as its way, each point twice as far
            // from the middle of it and its mirror on the other line (its words on, signed, where the table would be:
            // the line is neither dashed nor in metres; its mirror's polyline follows or precedes its own, as long)
            if (frame_.grounded && s.mirror != 0) {
                ATLAS_ASSERT(!metres && s.dash[0] == 0 && s.count == 1);
                const std::int64_t mirror =
                    static_cast<std::int64_t>(
                        g.polyline_words[static_cast<std::uint32_t>(static_cast<std::int64_t>(p) + s.mirror)]) -
                    static_cast<std::int64_t>(g.polyline_words[p]);
                ATLAS_ASSERT(mirror != 0 && mirror > -(std::int64_t{1} << (31U - shaders::LINE_DASH_SHIFT)) &&
                             mirror < (std::int64_t{1} << (31U - shaders::LINE_DASH_SHIFT)));
                flags |= static_cast<std::uint32_t>(static_cast<std::int32_t>(mirror)) << shaders::LINE_DASH_SHIFT;
            }
            const bool dash = s.dash[0] > 0 && metres_per_px;
            if (dash) flags |= shaders::LINE_DASH;
            const std::array<double, 2> on_ground =
                dash ? ground_dash(*metres_per_px, s.dash) : std::array<double, 2>{};
            const double twice = dash ? dash_twice(*metres_per_px) : 0.0;
            // in pieces where it is longer than a run holds, each its own words (the mirror's offset is the same for
            // every piece, both lines as long) and its slice of the line's one dash table, so the dashes run on across
            // a cut; within it, one run of the whole line
            const bool cut = !pl.pairs && n > most;
            if (dash && cut) {
                whole.clear();
                dash_table(std::span(g.points).subspan(pl.first, pl.count), on_ground, twice, whole);
            }
            LinePiece piece = cut ? next_line_piece({}, n, most)
                                  : LinePiece{.from = 0, .points = pl.count, .first = 0, .segments = n};
            for (; piece.segments > 0 && run < max_runs; piece = cut ? next_line_piece(piece, n, most) : LinePiece{}) {
                words.push_back(d.tile);
                words.push_back(base + g.polyline_words[p] + (2 * piece.from));
                words.push_back(piece.points);
                words.push_back(std::bit_cast<std::uint32_t>(static_cast<float>(pl.y)));
                words.push_back(std::bit_cast<std::uint32_t>(width));
                words.push_back(rgba_of(s.paint, frame_.night));
                words.push_back(d.slot);
                if (dash) {
                    dashed.emplace_back(words.size(), tables.size());
                    if (cut) {
                        // the dash, the period and the doubled pattern's share, then its points' places
                        tables.insert(tables.end(), whole.begin(), whole.begin() + dash_head);
                        const auto from = static_cast<std::ptrdiff_t>(piece.from) + dash_head;
                        tables.insert(tables.end(), whole.begin() + from,
                                      whole.begin() + from + static_cast<std::ptrdiff_t>(piece.points));
                    } else {
                        dash_table(std::span(g.points).subspan(pl.first, pl.count), on_ground, twice, tables);
                    }
                }
                words.push_back(flags);
                for (std::uint32_t k = 0; k < piece.segments; ++k) {
                    segments[d.marks ? 1U : 0U].push_back((run << 14U) | (piece.first + k));
                }
                ++run;
            }
        }
    }
    words_->lines_left_out = left_out;
    // a quay wall's courses: a run a path, each of its lines a pair of its own points in the words (three f32 each:
    // the draw's GROUND_COURSES), butt-ended, at its path's slot, in its joints' colour at the path's opacity (its
    // lines lie apart, a course from each other: they blend as one layer would)
    std::vector<std::uint32_t> course_segments;
    for (const CoursePath& c : courses) {
        if (run >= max_runs) break;
        const QuayFace& e = frame_.quays[c.face];
        const geo::Rgba joints{.r = static_cast<std::uint8_t>((e.colour >> 16U) & 0xFFU),
                               .g = static_cast<std::uint8_t>((e.colour >> 8U) & 0xFFU),
                               .b = static_cast<std::uint8_t>(e.colour & 0xFFU),
                               .a = static_cast<std::uint8_t>(std::lround(e.opacity * 255.0))};
        words.push_back(e.tile);
        words.push_back(c.first);
        words.push_back(2 * c.lines);
        words.push_back(0U);
        words.push_back(std::bit_cast<std::uint32_t>(static_cast<float>(e.width)));
        words.push_back(joints.packed());
        words.push_back(slot(geo::group::quay, c.face, 0));
        words.push_back(shaders::LINE_PAIRS);
        for (std::uint32_t k = 0; k < c.lines; ++k) course_segments.push_back((run << 14U) | k);
        ++run;
    }
    words_->run_count = run;
    words_->woods_split = woods_split.value_or(static_cast<std::uint32_t>(segments[0].size()));
    for (std::size_t phase = 0; phase < 2; ++phase) {
        instances[phase] = static_cast<std::uint32_t>(words.size());
        words.insert(words.end(), segments[phase].begin(), segments[phase].end());
        words_->instance_count[phase] = static_cast<std::uint32_t>(segments[phase].size());
    }
    words_->course_instances = static_cast<std::uint32_t>(words.size());
    words.insert(words.end(), course_segments.begin(), course_segments.end());
    words_->course_count = static_cast<std::uint32_t>(course_segments.size());
    // the dash tables, each run's flags naming its own; a run whose table begins beyond the flags' reach (2^22 words
    // on) is drawn solid
    const std::size_t base = words.size();
    words.insert(words.end(), tables.begin(), tables.end());
    for (const auto& [flags, first] : dashed) {
        if ((base + first) < (std::size_t{1} << (32U - shaders::LINE_DASH_SHIFT))) {
            words[flags] |= static_cast<std::uint32_t>(base + first) << shaders::LINE_DASH_SHIFT;
        } else {
            words[flags] &= ~shaders::LINE_DASH;
        }
    }
}

#if defined(ATLAS_TESTS)
std::uint32_t Ground::line_runs() const noexcept { return words_ != nullptr ? words_->run_count : 0; }

std::uint32_t Ground::lines_left_out() const noexcept { return words_ != nullptr ? words_->lines_left_out : 0; }
#endif

void Ground::record_lines(const frame::Recording& r, std::uint32_t phase) {
    const std::size_t k = phase == phase_over ? 0 : 1;
    const Words& w = *words_;
    const std::uint32_t count = w.instance_count[k];
    // draw_over's woods' shadows lie among its lines (after the marine works, before the tracks' shadows)
    const bool woods = k == 0 && frame_.woods;
    if (count == 0 && !woods) return;
    const vk::raii::CommandBuffer& cmd = r.frame.cmd;
    layouts::ground_ground::PushConstants pc{};
    pc.at = {w.tiles, w.slots, w.theme, w.runs};
    const auto samples = static_cast<std::uint32_t>(r.frame.pass.spec().config.samples());
    // the app's map: a line of a fixed width from the near plane on, as a line in metres
    pc.mode = {(frame_.night ? ground_flag::night : 0U) | (frame_.grounded ? ground_flag::near_clip : 0U), 0U,
               w.instances[k], samples};
    // the moment's own sun, by which the tracks' shadows move
    pc.rows = {static_cast<float>(frame_.light[0]), static_cast<float>(frame_.light[1]),
               static_cast<float>(frame_.light[2]), 0.0F};
    const auto lines = [&](std::uint32_t first, std::uint32_t n) {
        if (n == 0) return;
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipelines_->line);
        cmd.pushConstants<layouts::ground_ground::PushConstants>(*pipelines_->layout, frame::push_stages, 0, pc);
        cmd.draw(6, n, 0, first);
        r.counters.draw(k == 0 ? "ground over lines" : "ground marks", std::uint64_t{n} * 2, n);
    };
    const std::uint32_t split = woods ? std::min(w.woods_split, count) : count;
    lines(0, split);
    if (woods) record_woods(r);
    lines(split, count - split);
}

void Ground::emit_lines(const frame::FrameState& state, twin::Stream& out, std::int32_t above) const {
    if (!state.view) return;
    TwinPlacer placer(state, state.view->camera());
    std::vector<twin::Point> points;
    std::vector<std::uint32_t> ends;
    std::vector<twin::Subpath> subpaths;
    for (const DrawnTile& t : frame_.tiles) {
        const geo::GroundTile& g = *t.ground;
        for (std::uint32_t i = 0; i < g.strokes.size(); ++i) {
            if (frame_.stroke_drawn[t.strokes + i] == 0) continue;
            const geo::Stroke& s = g.strokes[i];
            points.clear();
            ends.clear();
            for (std::uint32_t p = s.first; p < s.first + s.count; ++p) {
                const geo::Polyline& pl = g.polylines[p];
                // draw_over's line_d runs; the tram tracks' and the bridges' points joined; a sett road's lines each
                // where both its ends project
                if (pl.pairs) {
                    for (std::uint32_t k = 0; k + 1 < pl.count; k += 2) {
                        placer.runs(t, std::span(g.points).subspan(pl.first + k, 2), pl.y, points, ends);
                    }
                } else if (s.kind == geo::StrokeKind::tram || s.kind == geo::StrokeKind::bridge) {
                    placer.joined(t, std::span(g.points).subspan(pl.first, pl.count), pl.y, points, ends);
                } else {
                    placer.runs(t, std::span(g.points).subspan(pl.first, pl.count), pl.y, points, ends);
                }
            }
            if (ends.empty()) continue; // `if pp.size > 1` / `if rl`: no run, no path
            subpaths.clear();
            std::uint32_t start = 0;
            for (const std::uint32_t e : ends) {
                subpaths.push_back(
                    {.points = std::span<const twin::Point>(points).subspan(start, e - start), .closed = false});
                start = e;
            }
            out.at(slot(s.group, stroke_order(t, i), s.sub), over_phase(s) ? above : out.root());
            twin::Style st;
            st.fill = twin::Paint{};
            const geo::Rgba c = frame_.night ? s.paint.night : s.paint.day;
            st.stroke =
                twin::Paint::colour(0xFF00'0000U | (std::uint32_t{c.r} << 16U) | (std::uint32_t{c.g} << 8U) | c.b);
            // the renders' one width (the twin is their frames': the app's map, whose lines in metres widen along
            // them, emits none)
            st.stroke_width = static_cast<float>(frame_.stroke_width[t.strokes + i]);
            // a park's edge's stroke-dasharray (the renders' px along the screen: the frame's dashes lie on the
            // ground, G2, so the twin no longer gives this one line's)
            const std::array<float, 2> dash{static_cast<float>(s.dash[0]), static_cast<float>(s.dash[1])};
            if (s.dash[0] > 0) st.dashes = dash;
            // a sett road's courses, a park's edge: the path at its opacity
            twin::Node node;
            node.opacity = static_cast<float>(s.opacity);
            out.path(st, subpaths, node);
        }
    }
}

} // namespace atlas::passes
