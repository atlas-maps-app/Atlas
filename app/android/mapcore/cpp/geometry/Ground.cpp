// The ground of a render tile (geometry/Ground.hpp): render/amsterdam.py:615 render's ground and marks and regions.py's
// draw_under and draw_over, element by element in the port's arithmetic (R/Amsterdam.kt render, drawRoads,
// groundMarks; R/Regions.kt drawUnder, drawOver).
#include "geometry/Ground.hpp"

#include "base/assert.hpp"
#include "base/pymath/PyMath.hpp"
#include "geometry/BigRoad.hpp"
#include "geometry/Items.hpp"
#include "geometry/MitreShader.hpp"
#include "geometry/RoofShapes.hpp"
#include "geometry/Water.hpp"
#include "style/Palette.hpp"
#include "sun/Hulls.hpp"
#include "sun/Samples.hpp"
#include "tiles/Checksums.hpp"
#include "tiles/Simplify.hpp"
#include "tiles/Source.hpp"
#include "tiles/layers/Buildings.hpp"
#include "tiles/layers/Ground.hpp"
#include "tiles/layers/Lines.hpp"
#include "tiles/layers/Points.hpp"
#include "tiles/layers/Water.hpp"

#include <mapbox/earcut.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace atlas::geometry {

namespace pm = atlas::pymath;
namespace tl = atlas::tiles;

namespace {

// ---------------------------------------------------------------- the renders' literals (code, not the style)

// regions.py:537 the canopy's fill (drawn at .55; the filter is K17's)
constexpr Rgba canopy_black{.r = 0, .g = 0, .b = 0, .a = 255};

/// The land kinds the canopy covers (regions.py:534).
constexpr std::array<std::string_view, 3> canopy_kinds = {"forest", "wood", "scrub"};

/// The land kinds drawn as a lawn, in their area's colour (regions.py's LAWN_KINDS, draw_under at regions.py:530).
constexpr std::array<std::string_view, 3> lawn_kinds = {"park", "garden", "grass"};

/// The areas drawn in their mapped surface where TONE holds (amsterdam.py:665).
constexpr std::array<std::string_view, 3> surfaced = {"pedestrian", "square", "parking"};

[[nodiscard]] bool in(std::string_view s, std::span<const std::string_view> set) noexcept {
    return std::ranges::find(set, s) != set.end();
}

/// The cell of feature `i` of a layer (its features are sorted by cell).
class CellOf {
public:
    explicit CellOf(const tl::Layer& l) noexcept : first_(l.cell_first) {}
    [[nodiscard]] std::uint8_t operator()(std::uint32_t i) noexcept {
        while (cell_ + 1 < first_.size() && first_[cell_ + 1] <= i) ++cell_;
        return static_cast<std::uint8_t>(cell_);
    }

private:
    std::span<const std::uint32_t> first_;
    std::size_t cell_ = 0;
};

/// A feature's OpenStreetMap element as its order key holds it (OrderKey::element): type << 62 | id << 18 | part, the
/// type a way unless the tile's `otype` says relation; ids past 2^44 and parts past 2^18 held at their largest.
[[nodiscard]] std::uint64_t element_of(const tl::Layer& l, std::uint8_t id, std::uint8_t otype, std::uint8_t part,
                                       std::uint32_t i) noexcept {
    const std::int64_t v = id == 0xFF ? 0 : l.integer(id, i);
    const bool relation = otype != 0xFF && l.string(otype, i).value_or("") == "relation";
    const std::int64_t k = part == 0xFF ? 0 : l.integer(part, i);
    const std::uint64_t ids = std::min<std::uint64_t>(static_cast<std::uint64_t>(std::max<std::int64_t>(v, 0)),
                                                      (std::uint64_t{1} << 44U) - 1);
    const std::uint64_t parts = std::min<std::uint64_t>(static_cast<std::uint64_t>(std::max<std::int64_t>(k, 0)),
                                                        (std::uint64_t{1} << 18U) - 1);
    return (std::uint64_t{relation ? 2U : 1U} << 62U) | (ids << 18U) | parts;
}

/// The distance between segments ab and cd in the plane, 0 where they cross (a sett line's reach back).
[[nodiscard]] double segment_distance(P2 a, P2 b, P2 c, P2 d) noexcept {
    auto side = [](P2 o, P2 p, P2 q) { return ((p.x - o.x) * (q.z - o.z)) - ((p.z - o.z) * (q.x - o.x)); };
    const double d1 = side(c, d, a);
    const double d2 = side(c, d, b);
    const double d3 = side(a, b, c);
    const double d4 = side(a, b, d);
    if (((d1 > 0 && d2 < 0) || (d1 < 0 && d2 > 0)) && ((d3 > 0 && d4 < 0) || (d3 < 0 && d4 > 0))) return 0.0;
    auto to = [](P2 p, P2 s, P2 e) {
        const double ex = e.x - s.x;
        const double ez = e.z - s.z;
        const double l2 = (ex * ex) + (ez * ez);
        const double t = l2 > 0 ? pm::max(0.0, pm::min(1.0, (((p.x - s.x) * ex) + ((p.z - s.z) * ez)) / l2)) : 0.0;
        const double dx = p.x - (s.x + (t * ex));
        const double dz = p.z - (s.z + (t * ez));
        return std::sqrt((dx * dx) + (dz * dz));
    };
    return pm::min(pm::min(to(a, c, d), to(b, c, d)), pm::min(to(c, a, b), to(d, a, b)));
}

/// A style's colour by day and at night as an element's paint.
[[nodiscard]] Paint paint_of(const tl::DayNight& c) noexcept { return {.day = rgba(c.day), .night = rgba(c.night)}; }

/// draw_over's ORDER: the stable sort of S['aero'] by kind (the packer's GroundKeys.AERO_ORDER), or none for a kind the
/// renders do not draw.
[[nodiscard]] std::optional<int> aero_order(std::string_view kind) noexcept {
    if (kind == "stopway") return 0;
    if (kind == "taxiway" || kind == "taxilane") return 1;
    if (kind == "runway") return 2;
    if (kind == "parking_position") return 3;
    return std::nullopt;
}

/// A double's bits in an order that compares as the double does (-0 as +0, as Python's sort takes them).
[[nodiscard]] std::uint64_t orderable(double d) noexcept {
    if (d == 0.0) d = 0.0;
    const auto bits = std::bit_cast<std::uint64_t>(d);
    return (bits >> 63U) != 0 ? ~bits : bits | (std::uint64_t{1} << 63U);
}

/// The points of a tile's drawn lines by family, which of them more than one line passes through, and at each such
/// point, a node (the points equal, since node ids do not reach a tile), the lines' ways out of it as they are laid,
/// each with its line's level: a line's end gives one, a line running through two, and a closed line's closing point
/// two ends, where its ribbon's ends meet. Builder::caps judges each node's ways out for the one cap it may need
/// (Builder::node_cap).
class Meets {
public:
    /// The lines capped where two of a family meet; none is joined to another family's.
    enum class Family : std::uint8_t { street, rail, big, taxiway };

    /// A line's way out of a node: its direction (a unit vector), its half width as the app's map draws it, its line's
    /// level (level_of) and fill, whether the line ends there (else it runs through), and the node's index.
    struct Out {
        P2 along;
        double r = 0;
        std::int64_t level = 0;
        std::uint32_t fill = 0;
        bool end = false;
        std::uint32_t node = 0;
    };

    void clear() noexcept {
        seen_.clear();
        nodes_.clear();
        at_.clear();
        outs_.clear();
    }

    /// The points of line `line` of `family` (every line's, before any is laid).
    void add(Family family, std::uint32_t line, std::span<const P2> pts) {
        for (const P2& p : pts) {
            const auto [it, fresh] = seen_.try_emplace(key(family, p), line);
            if (!fresh && it->second != line) it->second = shared;
        }
    }

    /// Whether more than one line of `family` passes through p.
    [[nodiscard]] bool shared_at(Family family, const P2& p) const {
        const auto it = seen_.find(key(family, p));
        return it != seen_.end() && it->second == shared;
    }

    /// A laid line's ways out of the nodes it passes through, at its `level`: its centreline `c` (its points as add
    /// took them), drawn `r` out from its middle, its fill `fill`. A closed line's closing point is a node by itself.
    void meet(Family family, std::int64_t level, std::span<const P2> c, double r, std::uint32_t fill) {
        const std::size_t n = c.size();
        if (n < 2 || !(r > 0.0) || !std::isfinite(r)) return;
        const bool closed = n >= 3 && c.front() == c.back();
        for (std::size_t k = 0; k < n; ++k) {
            const bool closing = closed && (k == 0 || k + 1 == n);
            if (!closing && !shared_at(family, c[k])) continue;
            const auto [it, fresh] = nodes_.try_emplace(key(family, c[k]), static_cast<std::uint32_t>(at_.size()));
            if (fresh) at_.push_back(c[k]);
            // toward the first point apart from it each way along the line: an end's one way, an inner point's two
            for (const bool forward : {false, true}) {
                std::optional<P2> along;
                for (std::size_t j = k; forward ? j + 1 < n : j > 0;) {
                    j = forward ? j + 1 : j - 1;
                    const double dx = c[j].x - c[k].x;
                    const double dz = c[j].z - c[k].z;
                    // (its length as ribbon takes it, so that a cap's end is its way's own to the bit: Builder::cap)
                    const double l = pm::hypot(dx, dz);
                    if (l > 0.0) {
                        along = P2{.x = dx / l, .z = dz / l};
                        break;
                    }
                }
                if (!along) continue;
                const bool end = forward ? k == 0 : k + 1 == n;
                outs_.push_back(
                    {.along = *along, .r = r, .level = level, .fill = fill, .end = end, .node = it->second});
            }
        }
    }

    /// Each node's ways out, the nodes in the order the lines first met them and a node's ways out by level, the lowest
    /// first: f(its point, its ways out).
    template <typename F>
    void each(const F& f) {
        std::ranges::stable_sort(outs_, {}, [](const Out& o) { return std::pair{o.node, o.level}; });
        for (std::size_t i = 0; i < outs_.size();) {
            std::size_t j = i + 1;
            while (j < outs_.size() && outs_[j].node == outs_[i].node) ++j;
            f(at_[outs_[i].node], std::span<const Out>(outs_).subspan(i, j - i));
            i = j;
        }
    }

    /// A line's level among its family's: on a bridge or not, and its layer (hundredths).
    [[nodiscard]] static std::int64_t level_of(bool bridge, double layer) noexcept {
        const double hundredths = std::isfinite(layer) ? std::round(layer * 100.0) : 0.0;
        const auto l = static_cast<std::int64_t>(std::clamp(hundredths, -1.0e9, 1.0e9));
        return (l * 2) + (bridge ? 1 : 0);
    }

private:
    static constexpr std::uint32_t shared = 0xFFFF'FFFFU;
    struct Key {
        Family family = Family::street;
        std::uint64_t x = 0;
        std::uint64_t z = 0;
        friend constexpr bool operator==(const Key&, const Key&) = default;
    };
    struct Hash {
        [[nodiscard]] std::size_t operator()(const Key& k) const noexcept {
            std::uint64_t h = (k.x * 0x9E37'79B9'7F4A'7C15ULL) ^ (k.z + 0x632B'E59B'D9B4'E019ULL + (h_shift(k.x)));
            h ^= static_cast<std::uint64_t>(k.family) * 0xC2B2'AE3D'27D4'EB4FULL;
            return static_cast<std::size_t>(h ^ (h >> 29U));
        }
        [[nodiscard]] static std::uint64_t h_shift(std::uint64_t v) noexcept { return (v << 6U) + (v >> 2U); }
    };
    [[nodiscard]] static Key key(Family family, const P2& p) noexcept {
        // (+ 0.0 takes -0 as +0)
        return {.family = family,
                .x = std::bit_cast<std::uint64_t>(p.x + 0.0),
                .z = std::bit_cast<std::uint64_t>(p.z + 0.0)};
    }
    std::unordered_map<Key, std::uint32_t, Hash> seen_;
    std::unordered_map<Key, std::uint32_t, Hash> nodes_;
    std::vector<P2> at_;
    std::vector<Out> outs_;
};

/// Builds one tile's ground.
class Builder {
public:
    Builder(const tl::Tile& tile, const tl::RenderHead& head, const tl::Style& style, std::uint8_t level,
            GroundTile& out) noexcept
        : tile_(tile), head_(head), style_(style), level_(level), out_(out) {}

    void build() {
        // half a pixel at the nearest view at the tile's poleward edge: the least notch its caps fill, the least move
        // of a vertex by the shader's mitre that pack marks
        const std::int64_t poleward =
            std::max(std::abs(std::int64_t{tile_.header.south}), std::abs(std::int64_t{tile_.header.north}));
        out_.half_pixel = nearest_half_pixel(1e-7 * static_cast<double>(poleward));
        ground();
        roads();
        lines();
        water();
        quays();
        streaks();
        out_.water_y = style_.water_y;
        out_.reflection_style = style_.reflections;
        out_.drizzle_style = style_.drizzle;
    }

private:
    /// A ring of a layer's geometry column in metres, simplified at the level when `simplified`.
    std::uint32_t ring(const tl::RingView& r, bool simplified) {
        const auto first = static_cast<std::uint32_t>(out_.points.size());
        const tl::Frame& f = head_.frame;
        if (simplified && level_ > 0 && r.has_keep) {
            kept_.resize(r.size());
            const tl::Simplified s = tl::simplify(r, level_, f, kept_);
            for (std::size_t k = 0; k < s.count; ++k)
                out_.points.push_back({f.x(r.lon[kept_[k]]), f.z(r.lat[kept_[k]])});
        } else {
            for (std::size_t k = 0; k < r.size(); ++k) out_.points.push_back({f.x(r.lon[k]), f.z(r.lat[k])});
        }
        return first;
    }

    [[nodiscard]] std::span<const P2> points(std::uint32_t first, std::uint32_t count) const noexcept {
        return std::span<const P2>(out_.points).subspan(first, count);
    }

    /// A fill over points [first, first + count), its box set.
    Fill& fill(FillKind kind, std::uint16_t g, std::uint32_t order, std::uint8_t cell, std::uint32_t first,
               std::uint32_t count, double y, double margin, double min_area, Paint paint) {
        Fill f{.kind = kind,
               .group = g,
               .sub = 0,
               .cell = cell,
               .order = order,
               .first = first,
               .count = count,
               .y = y,
               .margin = margin,
               .min_area = min_area,
               .paint = paint};
        f.x0 = f.z0 = std::numeric_limits<double>::infinity();
        f.x1 = f.z1 = -std::numeric_limits<double>::infinity();
        for (const P2& p : points(first, count)) {
            f.x0 = pm::min(f.x0, p.x);
            f.x1 = pm::max(f.x1, p.x);
            f.z0 = pm::min(f.z0, p.z);
            f.z1 = pm::max(f.z1, p.z);
        }
        f.key = key_;
        out_.fills.push_back(f);
        return out_.fills.back();
    }

    /// A polyline over points [first, first + count) at height y; returns its index.
    std::uint32_t polyline(std::uint32_t first, std::uint32_t count, double y) {
        out_.polylines.push_back({.first = first, .count = count, .y = y});
        return static_cast<std::uint32_t>(out_.polylines.size() - 1);
    }

    /// Appends points; returns the first's index.
    std::uint32_t put(std::span<const P2> pts) {
        const auto first = static_cast<std::uint32_t>(out_.points.size());
        out_.points.insert(out_.points.end(), pts.begin(), pts.end());
        return first;
    }

    /// Whether a line's mitred copy (Bend::mitre, the app's map's) lies where the renders' does, within a millimetre
    /// at every point: then one copy serves both maps (a line of two points, a straight one).
    [[nodiscard]] static bool alike(std::span<const P2> renders, std::span<const P2> app) noexcept {
        if (renders.size() != app.size()) return false;
        for (std::size_t k = 0; k < renders.size(); ++k) {
            // a coordinate that is not a number lies apart: no comparison with it holds
            const bool within =
                std::fabs(renders[k].x - app[k].x) <= 1e-3 && std::fabs(renders[k].z - app[k].z) <= 1e-3;
            if (!within) return false;
        }
        return true;
    }

    /// The points of a layer's line in metres, as ring(r, false) lays them, into meet_points_.
    void meet_points(const tl::RingView& r) {
        const tl::Frame& f = head_.frame;
        meet_points_.clear();
        for (std::size_t k = 0; k < r.size(); ++k) meet_points_.push_back({f.x(r.lon[k]), f.z(r.lat[k])});
    }

    /// The cap a node needs, if any (the engine maintainer's rule, 14 Dec 2026: a cap only where ground is left
    /// uncovered, one a node), from its ways out `outs` (Meets): none without an end there; none where the widest gap
    /// between neighbouring directions is 180° or less (the ways' square ends cover the node between them); none where
    /// a way runs through at least as wide as the cap would reach out, r, the narrower half width of the two ways
    /// bounding the gap (its ribbon covers the node that far on every side, the outside of its own bend by its mitre,
    /// as at every other bend of it); none where the gap's excess over 180°, the sweep, leaves a notch narrower than
    /// half a pixel at the nearest view (out_.half_pixel) at its rim, r times the sweep wide. Else the gap's sector
    /// between the two ways' square ends: from the normal into the gap of the cap's own way, the narrower (the first
    /// where the two are as wide), the sweep round to the other's (unit vectors; the sweep positive x toward z), r out,
    /// with its own way's fill; and the lower of the two's levels. Where the other way is the wider, its normal taken
    /// cap_past further round.
    struct NodeCap {
        P2 from;
        P2 to;
        double sweep = 0;
        double r = 0;
        std::uint32_t fill = 0;
        std::int64_t level = 0;
    };
    [[nodiscard]] std::optional<NodeCap> node_cap(std::span<const Meets::Out> outs) {
        double widest_end = -1.0;
        double widest_through = -1.0;
        for (const Meets::Out& o : outs) {
            double& widest = o.end ? widest_end : widest_through;
            widest = pm::max(widest, o.r);
        }
        // (no end there, or a way through as wide as any: no gap's cap would reach past it)
        if (outs.size() < 2 || widest_through >= widest_end) return std::nullopt;
        // the directions in turn, by their angles, and the widest gap from one to the next
        angles_.clear();
        for (std::size_t k = 0; k < outs.size(); ++k) {
            angles_.emplace_back(pm::strict::atan2(outs[k].along.z, outs[k].along.x), k);
        }
        std::ranges::sort(angles_);
        double widest = -1.0;
        std::size_t a = 0;
        std::size_t b = 0;
        for (std::size_t k = 0; k < angles_.size(); ++k) {
            const std::size_t next = (k + 1) % angles_.size();
            const double gap = angles_[next].first - angles_[k].first + (next == 0 ? 2 * std::numbers::pi : 0.0);
            if (gap > widest) {
                widest = gap;
                a = angles_[k].second;
                b = angles_[next].second;
            }
        }
        const double sweep = widest - std::numbers::pi;
        if (!(sweep > 0.0)) return std::nullopt;
        const double r = pm::min(outs[a].r, outs[b].r);
        if (widest_through >= r || r * sweep < out_.half_pixel) return std::nullopt;
        // the two ways' normals into the gap, and which is the cap's own
        const P2 first{.x = -outs[a].along.z, .z = outs[a].along.x};
        const P2 second{.x = outs[b].along.z, .z = -outs[b].along.x};
        const bool own_first = !(outs[b].r < outs[a].r);
        NodeCap c{.from = own_first ? first : second,
                  .to = own_first ? second : first,
                  .sweep = own_first ? sweep : -sweep,
                  .r = r,
                  .fill = own_first ? outs[a].fill : outs[b].fill,
                  .level = std::min(outs[a].level, outs[b].level)};
        if (outs[a].r != outs[b].r) c.to = turned(c.to, own_first ? cap_past : -cap_past);
        return c;
    }

    /// The unit vector `n` turned by `angle` (radians, x toward z).
    [[nodiscard]] static P2 turned(const P2& n, double angle) noexcept {
        return {.x = (n.x * pm::cos(angle)) - (n.z * pm::sin(angle)),
                .z = (n.x * pm::sin(angle)) + (n.z * pm::cos(angle))};
    }

    /// The cap at node `at` (node_cap's `c`), the app's map's alone and drawn only with its way `way` (Fill::shown,
    /// Fill::with; the user, 2 Dec 2026: "streets the roads and paths have gaps and are not bounded together"), in its
    /// batch, colour and painter slot: its way turning about the node, a ribbon whose every place has the node in its
    /// middle and reaches c.r either side, from its way's square end (c.from) round to the other's (c.to) in steps of
    /// at most cap_most_step. One of its sides is the rim of the gap between their corners; the other lies across the
    /// node, over its way. Where the app's map lays the way as wide as it is mapped (`widened`: ground.slang's
    /// wide_point doubles each side's offset from the centreline), its places are stored half as wide, as the way's
    /// are.
    ///
    /// So its ends are the ways' own, to the bit where they are as wide (ribbon's arithmetic on the same directions),
    /// and the shader, which measures a street between a vertex and its mirror and softens the sides of one under 8 px
    /// (soft_point), draws its rim as it draws its way's side. Laid along the gap's middle instead, a cap measured its
    /// notch: the two sides of one a few pixels wide were softened, which lie on the ways' ends, and the ground showed
    /// there, up to half of a pixel, a dotted line across the street (the look's crossing scene of 14 Dec 2026,
    /// Weesperstraat).
    ///
    /// Of each step's two triangles pack draws the first, (L_i, L_i+1, R_i+1): the step's part of the gap, and as much
    /// again over its way, so that no sample falls between the two; its edge at the other way's end is that end's own.
    /// The second would only lie over its way, twice, where a street under 2 px, which is drawn at its share, would be
    /// drawn darker. Its ring crosses itself at the node and has no area, so the frame's least area says nothing of it
    /// (under 0): it is drawn where its way is.
    void cap(std::uint32_t way, const P2& at, const NodeCap& c, bool widened) {
        const Fill w = out_.fills[way];
        // the width stored, as ribbon takes one
        const double across = widened ? c.r : 2 * c.r;
        const auto steps = static_cast<std::size_t>(pm::max(1.0, std::ceil(std::fabs(c.sweep) / cap_most_step)));
        // the one side from its way's corner round to the other's, then the side across the node back
        cap_.resize(2 * (steps + 1));
        for (std::size_t k = 0; k <= steps; ++k) {
            P2 n = turned(c.from, c.sweep * static_cast<double>(k) / static_cast<double>(steps));
            if (k == 0) n = c.from; // (the ends by the ways' own directions, to the bit)
            if (k == steps) n = c.to;
            cap_[k] = {.x = at.x + ((n.x * across) / 2), .z = at.z + ((n.z * across) / 2)};
            cap_[cap_.size() - 1 - k] = {.x = at.x - ((n.x * across) / 2), .z = at.z - ((n.z * across) / 2)};
        }
        const std::uint32_t first = put(cap_);
        Fill& f = fill(w.kind, w.group, w.order, w.cell, first, static_cast<std::uint32_t>(cap_.size()), w.y, w.margin,
                       -1, w.paint);
        f.sub = w.sub;
        f.drawn = w.drawn;
        f.with = way;
        f.shown = Shown::app;
        f.key = w.key;
    }

    /// The caps of the families whose laid lines meets_ holds: one at each node that needs one (node_cap), drawn with
    /// the narrower way bounding its gap, as wide as it is mapped where the app's map lays that way so (wide_group).
    /// Where a family's lines meet at more than one level, as a bridge's ends and their approach's do, all of them
    /// together say whether they leave ground uncovered, and the cap is that of the lower of the two levels whose ways
    /// bound the gap, by that level's ways alone. Judged level by level, two pieces of a bridge leave a gap that their
    /// approach covers, and their cap would lie over the approach at the bridge's height (the tram's corner at
    /// Muntplein, the look's tram scene of 14 Dec 2026). None where that level has one end there alone: the levels join
    /// square, as mapped.
    void caps() {
        meets_.each([&](const P2& at, std::span<const Meets::Out> outs) {
            const std::optional<NodeCap> gap = node_cap(outs);
            if (!gap) return;
            const std::optional<NodeCap> c =
                node_cap(std::ranges::equal_range(outs, gap->level, {}, &Meets::Out::level));
            if (!c) return;
            const bool widened = wide_group(out_.fills[c->fill].group, out_.fills[c->fill].sub);
            cap(c->fill, at, *c, widened);
        });
    }

    // ---- render's areas and regions.py's land cover (the ground layer)
    void ground() {
        const tl::Layer* l = tile_.layer(tl::LayerId::ground);
        if (l == nullptr) return;
        CellOf cell_of(*l);
        for (std::uint32_t i = 0; i < l->count; ++i) {
            const std::uint8_t cell = cell_of(i);
            const tl::RingView r = l->ring(tl::ground::ring, i);
            if (r.size() == 0) continue;
            const auto key = static_cast<std::uint64_t>(l->integer(tl::ground::ground_key, i));
            const std::string_view kind = l->string(tl::ground::kind, i).value_or("");
            key_ = {.element = element_of(*l, tl::ground::id, l->schema->slot("otype"), l->schema->slot("part"), i)};
            if (l->integer(tl::ground::source, i) == tl::ground::source_land) {
                // draw_under: every land ring whole, grouped by kind at 0.01; the canopy over forest, wood and scrub
                const std::optional<std::uint16_t> k = style_.land_kind(kind);
                // LAND[kind] would raise: the packer writes only LAND's kinds (and the GPU's groups hold so many)
                if (!k || *k >= group::land_kinds) continue;
                const std::uint32_t first = ring(r, false);
                const auto count = static_cast<std::uint32_t>(out_.points.size() - first);
                // regions.py's sort of S['land']: by LAND's draw order, then by area, largest first
                area_scratch_.clear();
                for (const P2& p : points(first, count)) area_scratch_.emplace_back(p.x, p.z);
                key_.sort = static_cast<std::uint64_t>(style_.land_orders[*k]);
                key_.sort2 = ~std::bit_cast<std::uint64_t>(std::fabs(signed_area(area_scratch_)));
                // a lawn as its area drew it: AREA's colour, five and a half times darker at night
                const bool lawn = in(kind, lawn_kinds);
                const Rgba c = rgba(lawn ? style_.area_colour(kind) : style_.land_colours[*k]);
                const auto order = static_cast<std::uint32_t>(tl::ground_key::order(key));
                fill(FillKind::land, static_cast<std::uint16_t>(group::land + *k), order, cell, first, count, 0.01, 600,
                     0.3, {.day = c, .night = darken(c, lawn ? 0.18 : 0.2)});
                if (in(kind, canopy_kinds)) {
                    fill(FillKind::canopy, group::canopy, order, cell, first, count, 0.02, 600, 0.3,
                         {.day = canopy_black, .night = canopy_black});
                }
                continue;
            }
            // render's areas: AREA's colour, a square in its mapped surface (TONE), five and a half times darker at
            // night, at 0.02, in data order
            Rgba c = rgba(style_.area_colour(kind));
            if (in(kind, surfaced) && style_.tone) {
                if (const auto sf = l->string(l->schema->slot("tag:surface"), i)) {
                    if (const auto s = style_.surface(*sf)) c = rgba(*s);
                }
            }
            const std::uint32_t first = ring(r, true);
            const auto count = static_cast<std::uint32_t>(out_.points.size() - first);
            fill(FillKind::area, group::area, static_cast<std::uint32_t>(tl::ground_key::order(key)), cell, first,
                 count, 0.02, 900, 0.2, {.day = c, .night = darken(c, 0.18)});
        }
    }

    // ---- render's roads (drawRoads): ribbons in their mapped material, and a bridge's lines
    void roads() {
        const tl::Layer* l = tile_.layer(tl::LayerId::road);
        if (l == nullptr) return;
        CellOf cell_of(*l);
        const std::uint8_t surface = l->schema->slot("tag:surface");
        const std::uint8_t surface_colour = l->schema->slot("tag:surface:colour");
        // the points every drawn street passes through, for the caps where streets meet
        meets_.clear();
        for (std::uint32_t i = 0; i < l->count; ++i) {
            const tl::RingView r = l->ring(tl::road::line, i);
            const auto drawn = group_of_key(static_cast<std::uint64_t>(l->integer(tl::road::ground_key, i)));
            if (r.size() < 2 || !drawn) continue;
            meet_points(r);
            meets_.add(Meets::Family::street, i, meet_points_);
        }
        for (std::uint32_t i = 0; i < l->count; ++i) {
            const std::uint8_t cell = cell_of(i);
            const tl::RingView r = l->ring(tl::road::line, i);
            if (r.size() < 2) continue;
            const auto key = static_cast<std::uint64_t>(l->integer(tl::road::ground_key, i));
            const std::optional<std::uint16_t> g = group_of_key(key);
            if (!g) continue;
            key_ = {.element = element_of(*l, tl::road::id, 0xFF, 0xFF, i)};
            const std::string_view hw = l->string(tl::road::hw, i).value_or("");
            // the colour: SURF's for the surface, else the theme's road; a mapped surface:colour, else a cycleway red
            Rgba c = theme_colour(ThemeColour::road);
            const std::optional<std::string_view> sf = l->string(surface, i);
            if (sf) {
                if (const auto s = style_.surface(*sf)) c = rgba(*s);
            }
            const std::optional<std::string_view> sc = l->string(surface_colour, i);
            if (sc && !sc->empty()) {
                if (const auto s = style_.surface_colour(*sc)) c = rgba(*s);
            } else if (hw == "cycleway") {
                c = rgba(style_.cycleway);
            }
            const double w = l->decimal(tl::road::w, i).value_or(0.0);
            const bool bridge = l->boolean(tl::road::bridge, i).value_or(false);
            const double y = 0.05 + (bridge ? 0.4 : 0.0);
            centre_.clear();
            const std::uint32_t c0 = ring(r, false);
            centre_.assign(out_.points.begin() + c0, out_.points.end());
            out_.points.resize(c0);
            ribbon_.clear();
            ribbon(centre_, w / 2, ribbon_);
            const std::uint32_t first = put(ribbon_);
            const Paint paint{.day = c, .night = c.a == 0 ? c : darken(c, 0.2)};
            fill(FillKind::road, *g, static_cast<std::uint32_t>(tl::ground_key::order(key)), cell, first,
                 static_cast<std::uint32_t>(ribbon_.size()), y, 900, 0.2, paint);
            // its ways out of the nodes where it meets another street, at its level, for their caps (caps)
            meets_.meet(Meets::Family::street, Meets::level_of(bridge, l->decimal(tl::road::layer, i).value_or(0.0)),
                        centre_, w / 2, static_cast<std::uint32_t>(out_.fills.size() - 1));
            // the road loop's marks, the roads class by class, data order within a class: a bridge's lines (by day
            // without weather: the sides of ribbon(pts, w / 2 + 0.3) at 1.1, each a path), then a sett road's courses
            const bool sett = sf && *sf == "sett";
            if (bridge || sett) {
                key_.sort = *g - group::road;
                const auto marks = static_cast<std::uint64_t>(l->integer(tl::road::marks_key, i));
                if (marks != 0 && bridge) bridge_lines_of(cell, marks, w, centre_);
                if (marks != 0 && sett) setts_of(cell, marks, w, y, centre_);
            }
        }
        caps();
    }

    void bridge_lines_of(std::uint8_t cell, std::uint64_t marks, double w, std::span<const P2> centre) {
        side_.clear();
        ribbon(centre, (w / 2) + 0.3, side_);
        const std::size_t n = centre.size();
        // s_ = -1: off[:n]; s_ = 1: off[n:][::-1]
        const std::uint32_t left = put(std::span<const P2>(side_).first(n));
        std::vector<P2> right(side_.begin() + static_cast<std::ptrdiff_t>(n), side_.end());
        std::ranges::reverse(right);
        const std::uint32_t right_first = put(right);
        const auto order = static_cast<std::uint32_t>(tl::ground_key::order(marks));
        // the two lines' polylines one after the other, each point of one the mirror of the other's at its place
        for (const std::uint32_t first : {left, right_first}) {
            const std::uint32_t p = polyline(first, static_cast<std::uint32_t>(n), 1.1);
            out_.strokes.push_back({.kind = StrokeKind::bridge,
                                    .group = group::marks + 0,
                                    .sub = 0,
                                    .cell = cell,
                                    .order = order,
                                    .first = p,
                                    .count = 1,
                                    .width = {.css = style_.bridge_lines_width},
                                    .paint = {.day = rgba(style_.bridge_lines), .night = rgba(style_.bridge_lines)},
                                    .key = key_,
                                    .mirror = first == left ? 1 : -1});
        }
    }

    /// A sett road's courses (amsterdam.py's road loop): along each segment of its centreline, k = 0, 0.6, ... while
    /// k < Lg (k summed as the port sums it), a line across its width at y + 0.01; one path, its lines one polyline of
    /// pairs, and each line's reach back.
    void setts_of(std::uint8_t cell, std::uint64_t marks, double w, double y, std::span<const P2> centre) {
        // its lines counted first: past the tile's bound it has none, nor has any sett road after it
        const std::uint64_t room = setts_full_ ? 0 : most_tile_sett_lines - sett_lines_;
        std::uint64_t lines_here = 0;
        for (std::size_t i = 0; i + 1 < centre.size() && lines_here <= room; ++i) {
            const double lg = pm::dist(std::array<double, 2>{centre[i].x, centre[i].z},
                                       std::array<double, 2>{centre[i + 1].x, centre[i + 1].z});
            lines_here += turns_upto(0.0, lg, setts_step, room - lines_here, [](double k) { return k + setts_step; });
        }
        if (setts_full_ || lines_here > room) {
            setts_full_ = true;
            ++out_.cut.setts;
            return;
        }
        sett_lines_ += lines_here;
        side_.clear();
        for (std::size_t i = 0; i + 1 < centre.size(); ++i) {
            const P2 a = centre[i];
            const P2 b = centre[i + 1];
            const double lg = pm::dist(std::array<double, 2>{a.x, a.z}, std::array<double, 2>{b.x, b.z});
            // ux, uz = (b[0] - a[0]) / (Lg or 1), ...
            const double l1 = lg == 0.0 ? 1.0 : lg;
            const double ux = (b.x - a.x) / l1;
            const double uz = (b.z - a.z) / l1;
            double k = 0.0;
            while (k < lg) {
                const double cx = a.x + (ux * k);
                const double cz = a.z + (uz * k);
                // (cx_ + uz * r['w'] / 2, y + 0.01, cz_ - ux * r['w'] / 2), then the other side
                side_.push_back({.x = cx + (uz * w / 2), .z = cz - (ux * w / 2)});
                side_.push_back({.x = cx - (uz * w / 2), .z = cz + (ux * w / 2)});
                k += setts_step;
            }
        }
        if (side_.empty()) return;
        const auto lines = static_cast<std::uint32_t>(side_.size() / 2);
        const auto reach = static_cast<std::uint32_t>(out_.reaches.size());
        // each line's reaches: the farthest earlier line within each tolerance of it, six bits a level
        for (std::size_t j = 0; j < lines; ++j) {
            std::array<std::uint32_t, setts_tolerances.size()> back{};
            for (std::uint32_t t = 1; t <= std::min<std::size_t>(j, setts_back); ++t) {
                const std::size_t k = j - t;
                const double d = segment_distance(side_[2 * j], side_[(2 * j) + 1], side_[2 * k], side_[(2 * k) + 1]);
                for (std::size_t l = 0; l < back.size(); ++l) {
                    if (d <= setts_tolerances.at(l)) back.at(l) = t;
                }
            }
            std::uint32_t word = 0;
            for (std::size_t l = 0; l < back.size(); ++l) word |= back.at(l) << (6 * l);
            out_.reaches.push_back(word);
        }
        const std::uint32_t first = put(side_);
        out_.polylines.push_back({.first = first, .count = 2 * lines, .y = y + 0.01, .pairs = true, .reach = reach});
        const auto p = static_cast<std::uint32_t>(out_.polylines.size() - 1);
        Rgba paint = rgba(style_.sett_marks);
        paint.a = static_cast<std::uint8_t>(std::lround(style_.sett_marks_opacity * 255.0));
        out_.strokes.push_back({.kind = StrokeKind::setts,
                                .group = group::marks + 0,
                                .sub = 1,
                                .cell = cell,
                                .order = static_cast<std::uint32_t>(tl::ground_key::order(marks)),
                                .first = p,
                                .count = 1,
                                .width = {.css = style_.sett_marks_width},
                                .paint = {.day = paint, .night = paint},
                                .opacity = style_.sett_marks_opacity,
                                .from = centre.front(),
                                .key = key_});
    }

    // ---- the line layer: tram tracks (S['rails']), and draw_over's rail, big roads, runways and taxiways, marine
    // works and park edges
    void lines() {
        const tl::Layer* l = tile_.layer(tl::LayerId::line);
        if (l == nullptr) return;
        CellOf cell_of(*l);
        const std::uint8_t crane = l->schema->slot("crane");
        const std::uint8_t closed = l->schema->slot("closed");
        const std::uint8_t lanes_tag = l->schema->slot("tag:lanes");
        const std::uint8_t width_tag = l->schema->slot("tag:width");
        const std::uint8_t ref_tag = l->schema->slot("tag:ref");
        // the points every drawn rail (its ballast), big road and taxiway passes through, by family, for the caps where
        // two of a family meet
        const auto family_of = [&](std::uint32_t i) -> std::optional<Meets::Family> {
            switch (l->integer(tl::line::source, i)) {
            case 1:
                if (l->boolean(crane, i).value_or(false)) return std::nullopt;
                return Meets::Family::rail;
            case 2: return Meets::Family::big;
            case 3: {
                const std::string_view kind = l->string(tl::line::kind, i).value_or("");
                if (kind == "taxiway" || kind == "taxilane" || kind == "stopway") return Meets::Family::taxiway;
                return std::nullopt;
            }
            default: return std::nullopt;
            }
        };
        const auto level_of = [&](std::uint32_t i) {
            return Meets::level_of(false, l->decimal(tl::line::layer, i).value_or(0.0));
        };
        meets_.clear();
        for (std::uint32_t i = 0; i < l->count; ++i) {
            const std::optional<Meets::Family> family = family_of(i);
            if (!family) continue;
            const tl::RingView r = l->ring(tl::line::line, i);
            const auto drawn = group_of_key(static_cast<std::uint64_t>(l->integer(tl::line::ground_key, i)));
            if (r.size() < 2 || !drawn) continue;
            meet_points(r);
            meets_.add(*family, i, meet_points_);
        }
        for (std::uint32_t i = 0; i < l->count; ++i) {
            const std::uint8_t cell = cell_of(i);
            const tl::RingView r = l->ring(tl::line::line, i);
            if (r.size() < 2) continue;
            const auto key = static_cast<std::uint64_t>(l->integer(tl::line::ground_key, i));
            const std::optional<std::uint16_t> g = group_of_key(key);
            const auto order = static_cast<std::uint32_t>(tl::ground_key::order(key));
            key_ = {.element = element_of(*l, tl::line::id, tl::line::otype, tl::line::part, i)};
            centre_.clear();
            const std::uint32_t c0 = ring(r, false);
            const auto n = static_cast<std::uint32_t>(out_.points.size() - c0);
            centre_.assign(out_.points.begin() + c0, out_.points.end());
            switch (l->integer(tl::line::source, i)) {
            case 0: tram(cell, order, c0, n); break;
            case 1:
                if (g) rail(cell, *g, order, c0, n, l->boolean(crane, i).value_or(false), level_of(i));
                break;
            case 2:
                if (g) {
                    // draw_over's big roads: sorted by their layer, data order within one
                    key_.sort = orderable(l->decimal(tl::line::layer, i).value_or(0.0));
                    big(cell, *g, order, c0, n, l->string(tl::line::hw, i).value_or(""),
                        l->decimal(tl::line::layer, i).value_or(0.0), l->string(lanes_tag, i), l->string(width_tag, i),
                        level_of(i));
                }
                break;
            case 3:
                if (g) {
                    // draw_over's runways and taxiways: sorted by their kind (ORDER), data order within one
                    const std::string_view kind = l->string(tl::line::kind, i).value_or("");
                    const std::optional<int> rank = aero_order(kind);
                    if (!rank) break;
                    key_.sort = orderable(static_cast<double>(*rank));
                    aero(cell, *g, order, c0, n, kind, l->string(width_tag, i), l->string(ref_tag, i), level_of(i));
                }
                break;
            case 5:
                if (g) {
                    marine_of(cell, *g, order, c0, n, l->string(tl::line::kind, i).value_or(""),
                              l->boolean(closed, i).value_or(false));
                }
                break;
            case 6:
                if (g) park_edge(cell, *g, order, c0, n);
                break;
            default: break; // power lines, gantries, conveyors and a park's coaster tracks stand up (the region items)
            }
        }
        caps();
    }

    /// groundMarks' tram tracks: for off in (-0.72, 0.72), the side of ribbon(rl, 0.72) at 0.08, each its own path;
    /// the app's map's mitred (Bend::mitre: 1.44 m apart through a curve) where they lie apart from the renders'.
    void tram(std::uint8_t cell, std::uint32_t order, std::uint32_t c0, std::uint32_t n) {
        side_.clear();
        ribbon(points(c0, n), 0.72, side_);
        app_side_.clear();
        ribbon(points(c0, n), 0.72, app_side_, Bend::mitre);
        const bool apart = !alike(side_, app_side_);
        // the renders' rails: where the app's map draws its mitred ones, the twin's alone (for the parity cut)
        tram_rails(cell, order, n, side_, apart ? Shown::renders : Shown::both);
        if (apart) tram_rails(cell, order, n, app_side_, Shown::app);
    }

    /// A tram track's two rails, the sides of `side` (ribbon's n points a side), each its own path.
    void tram_rails(std::uint8_t cell, std::uint32_t order, std::uint32_t n, std::span<const P2> side, Shown shown) {
        const std::uint32_t left = put(side.first(n));
        std::vector<P2> right(side.begin() + n, side.end());
        std::ranges::reverse(right);
        const std::uint32_t right_first = put(right);
        for (const std::uint32_t first : {left, right_first}) {
            const std::uint32_t p = polyline(first, n, 0.08);
            out_.strokes.push_back({.kind = StrokeKind::tram,
                                    .group = group::marks + 1,
                                    .sub = 0,
                                    .cell = cell,
                                    .order = order,
                                    .first = p,
                                    .count = 1,
                                    .width = {.css = style_.trams_width},
                                    .paint = {.day = rgba(style_.trams.day), .night = rgba(style_.trams.night)},
                                    .key = key_,
                                    .shown = shown});
        }
    }

    /// draw_over's rail: the ballast (its ribbon; a crane rail's 0.5, tested and not drawn) and the two rails; the
    /// app's map's mitred (Bend::mitre) where they lie apart from the renders'; and the ballast's ways out of the nodes
    /// where it meets another rail's, at its level (`level`), for their caps (caps).
    void rail(std::uint8_t cell, std::uint16_t g, std::uint32_t order, std::uint32_t c0, std::uint32_t n, bool is_crane,
              std::int64_t level) {
        if (!is_crane) {
            ribbon_.clear();
            ribbon(points(c0, n), style_.ballast_half_width, ribbon_);
            app_ribbon_.clear();
            ribbon(points(c0, n), style_.ballast_half_width, app_ribbon_, Bend::mitre);
            const bool apart = !alike(ribbon_, app_ribbon_);
            // the renders' ballast: where the app's map draws its mitred one, the twin's alone (for the parity cut)
            ballast(cell, g, order, c0, n, ribbon_, apart ? Shown::renders : Shown::both);
            if (apart) ballast(cell, g, order, c0, n, app_ribbon_, Shown::app);
            meets_.meet(Meets::Family::rail, level, centre_, style_.ballast_half_width / 2,
                        static_cast<std::uint32_t>(out_.fills.size() - 1));
        }
        bool apart = false;
        for (const double off : {0.72, -0.72}) {
            side_.clear();
            offset_line(points(c0, n), off, side_);
            app_side_.clear();
            offset_line(points(c0, n), off, app_side_, Bend::mitre);
            apart = apart || !alike(side_, app_side_);
        }
        // the renders' rails: where the app's map draws its mitred ones, the twin's alone (for the parity cut)
        rail_lines(cell, g, order, c0, n, Bend::chord, apart ? Shown::renders : Shown::both);
        if (apart) rail_lines(cell, g, order, c0, n, Bend::mitre, Shown::app);
    }

    /// A rail's ballast over `pts` (appended to the tile's points), drawn by the maps `shown`.
    void ballast(std::uint8_t cell, std::uint16_t g, std::uint32_t order, std::uint32_t c0, std::uint32_t n,
                 std::span<const P2> pts, Shown shown) {
        const std::uint32_t first = put(pts);
        const Rgba ballast = rgba(style_.ballast);
        Fill& f = fill(FillKind::rail, g, order, cell, first, static_cast<std::uint32_t>(pts.size()), 0.04, 600, 0.3,
                       {.day = ballast, .night = darken(ballast, 0.2)});
        f.line = c0;
        f.line_count = n;
        f.shown = shown;
    }

    /// A rail's two rails: lineD(offset_line(+0.72)) + lineD(offset_line(-0.72)), one path, two polylines, drawn by
    /// the maps `shown`.
    void rail_lines(std::uint8_t cell, std::uint16_t g, std::uint32_t order, std::uint32_t c0, std::uint32_t n,
                    Bend bend, Shown shown) {
        const auto p0 = static_cast<std::uint32_t>(out_.polylines.size());
        for (const double off : {0.72, -0.72}) {
            side_.clear();
            offset_line(points(c0, n), off, side_, bend);
            polyline(put(side_), n, 0.08);
        }
        out_.strokes.push_back({.kind = StrokeKind::rail,
                                .group = g,
                                .sub = 1,
                                .cell = cell,
                                .order = order,
                                .first = p0,
                                .count = 2,
                                .width = {.css = style_.rails_width},
                                .paint = {.day = rgba(style_.rails.day), .night = rgba(style_.rails.night)},
                                .line = c0,
                                .line_count = n,
                                .key = key_,
                                .shown = shown});
    }

    /// draw_over's big road: its asphalt, its edge lines and its lane lines; the lines' app's map's copies mitred
    /// (Bend::mitre) where they lie apart from the renders'; and the asphalt's ways out of the nodes where it meets
    /// another big road, at its level (`level`), for their caps (caps).
    void big(std::uint8_t cell, std::uint16_t g, std::uint32_t order, std::uint32_t c0, std::uint32_t n,
             std::string_view hw, double layer, std::optional<std::string_view> lanes_tag,
             std::optional<std::string_view> width_tag, std::int64_t level) {
        const bool motorway = hw == "motorway";
        // its lanes and width as drawn, as stage P pads its box by (a number that cannot be read, or that no road has,
        // is not mapped: the default, loadfail's rule)
        const auto [lanes, w] = big_road_size(hw, lanes_tag, width_tag);
        const double y = 0.06 + (pm::max(0.0, layer) * 0.5);
        ribbon_.clear();
        ribbon(points(c0, n), w / 2, ribbon_);
        const std::uint32_t first = put(ribbon_);
        const auto asphalt = static_cast<std::uint32_t>(out_.fills.size());
        Fill& f = fill(FillKind::big, g, order, cell, first, static_cast<std::uint32_t>(ribbon_.size()), y, 600, 0.3,
                       {.day = rgba(style_.asphalt.day), .night = rgba(style_.asphalt.night)});
        f.line = c0;
        f.line_count = n;
        meets_.meet(Meets::Family::big, level, centre_, w / 2, asphalt);
        const Width sw{.css = 0, .metres = style_.road_lines_width, .at = out_.points[c0 + (n / 2)]};
        const Paint line_paint{.day = rgba(style_.road_lines.day), .night = rgba(style_.road_lines.night)};
        // the edge lines: lineD(offset(w / 2 - 0.5)) + lineD(offset(-(w / 2 - 0.5))), at y + 0.01
        const std::array<double, 2> edges{(w / 2) - 0.5, -((w / 2) - 0.5)};
        bool apart = false;
        for (const double off : edges) {
            side_.clear();
            offset_line(points(c0, n), off, side_);
            app_side_.clear();
            offset_line(points(c0, n), off, app_side_, Bend::mitre);
            apart = apart || !alike(side_, app_side_);
        }
        for (const Bend bend : {Bend::chord, Bend::mitre}) {
            if (bend == Bend::mitre && !apart) break;
            const auto e0 = static_cast<std::uint32_t>(out_.polylines.size());
            for (const double off : edges) {
                side_.clear();
                offset_line(points(c0, n), off, side_, bend);
                polyline(put(side_), n, y + 0.01);
            }
            // the renders' edge lines: where the app's map draws its mitred ones, the twin's alone (for the parity cut)
            const Shown shown = !apart ? Shown::both : bend == Bend::chord ? Shown::renders : Shown::app;
            out_.strokes.push_back({.kind = StrokeKind::edges,
                                    .group = g,
                                    .sub = 1,
                                    .cell = cell,
                                    .order = order,
                                    .first = e0,
                                    .count = 2,
                                    .width = sw,
                                    .paint = line_paint,
                                    .fill = asphalt,
                                    .line = c0,
                                    .line_count = n,
                                    .key = key_,
                                    .shown = shown});
        }
        if (lanes <= 1) return;
        // the lane lines: dashes (the style's, 3 on and 9 off) along offset(x0 + lw · i) for i in 1 to lanes - 1
        const double lw = (w - (motorway ? 3.0 : 1.0)) / static_cast<double>(lanes);
        const double x0 = -(w / 2) + (motorway ? 2.0 : 0.5);
        bool lanes_apart = false;
        for (std::int64_t k = 1; k < lanes && !lanes_apart; ++k) {
            side_.clear();
            offset_line(points(c0, n), x0 + (lw * static_cast<double>(k)), side_);
            app_side_.clear();
            offset_line(points(c0, n), x0 + (lw * static_cast<double>(k)), app_side_, Bend::mitre);
            lanes_apart = !alike(side_, app_side_);
        }
        // their dashes counted first, the renders' alone as before the app's map's copies: past the tile's bound the
        // road has no lane lines (dashes_take). The app's map's mitred copy is made only where its dashes fit in the
        // room the tile has left beside them (app_dashes_take); where not, the app's map draws the renders' lines
        const std::uint64_t room = dashes_room();
        std::uint64_t turns = 0;
        for (std::int64_t k = 1; k < lanes && turns <= room; ++k) {
            side_.clear();
            offset_line(points(c0, n), x0 + (lw * static_cast<double>(k)), side_);
            turns += dash_turns(side_, style_.lane_dash[0], style_.lane_dash[1], room - turns);
        }
        if (!dashes_take(turns)) return;
        if (lanes_apart) {
            const std::uint64_t app_room = app_dashes_room();
            std::uint64_t app_turns = 0;
            for (std::int64_t k = 1; k < lanes && app_turns <= app_room; ++k) {
                side_.clear();
                offset_line(points(c0, n), x0 + (lw * static_cast<double>(k)), side_, Bend::mitre);
                app_turns += dash_turns(side_, style_.lane_dash[0], style_.lane_dash[1], app_room - app_turns);
            }
            lanes_apart = app_dashes_take(app_turns);
        }
        for (const Bend bend : {Bend::chord, Bend::mitre}) {
            if (bend == Bend::mitre && !lanes_apart) break;
            const auto d0 = static_cast<std::uint32_t>(out_.polylines.size());
            for (std::int64_t k = 1; k < lanes; ++k) {
                side_.clear();
                offset_line(points(c0, n), x0 + (lw * static_cast<double>(k)), side_, bend);
                dashes_.clear();
                dashes(side_, style_.lane_dash[0], style_.lane_dash[1], dashes_);
                for (const Dash& d : dashes_) {
                    const std::array<P2, 2> ab{d.a, d.b};
                    polyline(put(ab), 2, y + 0.01);
                }
            }
            // the renders' lane lines: where the app's map draws its mitred ones, the twin's alone (for the parity cut)
            const Shown shown = !lanes_apart ? Shown::both : bend == Bend::chord ? Shown::renders : Shown::app;
            out_.strokes.push_back({.kind = StrokeKind::lanes,
                                    .group = g,
                                    .sub = 2,
                                    .cell = cell,
                                    .order = order,
                                    .first = d0,
                                    .count = static_cast<std::uint32_t>(out_.polylines.size()) - d0,
                                    .width = sw,
                                    .paint = line_paint,
                                    .fill = asphalt,
                                    .line = c0,
                                    .line_count = n,
                                    .key = key_,
                                    .shown = shown});
        }
    }

    /// draw_over's runways and taxiways: a runway's pavement, centre line and threshold bars (its designators are the
    /// frame's: passes/Ground.cpp), a taxiway's (a taxilane's, a stopway's) pavement and its line, a stand's lead-in
    /// line. The line's points are centre_.
    void aero(std::uint8_t cell, std::uint16_t g, std::uint32_t order, std::uint32_t c0, std::uint32_t n,
              std::string_view kind, std::optional<std::string_view> width_tag, std::optional<std::string_view> ref,
              std::int64_t level) {
        if (kind == "runway") {
            runway(cell, g, order, c0, n, tag_number(width_tag, 45.0), ref);
            return;
        }
        if (kind == "taxiway" || kind == "taxilane" || kind == "stopway") {
            const double w = tag_number(width_tag, kind == "taxiway" ? 23.0 : 15.0);
            ribbon_.clear();
            ribbon(centre_, w / 2, ribbon_);
            const std::uint32_t first = put(ribbon_);
            Fill& f = fill(FillKind::taxiway, g, order, cell, first, static_cast<std::uint32_t>(ribbon_.size()), 0.065,
                           600, 0.3, paint_of(style_.taxiway_pavement));
            f.line = c0;
            f.line_count = n;
            // its ways out of the nodes where it meets another taxiway, at its level, for their caps (caps)
            meets_.meet(Meets::Family::taxiway, level, centre_, w / 2,
                        static_cast<std::uint32_t>(out_.fills.size() - 1));
            // its line, whether or not its pavement is drawn
            aero_line(StrokeKind::taxi, cell, g, order, aero_sub::centre, c0, n, style_.taxiway_lines_width,
                      centre_[n / 2]);
            return;
        }
        // a stand's lead-in line, px at its first point
        aero_line(StrokeKind::lead_in, cell, g, order, aero_sub::pavement, c0, n, style_.lead_in_width, centre_[0]);
    }

    /// A taxiway's line or a stand's lead-in: line_d(pts, 0.08), px(cam, metres, at), in the taxiways' lines' colour.
    void aero_line(StrokeKind kind, std::uint8_t cell, std::uint16_t g, std::uint32_t order, std::uint8_t sub,
                   std::uint32_t c0, std::uint32_t n, double metres, P2 at) {
        const std::uint32_t p = polyline(c0, n, 0.08);
        out_.strokes.push_back({.kind = kind,
                                .group = g,
                                .sub = sub,
                                .cell = cell,
                                .order = order,
                                .first = p,
                                .count = 1,
                                .width = {.css = 0, .metres = metres, .at = at},
                                .paint = paint_of(style_.taxiway_lines),
                                .line = c0,
                                .line_count = n,
                                .key = key_});
    }

    /// draw_over's runway (`if not d: continue`: what follows its pavement is drawn only with it): its pavement, the
    /// dashes of its centre line, and runway_ends' threshold bars at each end, eight on each side of the centre line,
    /// 1.8 m wide, from 6 to 36 m in, each its own fill (an end's drawn bars are one path).
    void runway(std::uint8_t cell, std::uint16_t g, std::uint32_t order, std::uint32_t c0, std::uint32_t n, double w,
                std::optional<std::string_view> ref) {
        ribbon_.clear();
        ribbon(centre_, w / 2, ribbon_);
        const std::uint32_t first = put(ribbon_);
        const auto pavement = static_cast<std::uint32_t>(out_.fills.size());
        Fill& f = fill(FillKind::runway, g, order, cell, first, static_cast<std::uint32_t>(ribbon_.size()), 0.07, 600,
                       0.3, paint_of(style_.runway_pavement));
        f.line = c0;
        f.line_count = n;
        const Paint marks = paint_of(style_.runway_marks);
        // dashes(cam, pts, 0.09, 30, 20), px(0.9) at the middle point: one path
        const auto d0 = static_cast<std::uint32_t>(out_.polylines.size());
        dashes_.clear();
        // its dashes counted first: past the tile's bound the runway has no centre line (dashes_take)
        const double on = style_.runway_centre_dash[0];
        const double off = style_.runway_centre_dash[1];
        const bool centre_line = dashes_take(dash_turns(centre_, on, off, dashes_room()));
        if (centre_line) dashes(centre_, on, off, dashes_);
        for (const Dash& d : dashes_) {
            const std::array<P2, 2> ab{d.a, d.b};
            polyline(put(ab), 2, 0.09);
        }
        if (centre_line) {
            out_.strokes.push_back({.kind = StrokeKind::centre,
                                    .group = g,
                                    .sub = aero_sub::centre,
                                    .cell = cell,
                                    .order = order,
                                    .first = d0,
                                    .count = static_cast<std::uint32_t>(out_.polylines.size()) - d0,
                                    .width = {.css = 0, .metres = style_.runway_centre_width, .at = centre_[n / 2]},
                                    .paint = marks,
                                    .fill = pavement,
                                    .line = c0,
                                    .line_count = n,
                                    .key = key_});
        }
        constexpr int nb = 8;
        constexpr double bw = 1.8;
        const double span = w - 6;
        for (std::uint8_t end = 0; end < 2; ++end) {
            const P2 p0 = end == 0 ? centre_[0] : centre_[n - 1];
            const P2 p1 = end == 0 ? centre_[1] : centre_[n - 2];
            const double dx = p1.x - p0.x;
            const double dz = p1.z - p0.z;
            double length = pm::hypot(dx, dz);
            if (length == 0.0) length = 1.0;
            const double ux = dx / length;
            const double uz = dz / length;
            const double nx = -uz;
            const double nz = ux;
            auto at = [&](double along, double across) {
                return P2{.x = (p0.x + (ux * along)) + (nx * across), .z = (p0.z + (uz * along)) + (nz * across)};
            };
            for (int i = 0; i < nb; ++i) {
                for (const double sgn : {-1.0, 1.0}) {
                    const double o = sgn * (3 + ((static_cast<double>(i) * ((span / 2) - 3)) / nb));
                    const std::array<P2, 4> q{at(6, o - (bw / 2)), at(36, o - (bw / 2)), at(36, o + (bw / 2)),
                                              at(6, o + (bw / 2))};
                    Fill& b = fill(FillKind::bars, g, order, cell, put(q), 4, 0.09, 200, 0.3, marks);
                    b.sub = static_cast<std::uint8_t>(aero_sub::bars + (2 * end));
                    b.with = pavement;
                }
            }
        }
        out_.runways.push_back({.pavement = pavement, .ref = std::string(ref.value_or("")), .marks = marks});
    }

    /// draw_over's national park's edge: line_d(ring, 0.15), 2.2 wide, dashed 7 on 5 off, the path at .85; drawn
    /// whatever the radius (its loop has no near()).
    void park_edge(std::uint8_t cell, std::uint16_t g, std::uint32_t order, std::uint32_t c0, std::uint32_t n) {
        Paint paint = paint_of(style_.park_edges);
        paint.day.a = paint.night.a = static_cast<std::uint8_t>(std::lround(style_.park_edges_opacity * 255.0));
        out_.strokes.push_back({.kind = StrokeKind::park,
                                .group = g,
                                .sub = 0,
                                .cell = cell,
                                .order = order,
                                .first = polyline(c0, n, 0.15),
                                .count = 1,
                                .width = {.css = style_.park_edges_width},
                                .paint = paint,
                                .opacity = style_.park_edges_opacity,
                                .dash = style_.park_edges_dash,
                                .key = key_});
    }

    /// draw_over's marine works: a closed way as it is, else its ribbon, at 0.3; an open way's app's map's ribbon
    /// mitred (Bend::mitre) where it lies apart from the renders'.
    void marine_of(std::uint8_t cell, std::uint16_t g, std::uint32_t order, std::uint32_t c0, std::uint32_t n,
                   std::string_view kind, bool is_closed) {
        const tl::MarineStyle* m = style_.marine_of(kind);
        if (m == nullptr) return;
        std::uint32_t first = c0;
        std::uint32_t count = n;
        bool apart = false;
        if (!is_closed) {
            ribbon_.clear();
            ribbon(points(c0, n), m->width / 2, ribbon_);
            app_ribbon_.clear();
            ribbon(points(c0, n), m->width / 2, app_ribbon_, Bend::mitre);
            apart = !alike(ribbon_, app_ribbon_);
            first = put(ribbon_);
            count = static_cast<std::uint32_t>(ribbon_.size());
        }
        const Rgba c = rgba(m->colour);
        const Paint paint{.day = c, .night = darken(c, 0.2)};
        Fill& f = fill(FillKind::marine, g, order, cell, first, count, 0.3, 600, 0.3, paint);
        f.line = c0;
        f.line_count = n;
        if (!apart) return;
        // the renders' ribbon: where the app's map draws its mitred one, the twin's alone (for the parity cut)
        f.shown = Shown::renders;
        Fill& a = fill(FillKind::marine, g, order, cell, put(app_ribbon_), count, 0.3, 600, 0.3, paint);
        a.line = c0;
        a.line_count = n;
        a.shown = Shown::app;
    }

    // ---- the water's pieces
    void water() {
        const tl::Layer* l = tile_.layer(tl::LayerId::water);
        if (l == nullptr) return;
        CellOf cell_of(*l);
        for (std::uint32_t i = 0; i < l->count; ++i) {
            const std::uint8_t cell = cell_of(i);
            const tl::RingView r = l->ring(tl::water::ring, i);
            if (r.size() < 3) continue;
            const bool hole = l->boolean(tl::water::hole, i).value_or(false);
            const std::uint32_t first = ring(r, false);
            const auto count = static_cast<std::uint32_t>(out_.points.size() - first);
            orient_water(std::span<P2>(out_.points).subspan(first, count), hole);
            Fill& f = fill(FillKind::water, group::water, 0, cell, first, count, 0.0, 900, 0.2,
                           {.day = theme_colour(ThemeColour::water), .night = theme_colour(ThemeColour::water)});
            f.ring = static_cast<std::uint32_t>(l->integer(tl::water::index, i));
            f.hole = hole;
            f.level = l->decimal(tl::water::level, i).value_or(style_.water_y);
        }
    }

    // ---- the quay layer: water_edges' edges that carry a wall, as the sun's make_tile reads them
    void quays() {
        const tl::Layer* l = tile_.layer(tl::LayerId::quay);
        if (l == nullptr) return;
        const tl::Frame& f = head_.frame;
        for (std::uint32_t i = 0; i < l->count; ++i) {
            QuayEdge& q = out_.quays.emplace_back();
            q.index = static_cast<std::uint32_t>(l->integer(tl::quay::index, i));
            const tl::RingView e = l->ring(tl::quay::edge, i);
            if (e.size() < 2) continue;
            q.a = {.x = f.x(e.lon[0]), .z = f.z(e.lat[0])};
            q.b = {.x = f.x(e.lon[1]), .z = f.z(e.lat[1])};
            const double ex = q.b.x - q.a.x;
            const double ez = q.b.z - q.a.z;
            const double lg = pm::hypot(ex, ez);
            q.nx = ez / lg;
            q.nz = -ex / lg;
            if (l->boolean(tl::quay::flip, i).value_or(false)) {
                q.nx = -q.nx;
                q.nz = -q.nz;
            }
            q.wy = l->decimal(tl::quay::level, i).value_or(style_.water_y);
            q.drawn = true;
        }
        out_.quay_colour = style_.quay_colour;
        out_.quay_coping = style_.quay_coping;
        out_.quay_waterline = style_.quay_waterline;
        out_.quay_course = style_.quay_course;
        out_.tone = style_.tone;
    }

    /// The night's light (amsterdam.py's reflections and render's night light): the street lamps; each lit road's
    /// points as the streaks' loop walks each of its segments (from k = 4 m while k is short of the segment's length,
    /// then 13 m and (k · 7.3) mod 6 more), and its centreline whole with its width, which the glow strokes.
    void streaks() {
        const tl::Frame& f = head_.frame;
        if (const tl::Layer* l = tile_.layer(tl::LayerId::thing)) {
            for (std::uint32_t i = 0; i < l->count; ++i) {
                const std::optional<std::string_view> hw = l->string(tl::thing::tag_highway, i);
                if (!hw || *hw != "street_lamp") continue;
                const tl::GridPoint p = l->point(tl::thing::pos, i);
                out_.lamps.push_back({.index = static_cast<std::uint32_t>(l->integer(tl::thing::index, i)),
                                      .at = {.x = f.x(p.lon), .z = f.z(p.lat)}});
            }
            // S['pois'] with opening hours (geometry/Shopfronts.cpp's places), each distinct opening_hours once
            std::unordered_map<std::string_view, std::uint32_t> hours_at;
            for (std::uint32_t i = 0; i < l->count; ++i) {
                if (!l->boolean(tl::thing::poi, i).value_or(false)) continue;
                const std::optional<std::string_view> oh = l->string(tl::thing::tag_opening_hours, i);
                if (!oh || oh->empty()) continue;
                const auto [at, made] = hours_at.try_emplace(*oh, static_cast<std::uint32_t>(out_.open_hours.size()));
                if (made) out_.open_hours.emplace_back(*oh);
                const tl::GridPoint p = l->point(tl::thing::pos, i);
                out_.open_spots.push_back({.at = {.x = f.x(p.lon), .z = f.z(p.lat)}, .hours = at->second});
            }
        }
        const tl::Layer* l = tile_.layer(tl::LayerId::road);
        if (l == nullptr) return;
        const std::uint8_t lit = l->schema->slot("tag:lit");
        for (std::uint32_t i = 0; i < l->count; ++i) {
            const std::optional<std::string_view> on = l->string(lit, i);
            if (!on || *on != "yes") continue;
            const tl::RingView r = l->ring(tl::road::line, i);
            if (r.size() < 2) continue;
            LitRoad road{.index = static_cast<std::uint32_t>(l->integer(tl::road::index, i)),
                         .first = static_cast<std::uint32_t>(out_.lit_points.size()),
                         .count = 0,
                         .line = static_cast<std::uint32_t>(out_.lit_lines.size()),
                         .line_count = static_cast<std::uint32_t>(r.size()),
                         .w = l->decimal(tl::road::w, i).value_or(0.0)};
            for (std::size_t k = 0; k < r.size(); ++k) out_.lit_lines.push_back({f.x(r.lon[k]), f.z(r.lat[k])});
            // its streaks' points counted first: past the tile's bound it has none, nor has any lit road after it (its
            // centreline stays, which the glow strokes)
            const auto step = [](double d) { return d + (13.0 + pm::mod(d * 7.3, 6.0)); }; // d += 13 + mod(d * 7.3, 6)
            const std::uint64_t room = lit_full_ ? 0 : most_tile_lit_points - lit_points_;
            std::uint64_t points_here = 0;
            for (std::size_t k = 0; k + 1 < r.size() && points_here <= room; ++k) {
                const double lg = pm::dist(std::array<double, 2>{f.x(r.lon[k]), f.z(r.lat[k])},
                                           std::array<double, 2>{f.x(r.lon[k + 1]), f.z(r.lat[k + 1])});
                points_here += turns_upto(4.0, lg, 19.0, room - points_here, step);
            }
            if (lit_full_ || points_here > room) {
                lit_full_ = true;
                ++out_.cut.streaks;
                out_.lit_roads.push_back(road);
                continue;
            }
            lit_points_ += points_here;
            for (std::size_t k = 0; k + 1 < r.size(); ++k) {
                const std::array<double, 2> a{f.x(r.lon[k]), f.z(r.lat[k])};
                const std::array<double, 2> b{f.x(r.lon[k + 1]), f.z(r.lat[k + 1])};
                const double lg = pm::dist(a, b);
                double d = 4.0;
                while (d < lg) {
                    out_.lit_points.push_back(
                        {.x = a[0] + (((b[0] - a[0]) * d) / lg), .z = a[1] + (((b[1] - a[1]) * d) / lg)});
                    d = step(d);
                }
            }
            road.count = static_cast<std::uint32_t>(out_.lit_points.size()) - road.first;
            out_.lit_roads.push_back(road);
        }
    }

    const tl::Tile& tile_;
    const tl::RenderHead& head_;
    const tl::Style& style_;
    std::uint8_t level_;
    GroundTile& out_;
    OrderKey key_;                 ///< the feature being built's: each of its fills and strokes takes it
    std::vector<V2> area_scratch_; ///< a land ring in V2, for its area as the loader's sort takes it
    std::vector<std::uint32_t> kept_;
    std::vector<P2> centre_;
    std::vector<P2> ribbon_;
    std::vector<P2> side_;
    std::vector<Dash> dashes_;
    // the app's map's: a line's mitred copy (Shown::app), a way's cap, the points its family's lines meet at
    std::vector<P2> app_ribbon_;
    std::vector<P2> app_side_;
    std::vector<P2> cap_;
    std::vector<std::pair<double, std::size_t>> angles_;
    std::vector<P2> meet_points_;
    Meets meets_;
    // the things made a step at a time so far, and whether a feature's passed the tile's bound (then later ones make
    // none): most_tile_sett_lines, most_tile_dashes, most_tile_lit_points
    std::uint64_t sett_lines_ = 0;
    bool setts_full_ = false;
    std::uint64_t dashes_made_ = 0;
    bool dashes_full_ = false;
    // the app's map's mitred copies of lane lines: their dashes, and whether a copy's passed the room left for them
    std::uint64_t app_dashes_made_ = 0;
    bool app_dashes_full_ = false;
    std::uint64_t lit_points_ = 0;
    bool lit_full_ = false;

    /// The dashes the tile still takes: none once a feature's passed most_tile_dashes.
    [[nodiscard]] std::uint64_t dashes_room() const noexcept {
        return dashes_full_ ? 0 : most_tile_dashes - dashes_made_;
    }
    /// A feature's `turns` dashes taken from the tile's room where they fit; where not, the feature's are left out, and
    /// every later feature's (false).
    bool dashes_take(std::uint64_t turns) noexcept {
        if (dashes_full_ || turns > most_tile_dashes - dashes_made_) {
            dashes_full_ = true;
            ++out_.cut.dashed;
            return false;
        }
        dashes_made_ += turns;
        return true;
    }
    /// The dashes the app's map's mitred copies of lane lines still take: what most_tile_dashes leaves beside the
    /// renders' and the copies made so far, none once a copy's passed it. The renders' are judged without them
    /// (dashes_take), so a copy costs no later feature its lines, and a tile holds at most twice most_tile_dashes.
    [[nodiscard]] std::uint64_t app_dashes_room() const noexcept {
        const std::uint64_t made = dashes_made_ + app_dashes_made_;
        return (app_dashes_full_ || made >= most_tile_dashes) ? 0 : most_tile_dashes - made;
    }
    /// A copy's `turns` dashes taken from that room where they fit; where not, that copy and every later one are not
    /// made, and the app's map draws the renders' lines there (false). Nothing is left out: GroundCut counts no copy.
    bool app_dashes_take(std::uint64_t turns) noexcept {
        if (app_dashes_full_ || turns > app_dashes_room()) {
            app_dashes_full_ = true;
            return false;
        }
        app_dashes_made_ += turns;
        return true;
    }
};

} // namespace

std::optional<std::uint16_t> group_of_key(std::uint64_t key) noexcept {
    const std::uint32_t stage = tl::ground_key::stage(key);
    const std::uint32_t cls = tl::ground_key::klass(key);
    switch (stage) {
    case tl::ground_key::water: return group::water;
    case tl::ground_key::area: return group::area;
    case tl::ground_key::road: return cls < 16 ? std::optional<std::uint16_t>(group::road + cls) : std::nullopt;
    case tl::ground_key::over: return cls < 8 ? std::optional<std::uint16_t>(group::over + cls) : std::nullopt;
    case tl::ground_key::marks: return cls < 8 ? std::optional<std::uint16_t>(group::marks + cls) : std::nullopt;
    default: return std::nullopt; // land: its kind's group
    }
}

Rgba darken(Rgba c, double k) noexcept {
    // tohex: '#%02x' of max(0, min(255, int(round(v)))) for v in mulc(hx(c), k)
    auto ch = [k](std::uint8_t v) {
        const std::int64_t r = pm::round(static_cast<double>(v) * k);
        return static_cast<std::uint8_t>(std::clamp<std::int64_t>(r, 0, 255));
    };
    return {.r = ch(c.r), .g = ch(c.g), .b = ch(c.b), .a = c.a};
}

std::size_t GroundTile::bytes() const noexcept {
    return sizeof(GroundTile) + (points.capacity() * sizeof(P2)) + (fills.capacity() * sizeof(Fill)) +
           (strokes.capacity() * sizeof(Stroke)) + (polylines.capacity() * sizeof(Polyline)) +
           (polyline_words.capacity() * sizeof(std::uint32_t)) + (reaches.capacity() * sizeof(std::uint32_t)) +
           (shadows.capacity() * sizeof(Shadow)) + (shadow_points.capacity() * sizeof(P2)) + casters_bytes +
           (runways.capacity() * sizeof(RunwayRef)) + (quays.capacity() * sizeof(QuayEdge)) +
           (tracks.capacity() * sizeof(ShadowTrack)) + (heights.capacity() * sizeof(double)) +
           (woods.capacity() * sizeof(ShadowTree)) + (lamps.capacity() * sizeof(Lamp)) +
           (open_spots.capacity() * sizeof(OpenSpot)) + (open_hours.capacity() * sizeof(std::string)) +
           (lit_roads.capacity() * sizeof(LitRoad)) + (lit_points.capacity() * sizeof(P2)) +
           (lit_lines.capacity() * sizeof(P2)) + (mirror_heads.capacity() * sizeof(MirrorHead)) +
           (mirror_walls.capacity() * sizeof(MirrorWall)) + (thin_chunks.capacity() * sizeof(ThinChunk));
}

void build_shadows(const sun::TileCasters& casters, GroundTile& out) {
    const sun::TileSolids& s = casters.solids;
    // a shadow's corners are 16 bits on the GPU, and its place in the tile 16 more
    constexpr std::size_t most = 0xFFFF;
    std::vector<P2> ring;
    std::vector<double> hx;
    std::vector<double> hz;
    for (std::uint32_t i = 0; i < s.size(); ++i) {
        const std::span<const double> xs = s.xs(i);
        const std::span<const double> zs = s.zs(i);
        if (xs.empty() || xs.size() + 2 > most || out.shadows.size() >= most) continue;
        ring.clear();
        for (std::size_t k = 0; k < xs.size(); ++k) ring.push_back({xs[k], zs[k]});
        Shadow sh{.h = s.h[i], .y = 0.1, .at = centroid(ring), .owner = i};
        sh.first = static_cast<std::uint32_t>(out.shadow_points.size());
        if (s.min[i] > 0) {
            // a raised part: its top's outline moved (`if bot > 0`), as the ring is
            if (ring.size() < 3) continue;
            sh.move = ShadowMove::moved;
            out.shadow_points.insert(out.shadow_points.end(), ring.begin(), ring.end());
        } else {
            // a prism: the hull of its footprint, swept on the GPU (hull2 of the footprint and its moved copy is the
            // footprint's hull swept along the offset)
            hx.clear();
            hz.clear();
            sun::hull2(xs, zs, hx, hz);
            if (hx.size() < 2) continue;
            sh.move = ShadowMove::sweep;
            std::vector<P2> hull;
            hull.reserve(hx.size());
            for (std::size_t k = 0; k < hx.size(); ++k) hull.push_back({.x = hx[k], .z = hz[k]});
            if (signed_area(hull) < 0) std::ranges::reverse(hull);
            out.shadow_points.insert(out.shadow_points.end(), hull.begin(), hull.end());
        }
        sh.count = static_cast<std::uint32_t>(out.shadow_points.size()) - sh.first;
        out.shadows.push_back(sh);
    }
    // the trees: their crown's 16-gon around the trunk, moved by the shadow of 0.7 of their height
    const sun::TileTrees& t = casters.trees;
    for (std::uint32_t i = 0; i < t.x.size() && out.shadows.size() < most; ++i) {
        const double r = t.crown[i] / 2;
        Shadow sh{.move = ShadowMove::moved,
                  .tree = true,
                  .first = static_cast<std::uint32_t>(out.shadow_points.size()),
                  .count = 16,
                  .h = t.h[i] * 0.7,
                  .y = t.gy[i] + 0.1,
                  .at = {.x = t.x[i], .z = t.z[i]},
                  .owner = i};
        for (int k = 0; k < 16; ++k) {
            const double a = (k * pm::pi) / 8;
            out.shadow_points.push_back({t.x[i] + (r * pm::cos(a)), t.z[i] + (r * pm::sin(a))});
        }
        out.shadows.push_back(sh);
    }
}

namespace {

/// Whether a fill's ring is a ribbon (city.py's ribbon: the left side, then the right side reversed), drawn as quads.
[[nodiscard]] bool is_ribbon(const Fill& f) noexcept {
    return f.kind == FillKind::road || f.kind == FillKind::rail || f.kind == FillKind::big ||
           f.kind == FillKind::runway || f.kind == FillKind::taxiway ||
           (f.kind == FillKind::marine && f.line != f.first);
}

/// The fills' draw order on the GPU, top first within a draw: draw_over's, then the roads, then the areas (above the
/// water), the land (below); in each, the later painter group, order and sub first.
[[nodiscard]] bool top_first(const Fill& a, const Fill& b) noexcept {
    if (a.group != b.group) return a.group > b.group;
    if (a.order != b.order) return a.order > b.order;
    return a.sub > b.sub;
}

[[nodiscard]] std::uint32_t bits(float v) noexcept { return std::bit_cast<std::uint32_t>(v); }

/// Which of a fill's vertices the app's map's shader mitres (vertex_mitre), by their place in it, into `out`: in a
/// ribbon the app's map draws as wide as its way (wide_group) and draws at all (not the renders' alone), each vertex
/// whose bend's mitre moves it from its chord place (wide_point's) more than half a pixel at the nearest view
/// (GroundTile::half_pixel). The mitre is mitre.slangh's own, run as fill_of runs it, on the points as the GPU reads
/// them (f32 from the tile's origin) and at the width as mapped: the nearest view's, where a pixel is the least ground
/// (least_point and soft_point widen a street only far off, where a pixel is wider).
void mitred_vertices(const GroundTile& g, const Fill& fill, std::vector<std::uint8_t>& out) {
    namespace sh = mitre_shader;
    out.assign(fill.count, 0);
    if (fill.shown == Shown::renders || !wide_group(fill.group, fill.sub) || !is_ribbon(fill) || fill.count < 6) return;
    const auto at = [&](std::uint32_t k) {
        const P2& p = g.points[fill.first + k];
        const sh::float2 q = {static_cast<float>(p.x - g.origin.x), static_cast<float>(p.z - g.origin.z)};
        return q;
    };
    // the fill's vertices from 0: a vertex and its mirror sum to s
    const std::uint32_t s = fill.count - 1;
    const auto centre = [&](std::uint32_t vl) { return 0.5F * (at(vl) + at(s - vl)); };
    for (std::uint32_t v = 0; v < fill.count; ++v) {
        const sh::float2 q = at(v);
        const sh::float2 m = at(s - v);
        const sh::float2 mid = 0.5F * (q + m);
        const sh::float2 w = (2.0F * q) - (0.5F * (q + m));
        const float reach = sh::length(w - mid);
        const std::uint32_t vl = sh::place_of_vertex(v, s);
        const sh::uint2 beside = sh::places_beside(vl, s, vl == 0);
        const sh::Mitre mitre = sh::mitre_of(centre(beside.x), mid, centre(beside.y), 2 * v < s ? 1.0F : -1.0F, reach);
        if (!(mitre.scale > 0.0F)) continue;
        const sh::float2 to = mid + (mitre.along * reach);
        if (static_cast<double>(sh::length(to - w)) > g.half_pixel) out[v] = 1;
    }
}

} // namespace

double nearest_half_pixel(double lat) noexcept {
    // Web Mercator's ground a dp at zoom 0 at the equator (256 dp tiles), at zoom 20.5 (2^20 sqrt 2 times less)
    constexpr double equator = 2 * std::numbers::pi * 6'378'137.0 / 256;
    const double dp = equator * pm::cos(lat * std::numbers::pi / 180) / (std::sqrt(2.0) * 1'048'576.0);
    // 4 px a dp, the near edge of a view pitched 72° half its target's ground a pixel, and half a pixel
    return dp / 4 / 2 / 2;
}

GroundGpu pack(const GroundTile& g) {
    GroundGpu out;
    // the vertices: every fill's ring, fill by fill
    std::vector<std::uint32_t> base(g.fills.size());
    std::uint32_t n = 0;
    for (std::size_t f = 0; f < g.fills.size(); ++f) {
        base[f] = n;
        n += g.fills[f].count;
    }
    auto& w = out.ground;
    out.vertices = {.first = 0, .count = n};
    w.reserve(std::size_t{n} * 3);
    std::vector<std::uint8_t> mitred;
    for (std::size_t f = 0; f < g.fills.size(); ++f) {
        const Fill& fill = g.fills[f];
        ATLAS_ASSERT(f <= vertex_fill);
        mitred_vertices(g, fill, mitred);
        for (std::uint32_t k = 0; k < fill.count; ++k) {
            const P2& p = g.points[fill.first + k];
            w.push_back(bits(static_cast<float>(p.x - g.origin.x)));
            w.push_back(bits(static_cast<float>(p.z - g.origin.z)));
            // its first vertex marked, the end the app's map's shader keeps a vertex's neighbours from (vertex_first),
            // and a vertex its mitre moves (vertex_mitre), the only ones whose neighbours it reads
            w.push_back(static_cast<std::uint32_t>(f) | (k == 0 ? vertex_first : 0U) |
                        (mitred[k] != 0 ? vertex_mitre : 0U));
        }
    }
    // the triangles, by draw
    std::vector<std::uint32_t> order(g.fills.size());
    for (std::uint32_t f = 0; f < order.size(); ++f) order[f] = f;
    std::ranges::stable_sort(order,
                             [&](std::uint32_t a, std::uint32_t b) { return top_first(g.fills[a], g.fills[b]); });
    std::vector<std::array<double, 2>> ring;
    std::vector<std::vector<std::array<double, 2>>> polygon(1);
    auto triangles = [&](std::uint32_t f, std::vector<std::uint32_t>& into) {
        const Fill& fill = g.fills[f];
        const std::uint32_t v0 = base[f];
        if (fill.count < 3) return;
        if (is_ribbon(fill)) {
            // quads between the two sides: (L_i, L_i+1, R_i+1), (L_i, R_i+1, R_i); of a way's cap (the only ribbon
            // drawn with another fill) the first alone, the second lying over its way (Builder::cap)
            const bool cap = fill.with.has_value();
            const std::uint32_t m = fill.count / 2;
            for (std::uint32_t i = 0; i + 1 < m; ++i) {
                const std::uint32_t li = v0 + i;
                const std::uint32_t lj = v0 + i + 1;
                const std::uint32_t rj = v0 + (2 * m) - 2 - i;
                const std::uint32_t ri = v0 + (2 * m) - 1 - i;
                into.insert(into.end(), {li, lj, rj});
                if (!cap) into.insert(into.end(), {li, rj, ri});
            }
            return;
        }
        polygon[0].clear();
        for (std::uint32_t k = 0; k < fill.count; ++k) {
            const P2& p = g.points[fill.first + k];
            polygon[0].push_back({p.x - g.origin.x, p.z - g.origin.z});
        }
        const std::vector<std::uint32_t> t = mapbox::earcut<std::uint32_t>(polygon);
        for (const std::uint32_t i : t) into.push_back(v0 + i);
    };
    std::vector<std::uint32_t> above;
    std::vector<std::uint32_t> below;
    std::vector<std::uint32_t> canopy;
    std::vector<std::uint32_t> fans;
    // the roads' triangles in `above`: one run, their groups between draw_over's and the areas'
    std::size_t streets_from = 0;
    std::size_t streets_to = 0;
    // the big roads' asphalt's triangles in `above` (draw_over's, over the roads): one run where they follow one
    // another, as their group's fills do; none (their run empty) should another kind's fill lie among them
    std::size_t bigs_from = 0;
    std::size_t bigs_to = 0;
    bool bigs_apart = false;
    for (const std::uint32_t f : order) {
        const Fill& fill = g.fills[f];
        switch (fill.kind) {
        case FillKind::land: triangles(f, below); break;
        case FillKind::canopy: triangles(f, canopy); break;
        case FillKind::water: fan(base[f], fill.count, fans); break;
        default:
            if (!fill.drawn) break;
            if (fill.kind == FillKind::road) {
                ATLAS_ASSERT(fill.group >= group::road && fill.group < group::over);
                ATLAS_ASSERT(streets_to == streets_from || streets_to == above.size());
                if (streets_to == streets_from) streets_from = above.size();
            } else {
                ATLAS_ASSERT(fill.group < group::road || fill.group >= group::over);
            }
            if (fill.kind == FillKind::big) {
                bigs_apart = bigs_apart || (bigs_to != bigs_from && bigs_to != above.size());
                if (bigs_to == bigs_from) bigs_from = above.size();
            }
            triangles(f, above);
            if (fill.kind == FillKind::road) streets_to = above.size();
            if (fill.kind == FillKind::big) bigs_to = above.size();
            break;
        }
    }
    auto put = [&](const std::vector<std::uint32_t>& v) {
        const Words at{.first = static_cast<std::uint32_t>(w.size()), .count = static_cast<std::uint32_t>(v.size())};
        w.insert(w.end(), v.begin(), v.end());
        return at;
    };
    out.above = put(above);
    out.streets = {.first = out.above.first + static_cast<std::uint32_t>(streets_from),
                   .count = static_cast<std::uint32_t>(streets_to - streets_from)};
    out.bigs = {.first = out.above.first + static_cast<std::uint32_t>(bigs_from),
                .count = bigs_apart ? 0U : static_cast<std::uint32_t>(bigs_to - bigs_from)};
    out.below = put(below);
    out.canopy = put(canopy);
    out.fans = put(fans);
    // the water's thin edges (ground.slang's thin_of)
    std::vector<ThinRing> rings;
    for (std::uint32_t f = 0; f < g.fills.size(); ++f) {
        const Fill& fill = g.fills[f];
        if (fill.kind == FillKind::water) rings.push_back({.first = fill.first, .count = fill.count, .fill = f});
    }
    const std::vector<ThinEdge> thin = thin_edges(
        g.points, rings, {.x = pm::min(g.origin.x, g.far_corner.x), .z = pm::min(g.origin.z, g.far_corner.z)},
        {.x = pm::max(g.origin.x, g.far_corner.x), .z = pm::max(g.origin.z, g.far_corner.z)});
    out.thin = {.first = static_cast<std::uint32_t>(w.size()), .count = static_cast<std::uint32_t>(thin.size())};
    const auto units = [](double t) {
        return static_cast<std::uint32_t>(pm::min(std::round(t * thin_units), 65535.0));
    };
    for (const ThinEdge& t : thin) {
        w.push_back(bits(static_cast<float>(t.a.x - g.origin.x)));
        w.push_back(bits(static_cast<float>(t.a.z - g.origin.z)));
        w.push_back(bits(static_cast<float>(t.b.x - g.origin.x)));
        w.push_back(bits(static_cast<float>(t.b.z - g.origin.z)));
        w.push_back(units(t.ta) | (units(t.tb) << 16U));
        w.push_back(t.fill);
        w.push_back(t.other);
    }
    // their bounds by thin_chunk for the frame's cull (ThinChunk), each edge as thin_of places it: its ends, and across
    // the water from them along the left of its direction by the widths its record holds, at its piece's level as the
    // piece's record holds it
    for (std::size_t c = 0; c < thin.size(); c += thin_chunk) {
        ThinChunk k{.first = static_cast<std::uint32_t>(c),
                    .count = static_cast<std::uint32_t>(std::min<std::size_t>(thin_chunk, thin.size() - c))};
        k.x0 = k.z0 = k.y0 = k.least = std::numeric_limits<double>::infinity();
        k.x1 = k.z1 = k.y1 = -std::numeric_limits<double>::infinity();
        for (std::size_t i = c; i < c + k.count; ++i) {
            const ThinEdge& t = thin[i];
            const auto ax = static_cast<float>(t.a.x - g.origin.x);
            const auto az = static_cast<float>(t.a.z - g.origin.z);
            const auto bx = static_cast<float>(t.b.x - g.origin.x);
            const auto bz = static_cast<float>(t.b.z - g.origin.z);
            const float wa = static_cast<float>(units(t.ta)) / static_cast<float>(thin_units);
            const float wb = static_cast<float>(units(t.tb)) / static_cast<float>(thin_units);
            const float ex = bx - ax;
            const float ez = bz - az;
            const float l = std::sqrt((ex * ex) + (ez * ez));
            const float nx = l > 0.0F ? -ez / l : 0.0F;
            const float nz = l > 0.0F ? ex / l : 0.0F;
            for (const std::array<float, 2> p :
                 {std::array{ax, az}, std::array{bx, bz}, std::array{ax + (nx * wa), az + (nz * wa)},
                  std::array{bx + (nx * wb), bz + (nz * wb)}}) {
                k.x0 = pm::min(k.x0, static_cast<double>(p[0]));
                k.x1 = pm::max(k.x1, static_cast<double>(p[0]));
                k.z0 = pm::min(k.z0, static_cast<double>(p[1]));
                k.z1 = pm::max(k.z1, static_cast<double>(p[1]));
            }
            const Fill& fill = g.fills[t.fill];
            const auto y = static_cast<double>(static_cast<float>(fill.kind == FillKind::water ? fill.level : fill.y));
            k.y0 = pm::min(k.y0, y);
            k.y1 = pm::max(k.y1, y);
            k.least = pm::min({k.least, static_cast<double>(wa), static_cast<double>(wb)});
            const std::array<std::uint32_t, 2> pair{t.fill, t.other};
            const std::span<const std::array<std::uint32_t, 2>> named(k.pair.data(),
                                                                      std::min<std::size_t>(k.pairs, thin_pairs));
            if (k.pairs <= thin_pairs && std::ranges::find(named, pair) == named.end()) {
                if (k.pairs < thin_pairs) k.pair[k.pairs] = pair;
                ++k.pairs;
            }
        }
        out.thin_chunks.push_back(k);
    }
    out.fills = {.first = static_cast<std::uint32_t>(w.size()), .count = static_cast<std::uint32_t>(g.fills.size())};
    for (const Fill& fill : g.fills) {
        // a water piece's record holds its water level (water_vs draws it at the street or there)
        w.push_back(bits(static_cast<float>(fill.kind == FillKind::water ? fill.level : fill.y)));
        w.push_back(std::uint32_t{fill.group} | (std::uint32_t{fill.sub} << 16U));
        w.push_back(fill.order);
        w.push_back(fill.paint.day.packed());
        w.push_back(fill.paint.night.packed());
    }
    // the lines: every polyline's points, then the polylines
    auto& l = out.lines;
    std::vector<std::uint32_t> first(g.polylines.size());
    std::uint32_t points = 0;
    std::uint32_t words = 0;
    for (std::size_t p = 0; p < g.polylines.size(); ++p) {
        first[p] = words;
        points += g.polylines[p].count;
        words += polyline_words_of(g.polylines[p]);
    }
    out.points = {.first = 0, .count = points};
    l.reserve(std::size_t{words} + (g.polylines.size() * 4));
    for (const Polyline& pl : g.polylines) {
        for (std::uint32_t k = 0; k < pl.count; ++k) {
            const P2& p = g.points[pl.first + k];
            l.push_back(bits(static_cast<float>(p.x - g.origin.x)));
            l.push_back(bits(static_cast<float>(p.z - g.origin.z)));
            // a coaster track's shadow's: each point's height after it
            if (pl.heights) l.push_back(bits(static_cast<float>(g.heights[pl.height + k])));
        }
        // a pair polyline's lines' reaches
        if (pl.pairs) l.insert(l.end(), g.reaches.begin() + pl.reach, g.reaches.begin() + pl.reach + (pl.count / 2));
    }
    out.lines_at = {.first = static_cast<std::uint32_t>(l.size()),
                    .count = static_cast<std::uint32_t>(g.polylines.size())};
    for (std::size_t p = 0; p < g.polylines.size(); ++p) {
        l.push_back(first[p]);
        l.push_back(g.polylines[p].count);
        l.push_back(bits(static_cast<float>(g.polylines[p].y)));
        l.push_back(0);
    }
    // the shadows: their points, their records, their triangles over their corners ((shadow << 16) | corner)
    out.shadow_points = {.first = static_cast<std::uint32_t>(w.size()),
                         .count = static_cast<std::uint32_t>(g.shadow_points.size())};
    for (const P2& p : g.shadow_points) {
        w.push_back(bits(static_cast<float>(p.x - g.origin.x)));
        w.push_back(bits(static_cast<float>(p.z - g.origin.z)));
    }
    out.shadows = {.first = static_cast<std::uint32_t>(w.size()),
                   .count = static_cast<std::uint32_t>(g.shadows.size())};
    for (const Shadow& sh : g.shadows) {
        w.push_back(sh.first);
        w.push_back(sh.count);
        w.push_back(bits(static_cast<float>(sh.h)));
        w.push_back((sh.move == ShadowMove::moved ? shadow_flag::moved : 0U) | (sh.tree ? shadow_flag::tree : 0U));
        w.push_back(bits(static_cast<float>(sh.y)));
    }
    std::vector<std::uint32_t> casters;
    std::vector<std::uint32_t> woods;
    for (std::uint32_t s = 0; s < g.shadows.size(); ++s) {
        const Shadow& sh = g.shadows[s];
        const std::uint32_t v0 = s << 16U;
        // the woods' shadows a union of their own (draw_over's), after the casters'
        std::vector<std::uint32_t>& draw = s < g.woods_first() ? casters : woods;
        if (sh.move == ShadowMove::sweep) {
            // the swept hull: count + 2 corners (its points, its two turning points twice), a convex fan
            for (std::uint32_t k = 1; k <= sh.count; ++k) draw.insert(draw.end(), {v0, v0 + k, v0 + k + 1});
        } else if (sh.tree) {
            for (std::uint32_t k = 1; k + 1 < sh.count; ++k) draw.insert(draw.end(), {v0, v0 + k, v0 + k + 1});
        } else {
            polygon[0].clear();
            for (std::uint32_t k = 0; k < sh.count; ++k) {
                const P2& p = g.shadow_points[sh.first + k];
                polygon[0].push_back({p.x - g.origin.x, p.z - g.origin.z});
            }
            for (const std::uint32_t i : mapbox::earcut<std::uint32_t>(polygon)) draw.push_back(v0 + i);
        }
    }
    out.shadow_draw = put(casters);
    out.woods_draw = put(woods);
    return out;
}

tiles::Result<std::uint64_t> ground_check(const tiles::Pack& pack) {
    const tiles::RenderHead* head = pack.head();
    if (head == nullptr || head->levels.empty()) {
        return std::unexpected(tiles::error(tiles::Fault::missing, tiles::Site::none));
    }
    if (pack.style() == nullptr) return std::unexpected(tiles::error(tiles::Fault::missing, tiles::Site::style));
    const tiles::Style& style = *pack.style();
    tiles::Zstd zstd;
    tiles::TileDecoder decoder;
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    Arena arena(4U << 20U, Growth::grows, "ground check");
    tiles::Sha256 sha;
    const auto put = [&sha](std::span<const std::uint32_t> words) {
        const std::array<std::uint32_t, 1> n{static_cast<std::uint32_t>(words.size())};
        sha.update(std::as_bytes(std::span(n)));
        sha.update(std::as_bytes(words));
    };
    for (const tiles::ChunkRef& c : pack.chunks().level(head->levels.front())) {
        arena.reset();
        auto tile = pack.decode(c, zstd, decoder, arena, raw, scratch);
        if (!tile) return std::unexpected(tile.error());
        const P2 origin{.x = head->frame.x(tile->header.west), .z = head->frame.z(tile->header.south)};
        const GroundGpu gpu = geometry::pack(build_ground(*tile, *head, style, 0, origin));
        put(gpu.ground);
        put(gpu.lines);
    }
    const tiles::Sha256Digest d = sha.finish();
    std::uint64_t h = 0;
    for (std::size_t k = 0; k < 8; ++k) h = (h << 8U) | static_cast<std::uint64_t>(d[k]);
    return h;
}

namespace {

[[nodiscard]] std::string hex16(std::uint64_t v) {
    std::string s(16, '0');
    for (int i = 15; i >= 0; --i) {
        s[static_cast<std::size_t>(i)] = "0123456789abcdef"[v & 0xFU];
        v >>= 4U;
    }
    return s;
}

} // namespace

std::string ground_line(const tiles::Pack& pack) {
    const auto h = ground_check(pack);
    if (!h) return "ground unavailable: " + tiles::describe(h.error());
    if (*h == ground_check_expected) return "ground " + hex16(*h) + " ok";
    return "ground " + hex16(*h) + " FAIL expected " + hex16(ground_check_expected);
}

std::string ground_line(int fd, std::uint64_t offset, std::uint64_t length) {
    auto source = tiles::MappedSource::open(fd, offset, length);
    if (!source) return "ground unavailable: " + tiles::describe(source.error());
    auto pack = tiles::Pack::open(std::move(*source));
    if (!pack) return "ground unavailable: " + tiles::describe(pack.error());
    return ground_line(*pack);
}

namespace {

/// draw_over's park shadows' sources (the region items'): each coaster track's subdivided points with their heights
/// (its pieces end to end), a polyline at 0.12 whose points carry them; each planted tree's shadow, its 12-gon about
/// its trunk (woods.draw's r · 0.95 at k · π / 6) moved by the shadow of 0.72 of its height, after the casters'.
void park_shadows(const tl::Tile& tile, const tl::RenderHead& head, GroundTile& out) {
    const TileRegionItems items = build_region_items({.tile = &tile, .head = &head, .kind = 0});
    for (const CoasterTrackSpan& span : items.tracks) {
        if (span.count == 0) continue;
        const RegionItem& start = items.items[span.first];
        const auto first = static_cast<std::uint32_t>(out.points.size());
        const auto height = static_cast<std::uint32_t>(out.heights.size());
        out.points.push_back({.x = start.x, .z = start.z});
        out.heights.push_back(start.ya);
        for (std::uint32_t k = 0; k < span.count; ++k) {
            const RegionItem& piece = items.items[span.first + k];
            out.points.push_back({.x = piece.bx, .z = piece.bz});
            out.heights.push_back(piece.yb);
        }
        out.polylines.push_back(
            {.first = first, .count = span.count + 1, .y = 0.12, .heights = true, .height = height});
        out.tracks.push_back({.polyline = static_cast<std::uint32_t>(out.polylines.size() - 1),
                              .wooden = span.kind == 1,
                              .cut = span.cut,
                              .index = start.index});
    }
    // a shadow's place in the tile is 16 bits on the GPU
    constexpr std::size_t most = 0xFFFF;
    for (const RegionItem& it : items.items) {
        if (it.kind != RegionItemKind::wood || out.shadows.size() >= most) continue;
        const double r = it.crown / 2;
        out.shadows.push_back({.move = ShadowMove::moved,
                               .tree = true,
                               .first = static_cast<std::uint32_t>(out.shadow_points.size()),
                               .count = 12,
                               .h = it.h * 0.72,
                               .y = 0.12,
                               .at = {.x = it.x, .z = it.z},
                               .owner = it.index});
        for (int k = 0; k < 12; ++k) {
            const double a = (k * pm::pi) / 6;
            out.shadow_points.push_back({.x = it.x + (r * 0.95 * pm::cos(a)), .z = it.z + (r * 0.95 * pm::sin(a))});
        }
        out.woods.push_back({.x = it.x, .z = it.z, .h = it.h, .r = r, .index = it.index});
    }
}

} // namespace

GroundTile build_ground(const tiles::Tile& tile, const tiles::RenderHead& head, const tiles::Style& style,
                        std::uint8_t level, P2 origin) {
    GroundTile out;
    out.origin = origin;
    out.far_corner = {.x = head.frame.x(tile.header.east), .z = head.frame.z(tile.header.north)};
    Builder(tile, head, style, level, out).build();
    // the boxes of the lines draw_over's radius cut samples
    for (Fill& f : out.fills) {
        if (f.line_count > 0) f.near = near_box(std::span<const P2>(out.points).subspan(f.line, f.line_count));
    }
    for (Stroke& s : out.strokes) {
        if (s.line_count > 0) s.near = near_box(std::span<const P2>(out.points).subspan(s.line, s.line_count));
    }
    // each cell's box over its fills, at their heights, and their widest and narrowest margins; and its core's, over
    // those no wider than core_side
    const auto grow = [](CellBox& c, const Fill& f) {
        if (c.empty()) {
            c = {.x0 = f.x0,
                 .x1 = f.x1,
                 .z0 = f.z0,
                 .z1 = f.z1,
                 .y0 = f.y,
                 .y1 = f.y,
                 .margin = f.margin,
                 .least = f.margin};
            return;
        }
        c.x0 = pm::min(c.x0, f.x0);
        c.x1 = pm::max(c.x1, f.x1);
        c.z0 = pm::min(c.z0, f.z0);
        c.z1 = pm::max(c.z1, f.z1);
        c.y0 = pm::min(c.y0, f.y);
        c.y1 = pm::max(c.y1, f.y);
        c.margin = pm::max(c.margin, f.margin);
        c.least = pm::min(c.least, f.margin);
    };
    for (Fill& f : out.fills) {
        if (f.kind == FillKind::water || f.cell >= max_cells || f.count == 0) continue;
        grow(out.cells[f.cell], f);
        f.core = f.x1 - f.x0 <= core_side && f.z1 - f.z0 <= core_side;
        if (f.core) grow(out.cores[f.cell], f);
    }
    // the shadows' casters: the solids and trees the sun's march reads at this level
    auto casters = std::make_shared<sun::TileCasters>(sun::solids_of(tile, head, level));
    const sun::TileSolids& s = casters->solids;
    const sun::TileTrees& t = casters->trees;
    out.casters_bytes =
        sizeof(sun::TileCasters) +
        ((s.x.capacity() + s.z.capacity() + s.h.capacity() + s.min.capacity()) * sizeof(double)) +
        ((s.first.capacity() + s.record.capacity()) * sizeof(std::uint32_t)) + s.source.capacity() +
        ((t.x.capacity() + t.z.capacity() + t.h.capacity() + t.crown.capacity() + t.gy.capacity()) * sizeof(double)) +
        (t.id.capacity() * sizeof(std::int64_t)) + (casters->mirrors.capacity() * sizeof(sun::Mirror));
    out.no_shadows = style.no_shadows;
    // each caster's place in the renders' loops: the solids (buildings, then parts) and the trees by source order
    for (std::uint32_t i = 0; i < s.size(); ++i) {
        const bool part = s.source[i] == sun::Source::part;
        const tl::Layer* l = tile.layer(part ? tl::LayerId::part : tl::LayerId::building);
        const auto index = l != nullptr ? static_cast<std::uint64_t>(l->integer(tl::building::index, s.record[i])) : 0;
        out.solid_order.push_back((std::uint64_t{part ? 1U : 0U} << 40U) | index);
    }
    if (const tl::Layer* l = tile.layer(tl::LayerId::tree)) {
        for (std::uint32_t i = 0; i < l->count && i < t.x.size(); ++i) {
            out.tree_order.push_back((std::uint64_t{2} << 40U) |
                                     static_cast<std::uint64_t>(l->integer(tl::tree::index, i)));
        }
    }
    build_shadows(*casters, out);
    out.casters = std::move(casters);
    for (const Shadow& sh : out.shadows) {
        std::array<double, 4>& b = out.shadow_at;
        if (b[1] < b[0]) {
            b = {sh.at.x, sh.at.x, sh.at.z, sh.at.z};
            continue;
        }
        b = {pm::min(b[0], sh.at.x), pm::max(b[1], sh.at.x), pm::min(b[2], sh.at.z), pm::max(b[3], sh.at.z)};
    }
    park_shadows(tile, head, out);
    return out;
}

std::vector<GroundSlot> ground_slots(const tiles::Style& style, bool night) {
    namespace slot = style::palette_slot;
    // each slot's own colour in the style
    const auto own = [&style](std::size_t code) -> std::uint32_t {
        switch (code) {
        case slot::paper: return style::paper_own;
        case slot::woods: return style::woods_own;
        case slot::lawn: return style.area_colour("park");
        case slot::squares: return style.area_colour("square");
        case slot::parking: return style.area_colour("parking");
        case slot::playground: return style.area_colour("playground");
        case slot::memorial: return style.area_colour("memorial");
        case slot::bridge_deck: return style.area_colour("bridge");
        case slot::asphalt: return style.surface("asphalt").value_or(0U);
        case slot::paving_stones: return style.surface("paving_stones").value_or(0U);
        case slot::setts: return style.surface("sett").value_or(0U);
        case slot::concrete_paving: return style.surface("concrete").value_or(0U);
        case slot::brick_paving: return style.surface("bricks").value_or(0U);
        case slot::boardwalk: return style.surface("wood").value_or(0U);
        default: return 0U;
        }
    };
    std::vector<GroundSlot> out;
    const auto of = [&](std::optional<std::size_t> code, tiles::StyleRgb c) {
        if (code) out.push_back({.code = *code, .own = own(*code), .colour = c});
    };
    for (const auto& [kind, c] : style.areas) of(style::area_slot(kind), c);
    of(slot::squares, style.area_other);
    for (const auto& [name, c] : style.surfaces) of(style::surface_slot(name), c);
    for (std::size_t k = 0; k < style.land_kinds.size() && k < style.land_colours.size(); ++k) {
        of(style::land_slot(style.land_kinds[k]), style.land_colours[k]);
    }
    out.push_back({.code = slot::asphalt,
                   .own = own(slot::asphalt),
                   .colour = night ? style.asphalt.night : style.asphalt.day,
                   .darkens = false});
    return out;
}

} // namespace atlas::geometry
