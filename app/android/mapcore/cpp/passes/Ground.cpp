// The ground (passes/Ground.hpp): the pass, its fills, its plate, its decisions and its painter order.
#include "passes/Ground.hpp"

#include "base/log.hpp"
#include "base/pymath/PyMath.hpp"
#include "frame/FrameBuilder.hpp"
#include "frame/FrameLayout.hpp"
#include "frame/GroundRuns.hpp"
#include "fx/Canopy.hpp"
#include "gen/layouts.hpp"
#include "gen/spirv/ground/ground.hpp"
#include "gpu/Descriptors.hpp"
#include "passes/Team.hpp"
#include "scene/Cover.hpp"
#include "scene/Packs.hpp"
#include "scene/Residency.hpp"
#include "sun/Buckets.hpp"
#include "text/GroundText.hpp"
#include "tiles/TileBox.hpp"
#include "view/Frames.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <ctime>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <thread>
#include <tuple>

namespace atlas::passes {

namespace geo = atlas::geometry;

namespace {

[[nodiscard]] std::uint32_t bits_of(float v) noexcept { return std::bit_cast<std::uint32_t>(v); }

/// A tile's words in the frame's tile table (ground.slang's TILE_WORDS).
constexpr std::size_t tile_words = 20;

/// The longest side of a window's tile, metres: an L14 tile at the equator (the Earth's 40,075 km over 2^14).
constexpr double window_side = 2446.0;

/// The CPU time this thread has run, milliseconds (what select costs on one core, whatever else the machine runs).
[[nodiscard]] double thread_ms() noexcept {
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return (static_cast<double>(t.tv_sec) * 1e3) + (static_cast<double>(t.tv_nsec) * 1e-6);
}

} // namespace

// ---------------------------------------------------------------- the renders' cull, in double

void ProjectedPoly::clip_edge(const view::Vec3& a, const view::Vec3& b, double near, std::vector<view::Vec3>& out) {
    // render/city.py:41: `if ai: out.append(a)`, then where the edge crosses the near plane
    const bool ai = a.z >= near;
    const bool bi = b.z >= near;
    if (ai) out.push_back(a);
    if (ai != bi) {
        const double t = (near - a.z) / (b.z - a.z);
        out.emplace_back(a.x + ((b.x - a.x) * t), a.y + ((b.y - a.y) * t), near);
    }
}

ProjectedPoly project_poly(const view::Camera& cam, std::span<const geo::P2> pts, double y, double margin,
                           std::vector<view::Vec3>& cs, std::vector<view::Vec2>& sp) {
    ProjectedPoly out;
    const std::size_t n = pts.size();
    cs.clear();
    if (n == 0) return out;
    const double near = cam.near();
    const view::Vec3 first = cam.cam({pts[0].x, y, pts[0].z});
    view::Vec3 a = first;
    for (std::size_t i = 1; i < n; ++i) {
        const view::Vec3 b = cam.cam({pts[i].x, y, pts[i].z});
        ProjectedPoly::clip_edge(a, b, near, cs);
        a = b;
    }
    ProjectedPoly::clip_edge(a, first, near, cs);
    out.points = cs.size();
    if (cs.size() < 3) return out;
    sp.resize(cs.size());
    for (std::size_t k = 0; k < cs.size(); ++k) sp[k] = cam.pc(cs[k]);
    // the box as the port's loop finds it (Python's max and min agree for numbers)
    double max_x = sp[0].x;
    double min_x = sp[0].x;
    double max_y = sp[0].y;
    double min_y = sp[0].y;
    for (std::size_t k = 1; k < sp.size(); ++k) {
        const view::Vec2& p = sp[k];
        max_x = pymath::max(max_x, p.x);
        min_x = pymath::min(min_x, p.x);
        max_y = pymath::max(max_y, p.y);
        min_y = pymath::min(min_y, p.y);
    }
    out.min_x = min_x;
    out.max_x = max_x;
    out.min_y = min_y;
    out.max_y = max_y;
    // `if max(xs) < -margin or ...: return None` (a NaN box is kept, as Python keeps it)
    out.inside = true;
    if (max_x < -margin || min_x > cam.width() + margin || max_y < -margin || min_y > cam.height() + margin) {
        out.inside = false;
    }
    // render/city.py:72 area: the shoelace sum in order; the area is its absolute value over two
    double s = 0.0;
    const std::size_t m = sp.size();
    for (std::size_t k = 0; k < m; ++k) {
        const view::Vec2& p = sp[k];
        const view::Vec2& q = sp[(k + 1) % m];
        s += (p.x * q.y) - (q.x * p.y);
    }
    out.sum = s;
    return out;
}

Box box_test(const view::Camera& cam, const geo::Fill& f, double y, double margin) {
    // The ring lies in its box on the plane y. Where every corner of the box lies ahead of the near plane, the ring
    // projects into the projection of the box (a projective map keeps the convex hull), so a box wholly beyond the
    // frame and the margin leaves the ring there too: cam.poly drops it.
    const std::array<view::Vec3, 4> corners{{{f.x0, y, f.z0}, {f.x1, y, f.z0}, {f.x1, y, f.z1}, {f.x0, y, f.z1}}};
    double min_x = std::numeric_limits<double>::infinity();
    double max_x = -min_x;
    double min_y = min_x;
    double max_y = -min_x;
    for (const view::Vec3& p : corners) {
        const view::Vec3 k = cam.cam(p);
        if (k.z < cam.near()) return Box::unknown;
        const view::Vec2 s = cam.pc(k);
        min_x = pymath::min(min_x, s.x);
        max_x = pymath::max(max_x, s.x);
        min_y = pymath::min(min_y, s.y);
        max_y = pymath::max(max_y, s.y);
    }
    // a hair of room for the rounding of the ring's own projection, which the port computes point by point
    const double eps = 1e-6 * (1 + std::abs(margin) + cam.width() + cam.height());
    if (max_x < -margin - eps || min_x > cam.width() + margin + eps || max_y < -margin - eps ||
        min_y > cam.height() + margin + eps) {
        return Box::outside;
    }
    return Box::unknown;
}

bool near_line(const GroundFrame& f, std::span<const geo::P2> line, const std::array<double, 4>& near) {
    if (near[1] >= near[0]) {
        const double nx = pymath::max(0.0, pymath::max(near[0] - f.target_x, f.target_x - near[1]));
        const double nz = pymath::max(0.0, pymath::max(near[2] - f.target_z, f.target_z - near[3]));
        const double fx = pymath::max(std::abs(near[0] - f.target_x), std::abs(near[1] - f.target_x));
        const double fz = pymath::max(std::abs(near[2] - f.target_z), std::abs(near[3] - f.target_z));
        const double r2 = f.radius * f.radius;
        if ((fx * fx) + (fz * fz) < r2 * (1 - 1e-9)) return true;  // every sample within
        if ((nx * nx) + (nz * nz) > r2 * (1 + 1e-9)) return false; // none
    }
    return geo::near_radius(line, f.target_x, f.target_z, f.radius);
}

Box cell_test(const view::Camera& cam, const geo::CellBox& c) {
    if (c.empty()) return Box::outside;
    double min_x = std::numeric_limits<double>::infinity();
    double max_x = -min_x;
    double min_y = min_x;
    double max_y = -min_x;
    for (const double x : {c.x0, c.x1}) {
        for (const double y : {c.y0, c.y1}) {
            for (const double z : {c.z0, c.z1}) {
                const view::Vec3 k = cam.cam({x, y, z});
                if (k.z < cam.near()) return Box::unknown;
                const view::Vec2 s = cam.pc(k);
                min_x = pymath::min(min_x, s.x);
                max_x = pymath::max(max_x, s.x);
                min_y = pymath::min(min_y, s.y);
                max_y = pymath::max(max_y, s.y);
            }
        }
    }
    // the box's corners ahead of the near plane: every ring in it projects inside their projections' hull
    const double eps = 1e-6 * (1 + std::abs(c.margin) + cam.width() + cam.height());
    if (max_x < -c.margin - eps || min_x > cam.width() + c.margin + eps || max_y < -c.margin - eps ||
        min_y > cam.height() + c.margin + eps) {
        return Box::outside;
    }
    if (min_x > eps && max_x < cam.width() - eps && min_y > eps && max_y < cam.height() - eps) return Box::inside;
    // within the narrowest margin, each fill's box projects there too, so box_test drops none (its own slack is far
    // more than the projections' rounding)
    if (min_x >= -c.least && max_x <= cam.width() + c.least && min_y >= -c.least && max_y <= cam.height() + c.least) {
        return Box::within;
    }
    return Box::unknown;
}

// ---------------------------------------------------------------- the twin's projections and prints

std::size_t twin_ring(const twin::Projector& projector, const shaders::TilePlace& place, std::span<const geo::P2> ring,
                      geo::P2 origin, double y, std::vector<twin::Point>& out) {
    // the vertex stage's float camera coordinates of each point, clipped at the near plane as Camera.poly clips
    const float near = projector.camera().frame.w;
    std::vector<hlsl::float3> ks;
    ks.reserve(ring.size() + 2);
    auto k_of = [&](const geo::P2& p) {
        const hlsl::float3 local = {static_cast<float>(p.x - origin.x), static_cast<float>(y),
                                    static_cast<float>(p.z - origin.z)};
        return projector.camera_of(place, local);
    };
    const std::size_t n = ring.size();
    for (std::size_t i = 0; i < n; ++i) {
        const hlsl::float3 a = k_of(ring[i]);
        const hlsl::float3 b = k_of(ring[(i + 1) % n]);
        const bool ai = a.z >= near;
        const bool bi = b.z >= near;
        if (ai) ks.push_back(a);
        if (ai != bi) {
            const float t = (near - a.z) / (b.z - a.z);
            const hlsl::float3 c = {a.x + ((b.x - a.x) * t), a.y + ((b.y - a.y) * t), near};
            ks.push_back(c);
        }
    }
    if (ks.size() < 3) return 0;
    for (const hlsl::float3& k : ks) out.push_back(projector.css(k));
    return ks.size();
}

void twin_runs(const twin::Projector& projector, const shaders::TilePlace& place, std::span<const geo::P2> line,
               geo::P2 origin, double y, std::vector<twin::Point>& points, std::vector<std::uint32_t>& ends) {
    // regions.py's line_d (and the tram's and bridge's own loops): the points ahead of the near plane, by runs
    std::size_t run = 0;
    for (const geo::P2& p : line) {
        const hlsl::float3 local = {static_cast<float>(p.x - origin.x), static_cast<float>(y),
                                    static_cast<float>(p.z - origin.z)};
        const std::optional<twin::Point> q = projector.css(place, local);
        if (q) {
            points.push_back(*q);
            ++run;
            continue;
        }
        if (run == 1) points.pop_back();
        if (run > 1) ends.push_back(static_cast<std::uint32_t>(points.size()));
        run = 0;
    }
    if (run == 1) points.pop_back();
    if (run > 1) ends.push_back(static_cast<std::uint32_t>(points.size()));
}

TwinPlacer::TwinPlacer(const frame::FrameState& state, const view::Camera& cam)
    : state_(state), cam_(cam), projector_(state.block.camera) {}

twin::Point TwinPlacer::point(view::Vec2 s) const {
    if (state_.rest) return {.x = static_cast<float>(printed(s.x, 1)), .y = static_cast<float>(printed(s.y, 1))};
    return {.x = static_cast<float>(s.x), .y = static_cast<float>(s.y)};
}

bool TwinPlacer::exact(const DrawnTile& t) const noexcept {
    return t.tile != nullptr && state_.ground_frame && t.tile->frame == *state_.ground_frame;
}

std::size_t TwinPlacer::exact_ring(std::span<const geo::P2> ring, double y, std::vector<twin::Point>& out) {
    // render/city.py:45 Camera.poly in double: each edge clipped at the near plane in camera coordinates, then pc
    cs_.clear();
    const std::size_t n = ring.size();
    if (n == 0) return 0;
    const double near = cam_.near();
    const view::Vec3 first = cam_.cam({ring[0].x, y, ring[0].z});
    view::Vec3 a = first;
    for (std::size_t i = 1; i < n; ++i) {
        const view::Vec3 b = cam_.cam({ring[i].x, y, ring[i].z});
        ProjectedPoly::clip_edge(a, b, near, cs_);
        a = b;
    }
    ProjectedPoly::clip_edge(a, first, near, cs_);
    if (cs_.size() < 3) return 0;
    for (const view::Vec3& k : cs_) out.push_back(point(cam_.pc(k)));
    return cs_.size();
}

std::size_t TwinPlacer::ring(const DrawnTile& t, std::span<const geo::P2> ring, double y,
                             std::vector<twin::Point>& out) {
    if (exact(t)) return exact_ring(ring, y, out);
    return twin_ring(projector_, t.place, ring, t.ground->origin, y, out);
}

std::size_t TwinPlacer::frame_ring(std::span<const geo::P2> ring, double y, std::vector<twin::Point>& out) {
    return exact_ring(ring, y, out);
}

void TwinPlacer::runs(const DrawnTile& t, std::span<const geo::P2> line, double y, std::vector<twin::Point>& points,
                      std::vector<std::uint32_t>& ends) {
    if (!exact(t)) {
        twin_runs(projector_, t.place, line, t.ground->origin, y, points, ends);
        return;
    }
    // regions.py:557 line_d: cam.proj of each point (None behind the near plane), runs of two points or more
    std::size_t run = 0;
    for (const geo::P2& p : line) {
        const view::Vec3 k = cam_.cam({p.x, y, p.z});
        if (!(k.z < cam_.near())) {
            points.push_back(point(cam_.pc(k)));
            ++run;
            continue;
        }
        if (run == 1) points.pop_back();
        if (run > 1) ends.push_back(static_cast<std::uint32_t>(points.size()));
        run = 0;
    }
    if (run == 1) points.pop_back();
    if (run > 1) ends.push_back(static_cast<std::uint32_t>(points.size()));
}

std::size_t TwinPlacer::poly(const DrawnTile& t, std::span<const view::Vec3> q, std::vector<twin::Point>& out) {
    if (q.empty()) return 0;
    cs_.clear();
    if (exact(t)) {
        // render/city.py:45 Camera.poly in double
        const double near = cam_.near();
        const view::Vec3 first = cam_.cam(q[0]);
        view::Vec3 a = first;
        for (std::size_t i = 1; i < q.size(); ++i) {
            const view::Vec3 b = cam_.cam(q[i]);
            ProjectedPoly::clip_edge(a, b, near, cs_);
            a = b;
        }
        ProjectedPoly::clip_edge(a, first, near, cs_);
        if (cs_.size() < 3) return 0;
        for (const view::Vec3& k : cs_) out.push_back(point(cam_.pc(k)));
        return cs_.size();
    }
    // the vertex stage's float camera, clipped as Camera.poly clips
    const float near = projector_.camera().frame.w;
    std::vector<hlsl::float3> ks;
    auto k_of = [&](const view::Vec3& p) {
        const hlsl::float3 local = {static_cast<float>(p.x - t.ground->origin.x), static_cast<float>(p.y),
                                    static_cast<float>(p.z - t.ground->origin.z)};
        return projector_.camera_of(t.place, local);
    };
    for (std::size_t i = 0; i < q.size(); ++i) {
        const hlsl::float3 a = k_of(q[i]);
        const hlsl::float3 b = k_of(q[(i + 1) % q.size()]);
        const bool ai = a.z >= near;
        const bool bi = b.z >= near;
        if (ai) ks.push_back(a);
        if (ai != bi) {
            const float u = (near - a.z) / (b.z - a.z);
            const hlsl::float3 c = {a.x + ((b.x - a.x) * u), a.y + ((b.y - a.y) * u), near};
            ks.push_back(c);
        }
    }
    if (ks.size() < 3) return 0;
    for (const hlsl::float3& k : ks) out.push_back(projector_.css(k));
    return ks.size();
}

std::optional<twin::Point> TwinPlacer::at(const DrawnTile& t, geo::P2 p, double y) const {
    if (exact(t)) {
        const view::Vec3 k = cam_.cam({p.x, y, p.z});
        if (k.z < cam_.near()) return std::nullopt;
        return point(cam_.pc(k));
    }
    const hlsl::float3 local = {static_cast<float>(p.x - t.ground->origin.x), static_cast<float>(y),
                                static_cast<float>(p.z - t.ground->origin.z)};
    return projector_.css(t.place, local);
}

void TwinPlacer::joined(const DrawnTile& t, std::span<const geo::P2> line, double y, std::vector<twin::Point>& points,
                        std::vector<std::uint32_t>& ends) {
    const std::size_t start = points.size();
    const bool in_frame = exact(t);
    for (const geo::P2& p : line) {
        if (in_frame) {
            const view::Vec3 k = cam_.cam({p.x, y, p.z});
            if (k.z < cam_.near()) continue;
            points.push_back(point(cam_.pc(k)));
            continue;
        }
        const hlsl::float3 local = {static_cast<float>(p.x - t.ground->origin.x), static_cast<float>(y),
                                    static_cast<float>(p.z - t.ground->origin.z)};
        if (const std::optional<twin::Point> q = projector_.css(t.place, local)) points.push_back(*q);
    }
    if (points.size() - start > 1) {
        ends.push_back(static_cast<std::uint32_t>(points.size()));
    } else {
        points.resize(start);
    }
}

double printed(double v, int decimals) {
    // '%.<n>f' rounds the exact binary value at its decimal place, ties to even, and the reader takes the double
    // nearest that decimal: Python's round(v, n), which pymath computes exactly
    return pymath::round(v, decimals);
}

// ---------------------------------------------------------------- the pass

Ground::Ground() = default;
Ground::~Ground() { Ground::release(); }

std::uint32_t Ground::fill_order(const DrawnTile& t, std::uint32_t i) const noexcept {
    return frame_.mixed ? frame_.fill_rank[t.decisions + i] : t.ground->fills[i].order;
}

std::uint32_t Ground::stroke_order(const DrawnTile& t, std::uint32_t i) const noexcept {
    return frame_.mixed ? frame_.stroke_rank[t.strokes + i] : t.ground->strokes[i].order;
}

void Ground::rank_across_scenes() {
    GroundFrame& f = frame_;
    // the packs drawn, by their ids' order, and the windows among their tiles: a render pack's tiles are one scene, a
    // frame cell's pack holds a scene a window (each window one tile), so a frame of two windows is of two scenes
    std::vector<std::string_view> packs;
    std::size_t windows = 0;
    for (const DrawnTile& t : f.tiles) {
        if (t.tile->kind == tiles::PackKind::window) ++windows;
        if (std::ranges::find(packs, std::string_view(t.tile->pack)) == packs.end()) packs.emplace_back(t.tile->pack);
    }
    f.mixed = windows > 0 && (packs.size() > 1 || windows > 1);
    if (!f.mixed) {
        ranks_.clear();
        rank_order_.clear();
        ranked_handles_.clear();
        pack_ordinals_.clear();
        return;
    }
    std::ranges::sort(packs);
    pack_ordinals_.resize(f.tiles.size());
    std::vector<std::uint32_t> handles;
    handles.reserve(f.tiles.size());
    for (std::size_t ti = 0; ti < f.tiles.size(); ++ti) {
        const DrawnTile& t = f.tiles[ti];
        pack_ordinals_[ti] =
            static_cast<std::uint32_t>(std::ranges::lower_bound(packs, std::string_view(t.tile->pack)) - packs.begin());
        handles.push_back(t.tile->handle);
    }
    std::ranges::sort(handles);
    const auto ranks_of = [&](std::uint32_t handle) {
        return std::ranges::find_if(ranks_, [&](const std::unique_ptr<TileRanks>& r) { return r->handle == handle; });
    };
    if (handles != ranked_handles_) {
        // every element of the drawn tiles, drawn or not, so the ranks hold while the same tiles are drawn
        ranked_handles_ = handles;
        ++rankings_;
        const auto drawn_as = [&](std::uint32_t handle) -> const DrawnTile* {
            const auto it = std::ranges::find(f.tiles, handle, [](const DrawnTile& t) { return t.tile->handle; });
            return it == f.tiles.end() ? nullptr : &*it;
        };
        // the last order keeps the elements of the tiles still drawn, their builds the same
        for (const std::unique_ptr<TileRanks>& r : ranks_) {
            const DrawnTile* t = drawn_as(r->handle);
            r->ordered = r->ordered && t != nullptr && r->ground == t->ground && !r->held.expired();
        }
        std::erase_if(rank_order_, [](const RankAt& a) { return !a.ranks->ordered; });
        // what no longer names its build goes (its ground gone, or its handle another tile's now), and what no
        // ranking of the last few took part in
        std::erase_if(ranks_, [&](const std::unique_ptr<TileRanks>& r) {
            const DrawnTile* t = drawn_as(r->handle);
            if (t != nullptr) return r->ground != t->ground || r->held.expired();
            return r->held.expired() || r->ranked + 8 < rankings_;
        });
        // each drawn tile's elements in their order, once: its fills (the water aside) and strokes by group, then
        // key, then order (a tile's pack is one)
        for (const DrawnTile& t : f.tiles) {
            if (ranks_of(t.tile->handle) != ranks_.end()) continue;
            const geo::GroundTile& g = *t.ground;
            TileRanks& r = *ranks_.emplace_back(std::make_unique<TileRanks>());
            r.handle = t.tile->handle;
            r.ground = t.ground;
            r.held = t.pass->cpu;
            r.fills.assign(g.fills.size(), 0);
            r.strokes.assign(g.strokes.size(), 0);
            r.places.reserve(g.fills.size() + g.strokes.size());
            for (std::uint32_t i = 0; i < g.fills.size(); ++i) {
                const geo::Fill& e = g.fills[i];
                if (e.kind == geo::FillKind::water) continue;
                r.places.push_back({.key = e.key, .order = e.order, .group = e.group, .stroke = false, .index = i});
            }
            for (std::uint32_t i = 0; i < g.strokes.size(); ++i) {
                const geo::Stroke& e = g.strokes[i];
                r.places.push_back({.key = e.key, .order = e.order, .group = e.group, .stroke = true, .index = i});
            }
            std::ranges::sort(r.places, [](const RankPlace& a, const RankPlace& b) {
                if (a.group != b.group) return a.group < b.group;
                if (a.key != b.key) return a.key < b.key;
                return a.order < b.order;
            });
        }
        // the drawn tiles at their packs' ordinals (a pack's place among the drawn ones', which keeps the last order
        // as packs come and go), and those whose elements are to be merged into the order, each once
        std::vector<TileRanks*> added;
        for (std::size_t ti = 0; ti < f.tiles.size(); ++ti) {
            TileRanks& r = **ranks_of(f.tiles[ti].tile->handle);
            r.ranked = rankings_;
            r.pack = pack_ordinals_[ti];
            if (!r.ordered && std::ranges::find(added, &r) == added.end()) added.push_back(&r);
        }
        // The new tiles' elements merged into the kept order by group, key, pack and order (a tournament of the
        // order's and the new tiles' next elements, the losers kept at its inner nodes and the winner at 0; one at its
        // end loses to every other).
        if (!added.empty()) {
            const auto k = static_cast<std::uint32_t>(added.size() + 1);
            std::vector<std::size_t> at(k, 0);
            const auto size_of = [&](std::uint32_t s) {
                return s == 0 ? rank_order_.size() : added[s - 1]->places.size();
            };
            const auto next = [&](std::uint32_t s) {
                return s == 0 ? rank_order_[at[0]]
                              : RankAt{.ranks = added[s - 1], .at = static_cast<std::uint32_t>(at[s])};
            };
            const auto ahead = [&](std::uint32_t s, std::uint32_t u) {
                if (at[u] == size_of(u)) return at[s] != size_of(s);
                if (at[s] == size_of(s)) return false;
                const RankAt x = next(s);
                const RankAt y = next(u);
                const RankPlace& a = x.ranks->places[x.at];
                const RankPlace& b = y.ranks->places[y.at];
                if (a.group != b.group) return a.group < b.group;
                if (a.key != b.key) return a.key < b.key;
                if (x.ranks->pack != y.ranks->pack) return x.ranks->pack < y.ranks->pack;
                return a.order < b.order;
            };
            std::vector<std::uint32_t> losers(k, 0);
            const auto play = [&](const auto& self, std::uint32_t node) -> std::uint32_t {
                if (node >= k) return node - k; // a leaf: its source
                const std::uint32_t l = self(self, 2 * node);
                const std::uint32_t r = self(self, (2 * node) + 1);
                if (ahead(r, l)) {
                    losers[node] = l;
                    return r;
                }
                losers[node] = r;
                return l;
            };
            std::size_t total = rank_order_.size();
            for (const TileRanks* r : added) total += r->places.size();
            std::vector<RankAt> order;
            order.reserve(total);
            std::uint32_t win = play(play, 1);
            while (at[win] < size_of(win)) {
                order.push_back(next(win));
                ++at[win];
                for (std::uint32_t node = (win + k) / 2; node >= 1; node /= 2) {
                    if (ahead(losers[node], win)) std::swap(losers[node], win);
                }
            }
            rank_order_ = std::move(order);
            for (TileRanks* r : added) r->ordered = true;
        }
        // one rank per element of a group: its fills and strokes (a rail's ballast and rails) share it
        const RankPlace* before = nullptr;
        std::uint32_t before_pack = 0;
        std::uint32_t rank = 0;
        for (const RankAt& a : rank_order_) {
            const RankPlace& e = a.ranks->places[a.at];
            const std::uint32_t pack = a.ranks->pack;
            if (before != nullptr) {
                if (before->group != e.group) {
                    rank = 0;
                } else if (before->key != e.key || before_pack != pack || before->order != e.order) {
                    ++rank;
                }
            }
            before = &e;
            before_pack = pack;
            (e.stroke ? a.ranks->strokes : a.ranks->fills)[e.index] = rank;
        }
    }
    // each drawn tile's ranks where its fills and strokes lie in the frame's arrays
    f.fill_rank.assign(f.drawn.size(), 0);
    f.stroke_rank.assign(f.stroke_drawn.size(), 0);
    for (const DrawnTile& t : f.tiles) {
        const auto r = ranks_of(t.tile->handle);
        if (r == ranks_.end()) continue;
        std::ranges::copy((*r)->fills, f.fill_rank.begin() + t.decisions);
        std::ranges::copy((*r)->strokes, f.stroke_rank.begin() + t.strokes);
    }
}

std::uint32_t Ground::slot(std::uint16_t group, std::uint32_t order, std::uint32_t sub) const noexcept {
    const std::int64_t s = frame_.base[group] + (static_cast<std::int64_t>(order) * frame_.stride[group]) + sub;
    return (frame_.tail[group] ? first_tail_slot() : first_ground_slot()) +
           static_cast<std::uint32_t>(std::max<std::int64_t>(s, 0));
}

gpu::Result<void> Ground::build(scene::TileBuild& b) const {
    auto ground = std::make_shared<geo::GroundTile>(
        geo::build_ground(b.tile(), b.head(), b.style(), b.level(), {.x = b.origin().x, .z = b.origin().z}));
    if (const geo::GroundCut& cut = ground->cut; cut.any()) {
        const tiles::TileHeader& h = b.tile().header;
        log::warn(
            "vk ground: {}/{}/{} holds more than a tile takes of sett lines ({}), dashes ({}) or lit points ({}): "
            "{} sett roads' lines, {} dashed lines and {} lit roads' streaks are left out",
            h.level, h.x, h.y, geo::most_tile_sett_lines, geo::most_tile_dashes, geo::most_tile_lit_points, cut.setts,
            cut.dashed, cut.streaks);
    }
    // the reflections' mirrors whatever the camera, here rather than on the render thread
    prepare_reflections(*ground);
    geo::GroundGpu gpu = geo::pack(*ground);
    // fill_vs's wide_point finds a vertex's triangle by its word's place past the range's first, mod 3
    ATLAS_ASSERT(gpu.vertices.first == 0 && gpu.above.first % 3 == 0 && gpu.streets.first % 3 == 0 &&
                 gpu.streets.count % 3 == 0 && gpu.bigs.first % 3 == 0 && gpu.bigs.count % 3 == 0 &&
                 gpu.below.first % 3 == 0);
    ground->polyline_words.resize(ground->polylines.size());
    std::uint32_t words = 0;
    for (std::size_t i = 0; i < ground->polylines.size(); ++i) {
        ground->polyline_words[i] = words;
        words += geo::polyline_words_of(ground->polylines[i]);
    }
    ground->layout = {.vertices = gpu.vertices,
                      .above = gpu.above,
                      .streets = gpu.streets,
                      .bigs = gpu.bigs,
                      .below = gpu.below,
                      .canopy = gpu.canopy,
                      .fans = gpu.fans,
                      .thin = gpu.thin,
                      .fills = gpu.fills,
                      .points = gpu.points,
                      .lines_at = gpu.lines_at,
                      .shadow_points = gpu.shadow_points,
                      .shadows = gpu.shadows,
                      .shadow_draw = gpu.shadow_draw,
                      .woods_draw = gpu.woods_draw};
    ground->thin_chunks = std::move(gpu.thin_chunks);
    // the shadows' points are the GPU's now (the twin draws the port's own hulls from the casters)
    ground->shadow_points = {};
    // every range first, then the writes (Heaps' writer holds a lock)
    scene::HeapRange ground_range;
    scene::HeapRange lines_range;
    if (!gpu.ground.empty()) {
        ATLAS_GPU_LET(r, b.allocate(scene::HeapKind::ground, static_cast<std::uint32_t>(gpu.ground.size() * 4), 16));
        ground_range = r;
    }
    if (!gpu.lines.empty()) {
        ATLAS_GPU_LET(r, b.allocate(scene::HeapKind::lines, static_cast<std::uint32_t>(gpu.lines.size() * 4), 16));
        lines_range = r;
    }
    if (ground_range) b.heaps().write(ground_range, std::as_bytes(std::span(gpu.ground)));
    if (lines_range) b.heaps().write(lines_range, std::as_bytes(std::span(gpu.lines)));
    b.out().ranges[0] = ground_range;
    b.out().ranges[1] = lines_range;
    // the governor's count: its fills, the canopy, the water's fans and the shadows' triangles (three index words
    // each), the water's thin edges' (two in each of their two draws: passes/Water.cpp's thin water) and its lines'
    // segments, a polyline's between its points (two triangles each: passes/Lines.cpp)
    const std::uint64_t points = gpu.points.count;
    const std::uint64_t segments = points > ground->polylines.size() ? points - ground->polylines.size() : 0;
    b.out().triangles = ((std::uint64_t{gpu.above.count} + gpu.below.count + gpu.canopy.count + gpu.fans.count +
                          gpu.shadow_draw.count + gpu.woods_draw.count) /
                         3) +
                        (4 * std::uint64_t{gpu.thin.count}) + (2 * segments);
    const std::size_t bytes = ground->bytes();
    b.keep(std::shared_ptr<const geo::GroundTile>(std::move(ground)), bytes);
    return {};
}

void Ground::select(const frame::FrameState& state, frame::Selectors& selectors) {
    (void)selectors;
    render_threads_ = state.render_threads;
    const double started = thread_ms();
    helped_ms_ = 0;
    if (decide(state)) lay_out();
    select_ms_ = thread_ms() - started + helped_ms_;
}

std::uint32_t Ground::ground_slots(const frame::FrameState& state) const {
    (void)state;
    return frame_.valid ? frame_.slots : 0;
}

std::uint32_t Ground::ground_tail_slots(const frame::FrameState& state) const {
    (void)state;
    return frame_.valid ? frame_.tail_slots : 0;
}

namespace {

/// The plate under cover tile `c`'s wanted tile, placed by the tile drawing it (entry `tile` of the tile table): the
/// wanted tile's box on OSM's grid in the drawing tile's metres about its south-west corner. A stand-in ancestor's
/// plate is its wanted descendant's box, so neighbouring wanted tiles' plates share their edges exactly. Under a
/// window built from part of its box's data (ResidentTile::data: the element packs on the phone) the plate is that
/// part's alone, so the world's map shows in the rest of its tile, where it would stand in a bare box; nothing where
/// the wanted tile holds none of that part.
[[nodiscard]] std::optional<TilePlate> tile_plate(const scene::CoverTile& c, std::uint32_t tile) noexcept {
    const tiles::TileKey k = c.key;
    const scene::ResidentTile& d = *c.drawn;
    std::int32_t west = tiles::column_edge(k.z, k.x);
    std::int32_t east = tiles::column_edge(k.z, k.x + 1);
    std::int32_t north = tiles::row_edge(k.z, k.y);
    std::int32_t south = tiles::row_edge(k.z, k.y + 1);
    if (d.data) {
        west = std::max(west, d.data->west);
        east = std::min(east, d.data->east);
        north = std::min(north, d.data->north);
        south = std::max(south, d.data->south);
        if (west >= east || south >= north) return std::nullopt;
    }
    return TilePlate{.tile = tile,
                     .x0 = static_cast<float>(d.frame.x(0, tiles::Frame::degrees(west)) - d.origin.x),
                     .z0 = static_cast<float>(d.frame.z(tiles::Frame::degrees(north), 0) - d.origin.z),
                     .x1 = static_cast<float>(d.frame.x(0, tiles::Frame::degrees(east)) - d.origin.x),
                     .z1 = static_cast<float>(d.frame.z(tiles::Frame::degrees(south), 0) - d.origin.z)};
}

/// The decisions' key at camera `cam` with the frame's settings `f`.
[[nodiscard]] DecisionKey key_of(const view::Camera& cam, const GroundFrame& f) noexcept {
    DecisionKey k;
    std::size_t n = 0;
    auto put = [&](double v) { k.bits[n++] = std::bit_cast<std::uint64_t>(v); };
    for (const view::Vec3& v : {cam.eye(), cam.forward(), cam.right(), cam.up()}) {
        put(v.x);
        put(v.y);
        put(v.z);
    }
    for (const double v : {cam.focal(), cam.cx(), cam.cy(), cam.width(), cam.height(), cam.near(), f.radius, f.target_x,
                           f.target_z, f.ground_r}) {
        put(v);
    }
    k.bits[n++] = (f.weather ? 1U : 0U) | (f.night ? 2U : 0U) | (f.engine ? 4U : 0U) | (f.casting ? 8U : 0U) |
                  (f.park_sun ? 16U : 0U) | (f.wet ? 32U : 0U) | (f.plain_roofs ? 64U : 0U) | (f.world ? 128U : 0U);
    k.bits[n++] = f.left_out;
    return k;
}

} // namespace

bool Ground::decide(const frame::FrameState& state) {
    GroundFrame& f = frame_;
    // the tiles' PassTile of this pass: the one at its place among the passes that built them (FrameState::cover)
    const std::uint32_t me = index();
    // the world's ground: a frame without a scene (a test's) draws none, and takes no painter slot
    f.kept = false;
    if (!state.view || state.cover == nullptr) {
        f.valid = false;
        keep_ = false;
        return true;
    }
    f.valid = true;
    const view::Camera& cam = state.view->camera();
    f.exact = state.rest;
    // the moment's switches, the parts the map leaves out and the camera's settings
    f.left_out = state.camera.parts;
    f.weather = state.theme.has(style::theme_flag::weather);
    f.night = state.theme.has(style::theme_flag::night);
    f.wet = state.theme.has(style::theme_flag::wet);
    f.engine = state.camera.has(style::camera_flag::engine_mode) && state.placed.has_value();
    f.grounded = state.grounded;
    f.radius = 0;
    f.ground_r = view::default_ground_r;
    f.target_x = 0;
    f.target_z = 0;
    if (state.placed) {
        if (const auto r = state.placed->number("radius")) f.radius = *r;
        if (const auto g = state.placed->number("ground_r")) f.ground_r = *g;
        const view::Vec3 t = state.placed->camera().target;
        f.target_x = t.x;
        f.target_z = t.z;
    }
    if (f.radius == 0) f.engine = false;
    // the ground shadows: `if not night and L[1] > 0` (and the region's no_shadows, per tile), toward the moment's sun
    const sun::Sun light = sun::bucket_of(state.theme).sun;
    f.sun_x = light.x;
    f.sun_y = light.y;
    f.sun_z = light.z;
    f.casting = !f.night && light.y > 0 && !f.out(style::camera_part::building_shadows);
    // draw_over's park shadows: `sun = not night and L[1] > 0.05`, toward the moment's own sun
    f.light = state.theme.sun_vector;
    f.park_sun = !f.night && f.light[1] > 0.05 && !f.out(style::camera_part::park_shadows);
    f.planted = state.palette == nullptr || !state.palette->has(style::palette_flag::no_guesses);
    f.plain_roofs = !f.planted;
    // the tiles the cover draws, the visible cells of each together
    f.tiles.clear();
    f.tile_plates.clear();
    // where the world draws beyond 18 km (ENGINE.md step 5), the plate under each wanted tile's box alone, placed by
    // the tile drawing it, so the countries' cover and the world's meet at tile edges and never inside a tile
    f.world = state.world != nullptr;
    const bool tile_plates = f.world && !f.out(style::camera_part::ground);
    if (state.cover != nullptr) {
        for (const scene::CoverTile& c : state.cover->with_under()) {
            if (c.drawn == nullptr || me >= c.drawn->passes.size()) continue;
            const scene::PassTile& p = c.drawn->passes[me];
            const auto* g = p.cpu_as<geo::GroundTile>();
            if (g == nullptr) continue;
            // a tile drawing itself answers for all its cells (the renders' margin tests decide, not the frame's
            // visibility: they draw what lies up to 900 px beyond it, the tram tracks and the bridges' lines
            // wherever they are ahead); a stand-in ancestor for its wanted tile's cells alone, and one kept under a
            // tile fading in for its cells under it (the fading tile's plate is its own)
            const std::uint64_t cells = !c.under && c.drawn->key == c.key ? ~std::uint64_t{0} : c.cells;
            const auto it = std::ranges::find(f.tiles, c.drawn, &DrawnTile::tile);
            if (tile_plates && !c.under) {
                if (const auto plate = tile_plate(c, static_cast<std::uint32_t>(it - f.tiles.begin()))) {
                    f.tile_plates.push_back(*plate);
                }
            }
            if (it != f.tiles.end()) {
                it->cells |= cells;
                it->under = it->under && c.under;
                continue;
            }
            shaders::TilePlace place = c.place;
#if defined(ATLAS_TESTS)
            // (a test's fade on every tile: its place's scale.w, which the vertex stage reads; and under it, where the
            // test says, the tile's own copy as the cover keeps a tile under one fading in)
            if (fade_every_) {
                if (fade_over_itself_) {
                    f.tiles.push_back({.tile = c.drawn,
                                       .pass = &p,
                                       .ground = g,
                                       .cells = cells,
                                       .place = c.place,
                                       .sun = c.sun,
                                       .sun_base = c.sun_base,
                                       .sun_weight = c.sun_weight,
                                       .fade = c.place.scale.w,
                                       .under = true});
                }
                place.scale.w = *fade_every_;
            }
#endif
            f.tiles.push_back({.tile = c.drawn,
                               .pass = &p,
                               .ground = g,
                               .cells = cells,
                               .place = place,
                               .sun = c.sun,
                               .sun_base = c.sun_base,
                               .sun_weight = c.sun_weight,
                               .fade = place.scale.w,
                               .under = c.under});
        }
    }
    // the settled streets' marks, in the app's map where a tile fades in (record_fading_fills' tiles)
    f.marks = f.grounded && !f.out(style::camera_part::ground) &&
              std::ranges::any_of(f.tiles, [](const DrawnTile& t) { return t.fade < 1.0F && t.pass->ranges[0]; });
#if defined(ATLAS_TESTS)
    f.marks = f.marks && marks_; // draw_marks(false)
#endif
    // The plate under every window drawn: the renders' plate is GR about the frame's origin, which for a frame cell's
    // windows is the cell's centre, kilometres off, and windows carry the city past the renders' radius; so where
    // windows are drawn the plate reaches each of them whole (frames without windows keep the renders' plate).
    for (const DrawnTile& t : f.tiles) {
        if (t.tile->kind != tiles::PackKind::window) continue;
        const double x = static_cast<double>(t.place.offset.x) + cam.eye().x; // the tile's south-west corner
        const double z = static_cast<double>(t.place.offset.z) + cam.eye().z;
        f.ground_r = pymath::max(f.ground_r, pymath::max(std::abs(x), std::abs(z)) + window_side);
    }
    // Each tile's camera in its own frame: a neighbouring frame cell's tiles hold their frame's metres, about an origin
    // 24 km off the frame drawn's, and decided with the frame drawn's camera they were judged from far off (a far
    // view's big roads' lines 253 px wide from a point behind the eye, 0.7 G fragments a frame at Alkmaar).
    f.cams.clear();
    for (DrawnTile& t : f.tiles) {
        if (!state.ground_frame || t.tile->frame == *state.ground_frame) {
            t.cam = &cam;
            continue;
        }
        const auto it = std::ranges::find(f.cams, t.tile->frame, [](const auto& c) { return c.first; });
        if (it != f.cams.end()) {
            t.cam = it->second.get();
            continue;
        }
        view::CameraSpec spec = cam.spec();
        spec.target = view::convert(*state.ground_frame, t.tile->frame, spec.target);
        t.cam = f.cams.emplace_back(t.tile->frame, std::make_shared<const view::Camera>(spec)).second.get();
    }
    // each drawn tile's fills and strokes as the loops read them, made as it lands
    ++hot_frames_;
    for (DrawnTile& t : f.tiles) {
        TileHot* hot = nullptr;
        for (const std::unique_ptr<TileHot>& h : hots_) {
            if (h->ground == t.ground && !h->held.expired()) hot = h.get();
        }
        if (hot == nullptr) {
            hot = hots_.emplace_back(std::make_unique<TileHot>()).get();
            hot->ground = t.ground;
            hot->held = t.pass->cpu;
            hot->fills.reserve(t.ground->fills.size());
            for (const geo::Fill& e : t.ground->fills) {
                hot->fills.push_back({.order = e.order,
                                      .with = e.with.value_or(no_fill),
                                      .group = e.group,
                                      .kind = e.kind,
                                      .cell = e.cell,
                                      .points = e.count > 0,
                                      .line = e.line_count > 0,
                                      .core = e.core,
                                      .shown = e.shown});
            }
            hot->strokes.reserve(t.ground->strokes.size());
            for (const geo::Stroke& e : t.ground->strokes) hot->strokes.push_back({.order = e.order, .group = e.group});
        }
        hot->drawn = hot_frames_;
        t.hot = hot;
    }
    std::erase_if(hots_,
                  [&](const std::unique_ptr<TileHot>& h) { return h->held.expired() || h->drawn + 8 < hot_frames_; });
    std::uint32_t fills = 0;
    std::uint32_t strokes = 0;
    std::uint32_t shadows = 0;
    for (DrawnTile& t : f.tiles) {
        t.decisions = fills;
        t.strokes = strokes;
        t.shadows = shadows;
        fills += static_cast<std::uint32_t>(t.ground->fills.size());
        strokes += static_cast<std::uint32_t>(t.ground->strokes.size());
        shadows += static_cast<std::uint32_t>(t.ground->shadows.size());
    }
    // At rest the decisions are made once for a camera (frames at rest draw again only as tiles land and fade, or as
    // the water moves): a tile decided at this camera with these cells keeps its decisions.
    const DecisionKey key = key_of(cam, f);
    const bool keep = f.exact && keep_ && key == key_;
    key_ = key;
    keep_ = f.exact;
    auto find = [&](const DrawnTile& t) -> TileDecisions* {
        for (const std::unique_ptr<TileDecisions>& d : decisions_) {
            if (d->ground.get() == t.ground && d->cells == t.cells) return d.get();
        }
        return nullptr;
    };
    bool same = keep && last_tiles_.size() == f.tiles.size() && last_suns_.size() == f.tiles.size();
    const auto sun_of = [](const DrawnTile& t) -> const void* {
        return t.sun && t.sun->now != nullptr ? t.sun->now.get() : nullptr;
    };
    for (std::size_t i = 0; same && i < f.tiles.size(); ++i) {
        same = last_tiles_[i].first == f.tiles[i].ground && last_tiles_[i].second == f.tiles[i].cells &&
               last_suns_[i] == sun_of(f.tiles[i]);
    }
    last_tiles_.clear();
    last_suns_.clear();
    for (const DrawnTile& t : f.tiles) {
        last_tiles_.emplace_back(t.ground, t.cells);
        last_suns_.push_back(sun_of(t));
    }
    // (the night's light by the maps moves on its own: a bake done, the moment's open places)
    same = same && !light_due(state);
    if (same) {
        // the same camera over the same tiles: every decision and slot as the last frame's, but the quays' faces where
        // what their colours are made of moved (the palette's quay walls, the moment's light), decided again and laid
        // out again where they are not as many
        for (DrawnTile& t : f.tiles) t.decided = find(t);
        f.kept = true;
        if (quays_moment(state) == quays_made_) return false;
        const std::size_t faces = f.quays.size();
        decide_quays(state);
        return f.quays.size() != faces;
    }
    // the kept decisions this frame uses, then the others decided (into what is not kept)
    for (const std::unique_ptr<TileDecisions>& d : decisions_) {
        d->used = false;
        if (!keep) d->ground.reset();
    }
    std::vector<DrawnTile*> missing;
    for (DrawnTile& t : f.tiles) {
        TileDecisions* d = keep ? find(t) : nullptr;
        if (d != nullptr) {
            d->used = true;
            t.decided = d;
        } else {
            missing.push_back(&t);
        }
    }
    std::size_t spare = 0;
    std::vector<std::pair<const DrawnTile*, TileDecisions*>> deciding;
    for (DrawnTile* t : missing) {
        while (spare < decisions_.size() && decisions_[spare]->used) ++spare;
        if (spare == decisions_.size()) decisions_.push_back(std::make_unique<TileDecisions>());
        TileDecisions& d = *decisions_[spare];
        d.used = true;
        d.ground = f.exact ? t->pass->cpu : nullptr;
        d.cells = t->cells;
        t->decided = &d;
        deciding.emplace_back(t, &d);
    }
    decide_tiles(deciding);
    // what no drawn tile uses lets its ground go
    for (const std::unique_ptr<TileDecisions>& d : decisions_) {
        if (!d->used) d->ground.reset();
    }
    // the tiles' decisions in the frame's
    f.drawn.assign(fills, 0);
    f.stroke_drawn.assign(strokes, 0);
    f.stroke_width.assign(strokes, 0.0);
    f.shadow_drawn.assign(shadows, 0);
    f.shadows = false;
    f.woods = false;
    for (const DrawnTile& t : f.tiles) {
        std::ranges::copy(t.decided->drawn, f.drawn.begin() + t.decisions);
        std::ranges::copy(t.decided->stroke_drawn, f.stroke_drawn.begin() + t.strokes);
        std::ranges::copy(t.decided->stroke_width, f.stroke_width.begin() + t.strokes);
        std::ranges::copy(t.decided->shadow_drawn, f.shadow_drawn.begin() + t.shadows);
        // the casters' shadows, then the woods' (a union of their own)
        const std::span<const std::uint8_t> bits(t.decided->shadow_drawn);
        const std::size_t casters = std::min<std::size_t>(bits.size(), t.ground->woods_first());
        f.shadows = f.shadows || std::ranges::find(bits.first(casters), std::uint8_t{1}) != bits.first(casters).end();
        f.woods = f.woods || std::ranges::find(bits.subspan(casters), std::uint8_t{1}) != bits.subspan(casters).end();
    }
    decide_tracks();
    decide_quays(state);
    // the land kinds in the order of their first drawn ring in S['land'] (draw_under's OrderedDict), across the
    // scenes drawn by their elements' order (regions.py's sort: the draw order, then the area, then data order); the
    // canopy
    rank_across_scenes();
    f.kind_rank.fill(-1);
    // a ring's place: its element's order key, its pack's ordinal, its scene's order
    using RingPlace = std::tuple<geo::OrderKey, std::uint32_t, std::uint32_t>;
    std::array<RingPlace, geo::group::land_kinds> first_ring{};
    std::array<bool, geo::group::land_kinds> seen{};
    f.canopy = false;
    for (std::size_t ti = 0; ti < f.tiles.size(); ++ti) {
        const DrawnTile& t = f.tiles[ti];
        const geo::GroundTile& g = *t.ground;
        const std::span<const HotFill> hot(t.hot->fills);
        for (std::uint32_t i = 0; i < hot.size(); ++i) {
            if ((f.drawn[t.decisions + i] & drawn_bit::street) == 0) continue;
            const HotFill& fill = hot[i];
            if (fill.kind == geo::FillKind::land) {
                const std::uint32_t k = fill.group - geo::group::land;
                const RingPlace place = f.mixed ? RingPlace{g.fills[i].key, pack_ordinals_[ti], fill.order}
                                                : RingPlace{geo::OrderKey{}, 0U, fill.order};
                if (!seen[k] || place < first_ring[k]) {
                    first_ring[k] = place;
                    seen[k] = true;
                }
            }
            if (fill.kind == geo::FillKind::canopy) f.canopy = true;
        }
    }
    std::array<std::uint32_t, geo::group::land_kinds> kinds{};
    std::uint32_t nk = 0;
    for (std::uint32_t k = 0; k < geo::group::land_kinds; ++k) {
        if (seen[k]) kinds[nk++] = k;
    }
    std::sort(kinds.begin(), kinds.begin() + nk,
              [&](std::uint32_t a, std::uint32_t b) { return first_ring[a] < first_ring[b]; });
    for (std::uint32_t r = 0; r < nk; ++r) f.kind_rank[kinds[r]] = static_cast<std::int32_t>(r);
    decide_water(cam);
    decide_reflections(state);
    decide_glitter(cam, state);
    decide_rings(cam, state);
    decide_wind_glints(cam, state);
    decide_sky(cam, state);
    decide_lit(cam);
    decide_light(state);
    decide_pools();
    // the plate: gp(rect(-GR, GR, -GR, GR), th['ground']) at 0, margin 900, its area over 0.2
    const double gr = f.ground_r;
    const std::array<geo::P2, 4> rect{
        {{.x = -gr, .z = -gr}, {.x = gr, .z = -gr}, {.x = gr, .z = gr}, {.x = -gr, .z = gr}}};
    const ProjectedPoly p = project_poly(cam, rect, 0.0, 900, cam_, sp_);
    // (where the world draws beyond 18 km, ENGINE.md step 5, its land under everything is the plate's colour and the
    // sea lies in it: no plate over it)
    f.plate = p.points >= 3 && p.inside && (std::abs(p.sum) / 2) > 0.2 && !f.out(style::camera_part::ground) &&
              state.world == nullptr;
#if defined(ATLAS_TESTS)
    if (only_setts_) {
        // the tests' look at the sett roads' courses: nothing else
        std::ranges::fill(f.drawn, std::uint8_t{0});
        std::ranges::fill(f.shadow_drawn, std::uint8_t{0});
        f.plate = false;
        f.tile_plates.clear();
        f.water = false;
        f.canopy = false;
        f.shadows = false;
        f.woods = false;
        f.track_shadows.clear();
        f.quays.clear();
        for (const DrawnTile& t : f.tiles) {
            for (std::uint32_t i = 0; i < t.ground->strokes.size(); ++i) {
                if (t.ground->strokes[i].kind != geo::StrokeKind::setts) f.stroke_drawn[t.strokes + i] = 0;
            }
        }
    }
    if ((left_out_fills_ | left_out_under_ | left_out_fading_) != 0U) {
        // the tests' look without some kinds of fill: theirs not drawn (and those a test's copy kept under, or the
        // copy fading in over it, leaves out: leave_out_of_copies)
        for (const DrawnTile& t : f.tiles) {
            const std::uint32_t left_out =
                left_out_fills_ | (fade_over_itself_ ? (t.under ? left_out_under_ : left_out_fading_) : 0U);
            if (left_out == 0U) continue;
            const std::span<const HotFill> hot(t.hot->fills);
            for (std::uint32_t i = 0; i < hot.size(); ++i) {
                if (((left_out >> static_cast<std::uint32_t>(hot[i].kind)) & 1U) != 0U) f.drawn[t.decisions + i] = 0;
            }
        }
    }
#endif
    return true;
}

Team& Ground::team() {
    if (team_ == nullptr) {
        // beside the render thread (this one: the helpers take its priority), three at most
        team_ = std::make_unique<Team>(std::clamp(std::thread::hardware_concurrency(), 1U, 4U) - 1);
        poly_.resize(team_->takers());
        told_ = false;
    }
    // the render thread's hint session takes the helpers in, as their first work comes
    if (!told_ && render_threads_ != nullptr) {
        render_threads_->took(team_->threads());
        told_ = true;
    }
    return *team_;
}

#if defined(ATLAS_TESTS)
void Ground::decide_on(unsigned helpers) {
    team_ = std::make_unique<Team>(helpers);
    poly_.resize(team_->takers());
    told_ = false;
}
#endif

void Ground::decide_tiles(std::span<const std::pair<const DrawnTile*, TileDecisions*>> tiles) {
    Team& team = this->team();
    // the largest first, so that the last ones taken are short
    std::vector<std::pair<const DrawnTile*, TileDecisions*>> order(tiles.begin(), tiles.end());
    const auto size = [](const std::pair<const DrawnTile*, TileDecisions*>& p) {
        const geo::GroundTile& g = *p.first->ground;
        return g.fills.size() + g.strokes.size();
    };
    std::ranges::stable_sort(order, [&](const auto& a, const auto& b) { return size(a) > size(b); });
    helped_ms_ += team.run(order.size(), [&](std::size_t i, unsigned taker) {
        const DrawnTile& t = *order[i].first;
        decide_tile(*t.cam, t, *order[i].second, poly_[taker]);
    });
}

void Ground::decide_tile(const view::Camera& cam, const DrawnTile& t, TileDecisions& d, PolyScratch& s) const {
    const GroundFrame& f = frame_;
    const geo::GroundTile& g = *t.ground;
    d.drawn.assign(g.fills.size(), 0);
    d.water.clear();
    // the visible cells first, whole: a cell beyond the margin drops its fills, a cell inside the frame or within its
    // fills' margins keeps them from the margin test (the area test still decides each at rest); where a cell is
    // neither, its core inside or within keeps the fills in it from the test likewise (a core beyond the margin drops
    // none: its test leaves no room for the rounding of each fill's own)
    std::array<Box, geo::max_cells> cells{};
    std::array<Box, geo::max_cells> cores{};
    for (std::size_t c = 0; c < geo::max_cells; ++c) {
        cells[c] = ((t.cells >> c) & 1U) != 0 ? cell_test(cam, g.cells[c]) : Box::outside;
        const Box core = cells[c] == Box::unknown ? cell_test(cam, g.cores[c]) : cells[c];
        cores[c] = cells[c] == Box::unknown && core == Box::outside ? Box::unknown : core;
    }
    const std::span<const HotFill> hot(t.hot->fills);
    for (std::uint32_t i = 0; i < hot.size(); ++i) {
        const HotFill& h = hot[i];
        // a fill one map alone draws (Fill::shown): a line's renders' copy or its mitred one, a way's cap
        if (h.shown != geo::Shown::both && (h.shown == geo::Shown::app) != f.grounded) continue;
        if (h.kind == geo::FillKind::water) {
            if (f.out(style::camera_part::water)) continue; // the map leaves the water out
            // every piece of a ring counts for its ring, in a visible cell or not (the port decides the ring whole)
            if (g.fills[i].hole && !f.weather) continue; // without weather the islands are not drawn
            d.water.push_back(view_water(cam, g, i, s));
            continue;
        }
        // the canopy, and every other fill (the ground's own), unless the map leaves them out
        const bool canopy = h.kind == geo::FillKind::canopy;
        if (f.out(canopy ? style::camera_part::canopy : style::camera_part::ground)) continue;
        const Box cell = h.cell < geo::max_cells ? cells[h.cell] : Box::outside;
        if (cell == Box::outside) continue; // (and a cell the cover does not show)
        if (canopy && f.night) continue;    // the canopy by day only
        // draw_over's radius cut, in engine mode
        if (f.engine && h.line) {
            const geo::Fill& fill = g.fills[i];
            if (!near_line(f, std::span(g.points).subspan(fill.line, fill.line_count), fill.near)) continue;
        }
        bool drawn = false;
        // what the margin test is known to say of it: its cell's, else its core's (a fill without points lies in
        // neither's box)
        const Box known = cell == Box::unknown && h.core ? cores[h.cell] : cell;
        const bool tested = known == Box::unknown || (known == Box::within && !h.points);
        if (tested && box_test(cam, g.fills[i], g.fills[i].y, g.fills[i].margin) == Box::outside) {
            drawn = false;
        } else if (!f.exact) {
            drawn = true; // moving: what the box keeps is drawn
        } else {
            const geo::Fill& fill = g.fills[i];
            const ProjectedPoly p =
                project_poly(cam, std::span(g.points).subspan(fill.first, fill.count), fill.y, fill.margin, s.cs, s.sp);
            drawn = p.points >= 3 && p.inside && (std::abs(p.sum) / 2) > fill.min_area;
        }
        // a runway's threshold bars only with its pavement (the fill they belong to comes before them)
        if (drawn && h.with != no_fill && (d.drawn[h.with] & drawn_bit::street) == 0) drawn = false;
        if (drawn) d.drawn[i] = drawn_bit::street;
    }
    decide_strokes(cam, t, d);
    decide_shadows(t, d);
    decide_woods(cam, t, d);
}

void Ground::lay_out() {
    GroundFrame& f = frame_;
    f.used.fill(false);
    f.base.fill(0);
    f.stride.fill(0);
    f.tail.fill(false);
    if (!f.valid) {
        f.slots = 0;
        f.tail_slots = 0;
        return;
    }
    // each group's least and greatest order among what is drawn
    std::array<std::uint32_t, geo::group::count> lo{};
    std::array<std::uint32_t, geo::group::count> hi{};
    lo.fill(std::numeric_limits<std::uint32_t>::max());
    auto use = [&](std::uint16_t g, std::uint32_t order) {
        f.used[g] = true;
        lo[g] = std::min(lo[g], order);
        hi[g] = std::max(hi[g], order);
    };
    for (const DrawnTile& t : f.tiles) {
        const std::span<const HotFill> fills(t.hot->fills);
        for (std::uint32_t i = 0; i < fills.size(); ++i) {
            if ((f.drawn[t.decisions + i] & drawn_bit::street) == 0) continue;
            const HotFill& fill = fills[i];
            if (fill.kind == geo::FillKind::water) continue;
            use(fill.group, f.mixed ? f.fill_rank[t.decisions + i] : fill.order);
        }
        const std::span<const HotStroke> strokes(t.hot->strokes);
        for (std::uint32_t i = 0; i < strokes.size(); ++i) {
            if (f.stroke_drawn[t.strokes + i] == 0) continue;
            use(strokes[i].group, f.mixed ? f.stroke_rank[t.strokes + i] : strokes[i].order);
        }
    }
    // draw_over's park shadows: the woods' union first, then each track's shadows' paths
    if (f.woods) use(geo::group::over + 4, 0);
    if (!f.track_shadows.empty()) {
        use(geo::group::over + 4, 1);
        use(geo::group::over + 4, static_cast<std::uint32_t>(f.track_shadows.size()));
    }
    use(geo::group::sky, 0);
    if (f.plate || !f.tile_plates.empty()) use(geo::group::plate, 0);
    if (f.water) use(geo::group::water, 0);
    if (!f.reflections.empty()) {
        use(geo::group::reflection, 0);
        use(geo::group::reflection, static_cast<std::uint32_t>(f.reflections.size() - 1));
    }
    if (f.water && f.weather) use(geo::group::water_top, 0);
    if (f.shadows) use(geo::group::shadow, 0);
    // the groups in the renders' order: each takes (greatest - least + 1) · stride slots
    std::int64_t cursor = 0;
    auto place = [&](std::uint16_t g) {
        if (!f.used[g]) return;
        const std::uint32_t stride = geo::stride_of(g);
        f.stride[g] = stride;
        f.base[g] = cursor - (static_cast<std::int64_t>(lo[g]) * stride);
        cursor += (static_cast<std::int64_t>(hi[g]) - lo[g] + 1) * stride;
    };
    place(geo::group::sky);
    place(geo::group::plate);
    // the land kinds by rank, a slot each (every ring of a kind is one path), then the canopy's one path
    std::array<std::uint16_t, geo::group::land_kinds> by_rank{};
    std::uint32_t kinds = 0;
    for (std::uint32_t k = 0; k < geo::group::land_kinds; ++k) {
        if (f.kind_rank[k] >= 0) {
            by_rank[static_cast<std::uint32_t>(f.kind_rank[k])] = static_cast<std::uint16_t>(k);
            ++kinds;
        }
    }
    for (std::uint32_t r = 0; r < kinds; ++r) {
        const auto g = static_cast<std::uint16_t>(geo::group::land + by_rank[r]);
        f.used[g] = true;
        f.stride[g] = 0;
        f.base[g] = cursor++;
    }
    if (f.used[geo::group::canopy]) {
        f.stride[geo::group::canopy] = 0;
        f.base[geo::group::canopy] = cursor++;
    }
    place(geo::group::water);
    place(geo::group::reflection);
    place(geo::group::water_top);
    place(geo::group::area);
    for (std::uint16_t c = 0; c < 16; ++c) place(static_cast<std::uint16_t>(geo::group::road + c));
    for (std::uint16_t c = 0; c < 8; ++c) place(static_cast<std::uint16_t>(geo::group::over + c));
    for (std::uint16_t c = 0; c < 8; ++c) place(static_cast<std::uint16_t>(geo::group::marks + c));
    // Over the marks lie the canal names (passes/GroundText.cpp: the next pass's slot), then the shadows: the tail,
    // laid out after every pass's ground (frame::Pass::ground_tail_slots).
    const std::int64_t head = std::min<std::int64_t>(cursor, shaders::PAINTER_SLOTS / 2);
    cursor = 0;
    f.tail[geo::group::shadow] = f.used[geo::group::shadow];
    place(geo::group::shadow);
    // then the quay walls (render's quay_svg, after the shadows), an element a slot
    if (!f.quays.empty()) {
        use(geo::group::quay, 0);
        use(geo::group::quay, static_cast<std::uint32_t>(f.quays.size() - 1));
        f.tail[geo::group::quay] = true;
        place(geo::group::quay);
    }
    // then the night's light on the ground (render's pools, after the quay walls): the lit streets, the lamps' pools
    if (!f.lamp_pools.empty() || !f.lit_runs.empty()) {
        use(geo::group::pools, 0);
        f.tail[geo::group::pools] = true;
        place(geo::group::pools);
    }
    f.slots = static_cast<std::uint32_t>(head);
    f.tail_slots = static_cast<std::uint32_t>(std::min<std::int64_t>(cursor, (shaders::PAINTER_SLOTS / 2) - head));
}

// ---------------------------------------------------------------- the GPU

gpu::Result<void> Ground::prepare(const frame::PassContext& context) {
    release();
    return make_pipelines(context);
}

void Ground::release() noexcept {
    release_targets();
    pipelines_.reset();
    words_.reset();
}

void Ground::release_targets() noexcept {
    drew_soft_ = false;
    drew_ripple_ = false;
    ripple_key_.clear();
    ripple_next_.reset();
    ripple_stale_ = true;
    drew_glow_ = false;
    glow_key_.clear();
    glow_next_.reset();
    glow_stale_ = true;
    if (!pipelines_) return;
    Pipelines& p = *pipelines_;
    if (p.soft) release_soft_targets(*p.soft);
    if (p.ripple) release_ripple_targets(*p.ripple);
    if (p.glow) release_glow_targets(*p.glow);
}

gpu::Result<void> Ground::prepare_targets(const frame::PassContext& context) {
    if (!pipelines_) return {};
    Pipelines& p = *pipelines_;
    // A part a refusal set aside tries again with the rest: its objects were kept for this (set_aside).
    if (p.soft_aside) p.soft = std::move(p.soft_aside);
    if (p.ripple_aside) p.ripple = std::move(p.ripple_aside);
    if (p.glow_aside) p.glow = std::move(p.glow_aside);
    if (p.soft) {
        if (auto made = make_soft_targets(context, p); !made) {
            log::warn("vk ground: the soft shadows: {}; the shadows are drawn sharp until the next size",
                      made.error().text());
            set_aside(p.soft, p.soft_aside, release_soft_targets);
        }
    }
    if (p.ripple) {
        if (auto made = make_ripple_targets(context, p); !made) {
            log::warn("vk ground: the ripple: {}; the reflections are drawn without it until the next size",
                      made.error().text());
            set_aside(p.ripple, p.ripple_aside, release_ripple_targets);
        }
    }
    if (p.glow) {
        if (auto made = make_glow_targets(context, p); !made) {
            log::warn("vk ground: the lit streets: {}; they are drawn without their glow until the next size",
                      made.error().text());
            set_aside(p.glow, p.glow_aside, release_glow_targets);
        }
    }
    return {};
}

gpu::Result<void> Ground::make_pipelines(const frame::PassContext& context) {
    auto p = std::make_unique<Pipelines>();
    p->device = &context.device;
    const vk::raii::Device& d = context.device.handle();
    ATLAS_GPU_LET(module, frame::make_module(context, "ground_ground", spirv::ground_ground));
    p->module = std::move(module);
    // set 2: the frame's words (one set per frame slot, each its own buffer); the soft shadows' compute stages read
    // them too
    constexpr vk::ShaderStageFlags stages =
        vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute;
    const std::array bindings{gpu::Binding{.slot = 0, .type = vk::DescriptorType::eStorageBuffer, .stages = stages}};
    ATLAS_GPU_LET(set_layout, gpu::make_set_layout(d, bindings));
    p->set_layout = std::move(set_layout);
    const std::array<std::span<const gpu::Binding>, 1> kinds{bindings};
    ATLAS_GPU_LET(pool, gpu::make_pool(d, kinds, 2));
    p->pool = std::move(pool);
    for (vk::raii::DescriptorSet& s : p->sets) {
        ATLAS_GPU_LET(set, gpu::allocate_set(d, p->pool, p->set_layout));
        s = std::move(set);
    }
    // set 3, a set a frame slot: the soft shadows' grid, their blurred mask, and the grid as words for the compute
    // stages, the slot's own (Shadows.cpp); the ripple's two buffers, which its composite reads (Ripple.cpp); the
    // glow's result and the lit streets' two layers, which theirs reads (LitGlow.cpp); the light maps' blocks, which
    // their draw reads (LightMap.cpp)
    const std::array soft_bindings{
        gpu::Binding{.slot = 0, .type = vk::DescriptorType::eStorageBuffer, .stages = stages},
        gpu::Binding{
            .slot = 1, .type = vk::DescriptorType::eStorageBuffer, .stages = vk::ShaderStageFlagBits::eFragment},
        gpu::Binding{
            .slot = 2, .type = vk::DescriptorType::eStorageBuffer, .stages = vk::ShaderStageFlagBits::eCompute},
        gpu::Binding{
            .slot = 3, .type = vk::DescriptorType::eStorageBuffer, .stages = vk::ShaderStageFlagBits::eFragment},
        gpu::Binding{
            .slot = 4, .type = vk::DescriptorType::eStorageBuffer, .stages = vk::ShaderStageFlagBits::eFragment},
        gpu::Binding{
            .slot = 5, .type = vk::DescriptorType::eStorageBuffer, .stages = vk::ShaderStageFlagBits::eFragment},
        gpu::Binding{
            .slot = 6, .type = vk::DescriptorType::eSampledImage, .stages = vk::ShaderStageFlagBits::eFragment},
        gpu::Binding{
            .slot = 7, .type = vk::DescriptorType::eSampledImage, .stages = vk::ShaderStageFlagBits::eFragment},
        gpu::Binding{
            .slot = 8, .type = vk::DescriptorType::eStorageBuffer, .stages = vk::ShaderStageFlagBits::eFragment}};
    ATLAS_GPU_LET(soft_layout, gpu::make_set_layout(d, soft_bindings));
    p->soft_set_layout = std::move(soft_layout);
    const std::array<std::span<const gpu::Binding>, 1> soft_kinds{soft_bindings};
    ATLAS_GPU_LET(soft_pool, gpu::make_pool(d, soft_kinds, static_cast<std::uint32_t>(p->soft_sets.size())));
    p->soft_pool = std::move(soft_pool);
    for (vk::raii::DescriptorSet& s : p->soft_sets) {
        ATLAS_GPU_LET(set, gpu::allocate_set(d, p->soft_pool, p->soft_set_layout));
        s = std::move(set);
    }
    const std::array<vk::DescriptorSetLayout, 2> extra{*p->set_layout, *p->soft_set_layout};
    ATLAS_GPU_LET(layout, context.layout.make_layout(extra));
    p->layout = std::move(layout);
    ATLAS_GPU_CHECK(make_fill_pipelines(context, *p));
    ATLAS_GPU_CHECK(make_water_pipelines(context, *p));
    ATLAS_GPU_CHECK(make_sky_pipelines(context, *p));
    ATLAS_GPU_CHECK(make_pool_pipelines(context, *p));
    ATLAS_GPU_CHECK(make_light_pipelines(context, *p));
    ATLAS_GPU_CHECK(make_line_pipelines(context, *p));
    ATLAS_GPU_CHECK(make_shadow_pipelines(context, *p));
    // the ripple, but in the owner mode (its map draws no reflections' colours); where the device cannot make it, the
    // reflections are drawn as they are
    if (!context.owners) {
        if (auto made = make_ripple(context, *p); !made) {
            log::warn("vk ground: the ripple: {}; the reflections are drawn without it", made.error().text());
            set_aside(p->ripple, p->ripple_aside, release_ripple_targets); // its targets refused: the next size's
        }
        // the lit streets likewise (they draw no owner)
        if (auto made = make_glow(context, *p); !made) {
            log::warn("vk ground: the lit streets: {}; they are drawn without their glow", made.error().text());
            set_aside(p->glow, p->glow_aside, release_glow_targets);
        }
    }
    pipelines_ = std::move(p);
    words_ = std::make_unique<Words>();
    return {};
}

namespace {

/// The scene subpass's blends: `b` on its colour attachment, the composite's untouched (the dynamic route at 1x).
void scene_blend(gpu::GraphicsDesc& d, const gpu::Blend& b) {
    d.blends[0] = b;
    for (std::uint32_t i = 1; i < d.target.colour_count && i < d.blends.size(); ++i)
        d.blends[i] = gpu::Blend::untouched();
}

} // namespace

gpu::GraphicsDesc ground_desc(const frame::PassContext& context, const Ground::Pipelines& p, std::string_view name,
                              const char* vertex, const char* fragment) {
    gpu::GraphicsDesc d{.label = {.name = name, .module = "ground_ground", .configuration = context.configuration},
                        .module = *p.module,
                        .vertex = vertex,
                        .fragment = fragment,
                        .layout = *p.layout,
                        .target = context.pass.scene_target()};
    scene_blend(d, gpu::Blend::opaque());
    return d;
}

void colour_off(gpu::GraphicsDesc& d) { scene_blend(d, gpu::Blend::untouched()); }

void translucent(gpu::GraphicsDesc& d) {
    scene_blend(d, gpu::Blend::over());
    d.depth_test = true;
    d.depth_write = false;
    d.depth_op = vk::CompareOp::eGreater;
}

void opaque_depth(gpu::GraphicsDesc& d) {
    d.depth_test = true;
    d.depth_write = true;
    d.depth_op = vk::CompareOp::eGreater;
}

gpu::Result<void> Ground::make_fill_pipelines(const frame::PassContext& context, Pipelines& p) const {
    // the fills: opaque, top first, at their painter depth
    gpu::GraphicsDesc fill = ground_desc(context, p, "ground fills", "fill_vs", "colour_fs");
    opaque_depth(fill);
    ATLAS_GPU_LET(f, frame::make_pipeline(context, fill, frame::Overdraw::opaque));
    p.fill = std::move(f);
    // the app's map's streets and big roads, after the land and the water (record_streets): over what lies under them
    // at their coverage, under the fills drawn over them already (their painter depth tested), and bottom first among
    // themselves without writing their depth (street_vs takes a run's triangles last first), so that a street's edge,
    // drawn at its share of its pixels, lies over the street under it and under the street over it whatever the
    // tiles' order; on a bridge over the water, off a bridge where the stencil holds no water at the street (its
    // count, or with weather w0's bit: record_water_count draws it first, and the water's plain draw keeps the count
    // for them; or the thin water's bit, where its count was left to the band). Their depth then by draws of their
    // own, the fills as they lie (fill_vs, no colour written), for what is drawn after them: as their opaque draws
    // wrote it.
    gpu::GraphicsDesc bridges = ground_desc(context, p, "ground bridges", "street_vs", "colour_over_fs");
    translucent(bridges);
    ATLAS_GPU_LET(fb, frame::make_pipeline(context, bridges, frame::Overdraw::translucent));
    p.fill_bridges = std::move(fb);
    gpu::GraphicsDesc streets = bridges;
    streets.label.name = "ground streets";
    streets.stencil_test = true;
    streets.stencil = {.failOp = vk::StencilOp::eKeep,
                       .passOp = vk::StencilOp::eKeep,
                       .depthFailOp = vk::StencilOp::eKeep,
                       .compareOp = vk::CompareOp::eEqual,
                       .compareMask =
                           ground_stencil::water_count | ground_stencil::water_w0 | ground_stencil::water_thin,
                       .writeMask = 0,
                       .reference = 0};
    ATLAS_GPU_LET(fs, frame::make_pipeline(context, streets, frame::Overdraw::translucent));
    p.fill_streets = std::move(fs);
    gpu::GraphicsDesc bridges_depth = ground_desc(context, p, "ground bridges' depth", "fill_vs", "colour_fs");
    colour_off(bridges_depth);
    opaque_depth(bridges_depth);
    ATLAS_GPU_LET(fbd, frame::make_pipeline(context, bridges_depth, frame::Overdraw::opaque));
    p.fill_bridges_depth = std::move(fbd);
    gpu::GraphicsDesc streets_depth = bridges_depth;
    streets_depth.label.name = "ground streets' depth";
    streets_depth.stencil_test = true;
    streets_depth.stencil = streets.stencil;
    ATLAS_GPU_LET(fsd, frame::make_pipeline(context, streets_depth, frame::Overdraw::opaque));
    p.fill_streets_depth = std::move(fsd);
    // in a frame where a tile fades in, the colour draws of the settled tiles' streets, bridges and big roads mark the
    // pixels they ink (ground_stencil::marks; colour_mark_fs: not those a ramp's outer half leaves without ink), which
    // the fading tiles' fills keep off: a street a tile fading in and the tile kept under it both hold is drawn once,
    // the settled tile's, where the two bands stacked (1 - (1 - c)(1 - f c) of a thin street's share c at fade f)
    gpu::GraphicsDesc bridges_marking = bridges;
    bridges_marking.label.name = "ground bridges marking";
    bridges_marking.fragment = "colour_mark_fs";
    bridges_marking.stencil_test = true;
    bridges_marking.stencil = {.failOp = vk::StencilOp::eKeep,
                               .passOp = vk::StencilOp::eReplace,
                               .depthFailOp = vk::StencilOp::eKeep,
                               .compareOp = vk::CompareOp::eAlways,
                               .compareMask = 0,
                               .writeMask = ground_stencil::marks,
                               .reference = ground_stencil::marks};
    ATLAS_GPU_LET(fbm, frame::make_pipeline(context, bridges_marking, frame::Overdraw::translucent));
    p.fill_bridges_marking = std::move(fbm);
    // (off a bridge the test as before: the marks' bit is not in its mask)
    gpu::GraphicsDesc streets_marking = streets;
    streets_marking.label.name = "ground streets marking";
    streets_marking.fragment = "colour_mark_fs";
    streets_marking.stencil.passOp = vk::StencilOp::eReplace;
    streets_marking.stencil.writeMask = ground_stencil::marks;
    streets_marking.stencil.reference = ground_stencil::marks;
    ATLAS_GPU_LET(fsm, frame::make_pipeline(context, streets_marking, frame::Overdraw::translucent));
    p.fill_streets_marking = std::move(fsm);
    // and the marks cleared over the frame after the fading tiles' fills, before the canopy's union takes the bit
    gpu::GraphicsDesc unmark = ground_desc(context, p, "ground marks end", "screen_vs", "flat_fs");
    colour_off(unmark);
    unmark.stencil_test = true;
    unmark.stencil = {.failOp = vk::StencilOp::eZero,
                      .passOp = vk::StencilOp::eZero,
                      .depthFailOp = vk::StencilOp::eZero,
                      .compareOp = vk::CompareOp::eAlways,
                      .compareMask = 0,
                      .writeMask = ground_stencil::marks,
                      .reference = 0};
    ATLAS_GPU_LET(me, frame::make_pipeline(context, unmark, frame::Overdraw::none));
    p.marks_end = std::move(me);
    // a tile's fills while it fades in (ENGINE.md's fades), over what lies under it, top first: each sample takes the
    // tile's topmost fill alone, at or above what is there (its ancestor's fill of the same place has its slot), at
    // the tile's fade, and keeps its depth for what is drawn over it; all of them kept off the settled streets' marks
    // (where none are drawn the bit is clear), so that where a street lies over a land fill the fading land does not
    // cover the settled band's outer parts while its own band is kept off
    gpu::GraphicsDesc fading = ground_desc(context, p, "ground fading fills", "fill_fading_vs", "colour_over_fs");
    scene_blend(fading, gpu::Blend::over());
    fading.depth_test = true;
    fading.depth_write = true;
    fading.depth_op = vk::CompareOp::eGreaterOrEqual;
    fading.stencil_test = true;
    fading.stencil = {.failOp = vk::StencilOp::eKeep,
                      .passOp = vk::StencilOp::eKeep,
                      .depthFailOp = vk::StencilOp::eKeep,
                      .compareOp = vk::CompareOp::eEqual,
                      .compareMask = ground_stencil::marks,
                      .writeMask = 0,
                      .reference = 0};
    ATLAS_GPU_LET(ff, frame::make_pipeline(context, fading, frame::Overdraw::translucent));
    p.fill_fading = std::move(ff);
    // and in the app's map its streets off a bridge, kept off the water as at rest where the stencil still says where
    // it is: with weather w0's bit stands through the opaque phase, while without weather the water's count is cleared
    // after the streets' draws, so there a fading street's edge may lie over the water until its fade ends; and off
    // the marks
    gpu::GraphicsDesc fading_streets = fading;
    fading_streets.label.name = "ground fading streets";
    fading_streets.stencil = streets.stencil;
    fading_streets.stencil.compareMask |= ground_stencil::marks;
    ATLAS_GPU_LET(ffs, frame::make_pipeline(context, fading_streets, frame::Overdraw::translucent));
    p.fill_fading_streets = std::move(ffs);
    gpu::GraphicsDesc plate = ground_desc(context, p, "ground plate", "plate_vs", "colour_fs");
    opaque_depth(plate);
    ATLAS_GPU_LET(pl, frame::make_pipeline(context, plate, frame::Overdraw::opaque));
    p.plate = std::move(pl);
    gpu::GraphicsDesc tile_plate = ground_desc(context, p, "ground tile plates", "tile_plate_vs", "colour_fs");
    opaque_depth(tile_plate);
    ATLAS_GPU_LET(tp, frame::make_pipeline(context, tile_plate, frame::Overdraw::opaque));
    p.tile_plate = std::move(tp);
    // the canopy: its rings' union in the stencil, then one composite at .55 where it is set, clearing it
    gpu::GraphicsDesc un = ground_desc(context, p, "ground canopy union", "fill_vs", "colour_fs");
    colour_off(un);
    un.stencil_test = true;
    un.stencil = {.failOp = vk::StencilOp::eKeep,
                  .passOp = vk::StencilOp::eReplace,
                  .depthFailOp = vk::StencilOp::eReplace,
                  .compareOp = vk::CompareOp::eAlways,
                  .compareMask = 0,
                  .writeMask = ground_stencil::canopy,
                  .reference = ground_stencil::canopy};
    ATLAS_GPU_LET(u, frame::make_pipeline(context, un, frame::Overdraw::none));
    p.canopy_union = std::move(u);
    gpu::GraphicsDesc co = ground_desc(context, p, "ground canopy composite", "screen_vs", "flat_fs");
    translucent(co);
    co.stencil_test = true;
    co.stencil = {.failOp = vk::StencilOp::eKeep,
                  .passOp = vk::StencilOp::eZero,
                  .depthFailOp = vk::StencilOp::eZero,
                  .compareOp = vk::CompareOp::eEqual,
                  .compareMask = ground_stencil::canopy,
                  .writeMask = ground_stencil::canopy,
                  .reference = ground_stencil::canopy};
    ATLAS_GPU_LET(c, frame::make_pipeline(context, co, frame::Overdraw::translucent));
    p.canopy_composite = std::move(c);
    // and through its filter, where the fields are bound in full mode
    gpu::GraphicsDesc cf = co;
    cf.label.name = "ground canopy filtered";
    cf.fragment = "canopy_fs";
    ATLAS_GPU_LET(filtered, frame::make_pipeline(context, cf, frame::Overdraw::translucent));
    p.canopy_filtered = std::move(filtered);
    // the quay walls' faces: opaque at their painter depth, their samples their own (the polygon dilated by its stroke)
    gpu::GraphicsDesc quay = ground_desc(context, p, "ground quays", "quay_vs", "quay_fs");
    opaque_depth(quay);
    ATLAS_GPU_LET(q, frame::make_pipeline(context, quay, frame::Overdraw::opaque));
    p.quay = std::move(q);
    return {};
}

void Ground::write_words(const frame::FrameState& state) {
    if (!state.view) return;
    Words& w = *words_;
    const GroundFrame& f = frame_;
    std::vector<std::uint32_t>& v = w.w;
    v.clear();
    // the tile table: every drawn tile, then the frame's own place (the plate's)
    w.tiles = 0;
    for (const DrawnTile& t : f.tiles) {
        const shaders::TilePlace& p = t.place;
        for (const float x :
             {p.offset.x, p.offset.y, p.offset.z, p.offset.w, p.scale.x, p.scale.y, p.scale.z, p.scale.w}) {
            v.push_back(bits_of(x));
        }
        const scene::HeapRange& g = t.pass->ranges[0];
        const scene::HeapRange& l = t.pass->ranges[1];
        const geo::GroundLayout& lay = t.ground->layout;
        v.push_back(g.offset / 4);
        v.push_back(lay.vertices.first);
        v.push_back(lay.fills.first);
        v.push_back(l.offset / 4);
        v.push_back(lay.lines_at.first);
        v.push_back(0); // the bits' words, below
        v.push_back(0);
        v.push_back(0);
        v.push_back(lay.shadow_points.first);
        v.push_back(lay.shadows.first);
        // the shadows the soft shadows' box measures: none where the shadows' draw draws none
        const bool casts = lay.shadow_draw.count != 0 && static_cast<bool>(g) && !t.ground->no_shadows;
        v.push_back(casts ? t.ground->woods_first() : 0U);
        v.push_back(0);
    }
    w.plate_tile = static_cast<std::uint32_t>(f.tiles.size());
    {
        const shaders::TilePlace p = state.view->tile_place({0.0, 0.0, 0.0}, 1.0, 1.0);
        for (const float x :
             {p.offset.x, p.offset.y, p.offset.z, p.offset.w, p.scale.x, p.scale.y, p.scale.z, p.scale.w}) {
            v.push_back(bits_of(x));
        }
        v.insert(v.end(), tile_words - 8, 0U);
    }
    // the tile plates, where the world draws
    w.tile_plates = static_cast<std::uint32_t>(v.size());
    for (const TilePlate& t : f.tile_plates) {
        v.push_back(t.tile);
        for (const float x : {t.x0, t.z0, t.x1, t.z1}) v.push_back(bits_of(x));
    }
    // the slot table: per group its absolute base (signed) and stride
    w.slots = static_cast<std::uint32_t>(v.size());
    for (std::size_t g = 0; g < geo::group::count; ++g) {
        const std::int64_t base =
            static_cast<std::int64_t>(f.tail[g] ? first_tail_slot() : first_ground_slot()) + f.base[g];
        v.push_back(static_cast<std::uint32_t>(static_cast<std::int32_t>(base)));
        v.push_back(f.stride[g]);
    }
    // the theme's colours the fills name: th['ground'], th['road'] (five times darker again at night), th['water']
    w.theme = static_cast<std::uint32_t>(v.size());
    const style::ThemeBlock& th = state.theme;
    auto rgba = [](const style::Rgb8& c) { return geo::Rgba{.r = c.r, .g = c.g, .b = c.b, .a = 255}; };
    const geo::Rgba road = f.night ? geo::darken(rgba(th.road), 0.2) : rgba(th.road);
    v.push_back(rgba(th.ground).packed());
    v.push_back(road.packed());
    v.push_back(rgba(th.water).packed());
    v.push_back(0); // the palette table's first word (write_palette)
    // each tile's bits: its fills drawn (at the street, for the water), its water pieces drawn at their level, its
    // shadows drawn
    for (std::size_t i = 0; i < f.tiles.size(); ++i) {
        const DrawnTile& t = f.tiles[i];
        const auto n = static_cast<std::uint32_t>(t.ground->fills.size());
        const std::uint32_t words = (n + 31) / 32;
        const auto street = static_cast<std::uint32_t>(v.size());
        v.insert(v.end(), std::size_t{words} * 2, 0U);
        const std::uint32_t level = street + words;
        for (std::uint32_t k = 0; k < n; ++k) {
            const std::uint8_t d = f.drawn[t.decisions + k];
            if ((d & drawn_bit::street) != 0) v[street + (k >> 5U)] |= 1U << (k & 31U);
            if ((d & drawn_bit::level) != 0) v[level + (k >> 5U)] |= 1U << (k & 31U);
        }
        const auto ns = static_cast<std::uint32_t>(t.ground->shadows.size());
        const auto shadows = static_cast<std::uint32_t>(v.size());
        v.insert(v.end(), std::size_t{(ns + 31) / 32}, 0U);
        for (std::uint32_t k = 0; k < ns; ++k) {
            if (f.shadow_drawn[t.shadows + k] != 0) v[shadows + (k >> 5U)] |= 1U << (k & 31U);
        }
        v[w.tiles + (i * tile_words) + 13] = street;
        v[w.tiles + (i * tile_words) + 14] = level;
        v[w.tiles + (i * tile_words) + 15] = shadows;
        // where the frame draws tiles of more than one scene, each fill's rank across them (else its heap order)
        if (f.mixed) {
            v[w.tiles + (i * tile_words) + 19] = static_cast<std::uint32_t>(v.size());
            v.insert(v.end(), f.fill_rank.begin() + t.decisions, f.fill_rank.begin() + t.decisions + n);
        }
    }
    // the lines' runs and segments
    write_lines(state, v, w.runs, w.instances);
    write_quays(v);
    write_reflections(v);
    write_glitter(v);
    write_rings(v);
    write_pools(v);
    write_light(v, state);
    write_lit(v, state);
    write_ripple(v, state);
    key_shadow_mask(v, state);
    write_wind_glints(v, state);
    write_clouds(v, state);
    write_canopy(v, state);
    write_palette(v, state);
    // into this frame slot's buffer (a frame slot's previous frame has finished: its buffer and set are free)
    const std::uint32_t slot = state.slot & 1U;
    Pipelines& p = *pipelines_;
    const std::size_t bytes = std::max<std::size_t>(v.size() * 4, 256);
    if (!p.buffers[slot] || p.buffers[slot].size() < bytes) {
        auto made =
            p.device->memory().buffer(bytes * 2, vk::BufferUsageFlagBits::eStorageBuffer, gpu::MemoryUse::upload);
        if (!made) {
            log::error("vk ground: the frame's words ({} bytes): {}", bytes * 2, made.error().text());
            w.ready = false;
            return;
        }
        p.buffers[slot] = std::move(*made);
        gpu::SetWriter(*p.sets[slot])
            .buffer(0, vk::DescriptorType::eStorageBuffer, p.buffers[slot].handle())
            .apply(p.device->handle());
    }
    std::memcpy(p.buffers[slot].bytes().data(), v.data(), v.size() * 4);
    p.buffers[slot].flush();
    w.slot = slot;
    w.ready = true;
}

#if defined(ATLAS_TESTS)
std::uint64_t Ground::words_hash() const noexcept {
    if (words_ == nullptr || !words_->ready) return 0;
    const Words& w = *words_;
    std::uint64_t h = 0xCBF2'9CE4'8422'2325ULL;
    const auto put = [&h](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            h ^= (v >> (8 * i)) & 0xFFU;
            h *= 0x100'0000'01B3ULL;
        }
    };
    const std::size_t table = frame_.tiles.size() * tile_words;
    for (std::size_t i = 0; i < w.w.size(); ++i) {
        // a tile's fills' and lines' heap offsets: its entry's words 8 and 11; a line's run (8 words, its tile the
        // first) names its points at its tile's lines' offset in its second, taken as their place in that range
        const std::size_t at = i - w.tiles;
        const bool heap = i >= w.tiles && at < table && (at % tile_words == 8 || at % tile_words == 11);
        std::uint32_t v = heap ? 0U : w.w[i];
        if (i >= w.runs && i < w.instances[0] && (i - w.runs) % 8 == 1 && w.w[i - 1] < frame_.tiles.size()) {
            v -= w.w[w.tiles + (std::size_t{w.w[i - 1]} * tile_words) + 11];
        }
        put(v);
    }
    const PixelBox& l = ripple_plan_.layer;
    for (const std::int32_t v : {l.x0, l.y0, l.x1, l.y1}) put(static_cast<std::uint32_t>(v));
    return h;
}
#endif

void Ground::update(const frame::FrameState& state) {
    frame_.thin_runs.clear();
    // where the ground lies, for the relief's light (frame::GroundReach): under everything where the world draws, else
    // the plate's square (the tiles' ground and the windows' lie on it), none where the ground is left out
    if (state.ground_reach != nullptr) {
        const bool drawn = frame_.valid && !frame_.out(style::camera_part::ground);
        *state.ground_reach = {.everywhere = drawn && frame_.world, .half_side = drawn ? frame_.ground_r : 0.0};
    }
    if (!frame_.valid) return;
    lay_designators(state);
    if (pipelines_ == nullptr || words_ == nullptr) return;
    write_words(state);
    cull_thin(state);
}

void Ground::lay_designators(const frame::FrameState& state) const {
    // (the names on the ground: unless the map leaves them out)
    if (state.ground_runs == nullptr || !state.view || frame_.out(style::camera_part::ground_text)) return;
    const view::Camera& cam = state.view->camera();
    text::Runway runway;
    for (const DrawnTile& t : frame_.tiles) {
        const geo::GroundTile& g = *t.ground;
        // in the frame's own metres: a tile still in another frame while the frames blend lays none
        if (g.runways.empty() || t.tile == nullptr || !state.ground_frame || t.tile->frame != *state.ground_frame) {
            continue;
        }
        for (const geo::RunwayRef& r : g.runways) {
            // `if not d: continue`: with its pavement
            if ((frame_.drawn[t.decisions + r.pavement] & drawn_bit::street) == 0) continue;
            const geo::Fill& f = g.fills[r.pavement];
            runway.points.clear();
            for (const geo::P2& p : std::span(g.points).subspan(f.line, f.line_count)) {
                runway.points.push_back({p.x, p.z});
            }
            runway.ref = r.ref;
            const geo::Rgba c = frame_.night ? r.marks.night : r.marks.day;
            const std::uint32_t mark = (std::uint32_t{c.r} << 16U) | (std::uint32_t{c.g} << 8U) | c.b;
            for (int end = 0; end < 2; ++end) {
                if (auto run = text::runway_designator(cam, runway, mark, end)) {
                    const auto sub = static_cast<std::uint32_t>(geo::aero_sub::designator + (2 * end));
                    state.ground_runs->runs.push_back(
                        {.run = std::move(*run), .slot = slot(f.group, fill_order(t, r.pavement), sub)});
                }
            }
        }
    }
}

void Ground::push(const frame::Recording& r, std::uint32_t flags, std::uint32_t slot_value) const {
    const Words& w = *words_;
    layouts::ground_ground::PushConstants pc{};
    pc.at = {w.tiles, w.slots, w.theme, w.runs};
    pc.mode = {flags | (frame_.night ? ground_flag::night : 0U), slot_value, 0U, 0U};
    r.frame.cmd.pushConstants<layouts::ground_ground::PushConstants>(*pipelines_->layout, frame::push_stages, 0, pc);
}

void Ground::push_run(const frame::Recording& r, std::uint32_t flags, std::uint32_t first, std::uint32_t count) const {
    const Words& w = *words_;
    layouts::ground_ground::PushConstants pc{};
    pc.at = {w.tiles, w.slots, w.theme, w.runs};
    // (mode.y: the least width a street is drawn at, device px, as soft_point reads it)
#if defined(ATLAS_TESTS)
    const float least = least_px_;
#else
    const float least = least_px;
#endif
    pc.mode = {flags | (frame_.night ? ground_flag::night : 0U), std::bit_cast<std::uint32_t>(least), first, count};
    r.frame.cmd.pushConstants<layouts::ground_ground::PushConstants>(*pipelines_->layout, frame::push_stages, 0, pc);
}

void Ground::record(const frame::Recording& r, std::uint32_t phase) {
    if (!frame_.valid || pipelines_ == nullptr || words_ == nullptr || !words_->ready) return;
    // (a part the map leaves out was not decided: its phases find nothing to draw)
    if (phase == phase_shadow_mask) {
        // before the main pass: it binds every set it draws with
        record_shadow_mask(r);
        return;
    }
    if (phase == phase_ripple) {
        record_ripple_layer(r);
        return;
    }
    if (phase == phase_lit) {
        record_lit_layer(r);
        return;
    }
    const vk::raii::CommandBuffer& cmd = r.frame.cmd;
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipelines_->layout, 2, *pipelines_->sets[words_->slot],
                           {});
    switch (phase) {
    case phase_opaque:
        // top first: the quay walls (the tail's, over the shadows), what lies above the water, the water, the land, the
        // plate, then the app's map's thin water's band and streets over what lies under them, and the sky; the
        // water's count before what lies above it, which the app's map's streets keep off
        record_quays(r);
        record_courses(r);
        record_water_count(r);
        if (!frame_.out(style::camera_part::ground)) record_fills(r, true);
        record_water_opaque(r);
        if (!frame_.out(style::camera_part::ground)) record_fills(r, false);
        record_plate(r);
        record_water_band(r);
        if (!frame_.out(style::camera_part::ground)) record_streets(r);
        record_water_end(r, false);
#if defined(ATLAS_TESTS)
        if (!only_setts_ && !frame_.out(style::camera_part::sky)) {
#else
        if (!frame_.out(style::camera_part::sky)) {
#endif
            record_sky(r);
            record_sky_layer(r);
        }
        // and the tiles fading in over all of it
        if (!frame_.out(style::camera_part::ground)) record_fading_fills(r);
        break;
    case phase_canopy: record_canopy(r); break;
    case phase_water_reflections: record_reflections(r); break;
    case phase_water_glitter: record_glitter(r); break;
    case phase_water_rings: record_rings(r); break;
    case phase_water_tint: record_water_tint(r); break;
    case phase_water_glints: record_wind_glints(r); break;
    case phase_water_end: record_water_end(r, true); break;
    case phase_over:
    case phase_marks: record_lines(r, phase); break;
    case phase_shadows: record_shadows(r); break;
    case phase_pools:
        record_lit(r);
        record_light(r);
        record_pools(r);
        break;
    default: break;
    }
}

void Ground::record_fills(const frame::Recording& r, bool above) {
    // ground.slang's wide_group: the streets, the big roads' asphalt and the runways' and taxiways' pavements, in the
    // app's map as wide as their ways; and its GROUP_ROAD and GROUP_OVER, the streets' groups between them
    static_assert(geo::group::road == 8 && geo::group::over == 24 && geo::group::over + 1 == 25 &&
                  geo::group::over + 2 == 26 && geo::aero_sub::pavement == 0);
    const vk::raii::CommandBuffer& cmd = r.frame.cmd;
    // the app's map's streets by their own draws after the land (record_streets); a tile fading in after the opaque
    // phase (record_fading_fills)
    bool bound = false;
    for (std::size_t i = 0; i < frame_.tiles.size(); ++i) {
        const DrawnTile& t = frame_.tiles[i];
        const geo::GroundLayout& l = t.ground->layout;
        const geo::Words w = above ? l.above : l.below;
        if (w.count == 0 || !t.pass->ranges[0] || t.fade < 1.0F) continue;
        if (!bound) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipelines_->fill);
            push(r, frame_.grounded ? ground_flag::wide : 0U, 0);
            bound = true;
        }
        const auto draw = [&](std::uint32_t first, std::uint32_t count) {
            if (count == 0) return;
            cmd.draw(count, 1, (t.pass->ranges[0].offset / 4) + first, static_cast<std::uint32_t>(i));
            r.counters.draw(above ? "ground above" : "ground land", count / 3);
        };
        if (above && frame_.grounded) {
            // without the streets' run and the big roads' (record_streets draws them), whichever comes first
            std::array<geo::Words, 2> out{l.streets, l.bigs};
            if (out[1].count != 0 && (out[0].count == 0 || out[1].first < out[0].first)) std::swap(out[0], out[1]);
            std::uint32_t from = w.first;
            for (const geo::Words& o : out) {
                if (o.count == 0) continue;
                draw(from, o.first - from);
                from = o.first + o.count;
            }
            draw(from, w.first + w.count - from);
        } else {
            draw(w.first, w.count);
        }
    }
}

void Ground::record_streets(const frame::Recording& r) {
    if (!frame_.grounded) return;
    const vk::raii::CommandBuffer& cmd = r.frame.cmd;
#if defined(ATLAS_TESTS)
    const std::uint32_t soft = least_width_ ? ground_flag::soft : 0U;
#else
    const std::uint32_t soft = ground_flag::soft;
#endif
    // The streets off a bridge, where the stencil holds no water at the street; then those on a bridge, over the
    // water; then the big roads' asphalt, which lies over them. Each: its colour over what lies under it, the run's
    // triangles bottom first without their depth (street_vs: the draw names its run), so a street's edge at its share
    // of a pixel lies over the street under it; then its depth as the fills lie (fill_vs), which the next of the
    // three and what is drawn after them test as before.
    // (each kind's count holds both draws: a pass counts at most frame::max_kinds kinds apart)
    struct Part {
        bool bigs;
        bool off;
        const char* kind;
    };
    for (const Part& part : {Part{.bigs = false, .off = true, .kind = "ground streets"},
                             Part{.bigs = false, .off = false, .kind = "ground bridges"},
                             Part{.bigs = true, .off = false, .kind = "ground big roads"}}) {
        const std::uint32_t flags = ground_flag::wide | (part.off ? ground_flag::streets : 0U);
        for (const bool depth : {false, true}) {
            bool bound = false;
            for (std::size_t i = 0; i < frame_.tiles.size(); ++i) {
                const DrawnTile& t = frame_.tiles[i];
                const geo::Words w = part.bigs ? t.ground->layout.bigs : t.ground->layout.streets;
                if (w.count == 0 || !t.pass->ranges[0] || t.fade < 1.0F) continue;
                const std::uint32_t first = (t.pass->ranges[0].offset / 4) + w.first;
                if (!bound) {
                    // (the colour's draws marking the pixels they ink where a tile fades in: GroundFrame::marks)
                    const Pipelines& p = *pipelines_;
                    const vk::raii::Pipeline& colour =
                        frame_.marks ? (part.off ? p.fill_streets_marking : p.fill_bridges_marking)
                                     : (part.off ? p.fill_streets : p.fill_bridges);
                    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                                     depth ? (part.off ? *p.fill_streets_depth : *p.fill_bridges_depth) : *colour);
                    if (depth) push(r, flags, 0);
                    bound = true;
                }
                // (the colour's run by the draw: its first word and how many, which street_vs takes last first)
                if (!depth) push_run(r, flags | soft, first, w.count);
                cmd.draw(w.count, 1, first, static_cast<std::uint32_t>(i));
                r.counters.draw(part.kind, w.count / 3);
            }
        }
    }
}

void Ground::record_fading_fills(const frame::Recording& r) {
    // the furthest on first: a tile fading in over one fading in under it, whichever way the level steps (each fade
    // runs from its tile's start over the cover's one length, so the further on is the older; coarse to fine, as
    // before, drew a finer tile kept under as the view zooms out over the coarser one fading in over it)
    std::vector<std::uint32_t> fading;
    for (std::size_t i = 0; i < frame_.tiles.size(); ++i) {
        if (frame_.tiles[i].fade < 1.0F && frame_.tiles[i].pass->ranges[0]) {
            fading.push_back(static_cast<std::uint32_t>(i));
        }
    }
    if (fading.empty()) return;
    std::ranges::stable_sort(
        fading, [this](std::uint32_t a, std::uint32_t b) { return frame_.tiles[a].fade > frame_.tiles[b].fade; });
    const vk::raii::CommandBuffer& cmd = r.frame.cmd;
    // the big roads' asphalt as wide as at rest, and in the app's map the streets off a bridge by their own draw
    // (record_streets), here in their place among the tile's fills, top first, a thin one drawn as wide as there
#if defined(ATLAS_TESTS)
    const std::uint32_t least = least_width_ ? ground_flag::least : 0U;
#else
    const std::uint32_t least = ground_flag::least;
#endif
    const std::uint32_t wide = frame_.grounded ? ground_flag::wide | least : 0U;
    const auto bind = [&](bool streets) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                         streets ? *pipelines_->fill_fading_streets : *pipelines_->fill_fading);
        // (a thin street as wide as the settled tiles' draws make theirs: the push's least width)
        push_run(r, wide | (streets ? ground_flag::streets : 0U), 0, 0);
    };
    bind(false);
    for (const std::uint32_t i : fading) {
        const DrawnTile& t = frame_.tiles[i];
        const geo::GroundLayout& l = t.ground->layout;
        const auto draw = [&](geo::Words w, const char* kind) {
            if (w.count == 0) return;
            cmd.draw(w.count, 1, (t.pass->ranges[0].offset / 4) + w.first, i);
            r.counters.draw(kind, w.count / 3);
        };
        // top first: what lies above the water (the streets' run within it), then the land
        if (frame_.grounded && l.streets.count != 0) {
            draw({.first = l.above.first, .count = l.streets.first - l.above.first}, "ground fading");
            bind(true);
            draw(l.streets, "ground fading streets");
            bind(false);
            draw({.first = l.streets.first, .count = l.above.first + l.above.count - l.streets.first}, "ground fading");
        } else {
            draw(l.above, "ground fading");
        }
        draw(l.below, "ground fading");
    }
    // the settled streets' marks cleared (record_streets)
    if (frame_.marks) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipelines_->marks_end);
        push(r, 0, 0);
        cmd.draw(3, 1, 0, 0);
        r.counters.draw("ground fading", 1);
    }
}

void Ground::record_plate(const frame::Recording& r) {
    if (!frame_.plate && frame_.tile_plates.empty()) return;
    const vk::raii::CommandBuffer& cmd = r.frame.cmd;
    const Words& w = *words_;
    layouts::ground_ground::PushConstants pc{};
    pc.at = {w.tiles, w.slots, w.theme, w.runs};
    pc.rows = {0.0F, 0.0F, 1.0F, static_cast<float>(frame_.ground_r)};
    pc.colour = {0U, 0U, w.w[w.theme + static_cast<std::uint32_t>(geo::ThemeColour::ground)], 0U};
    if (frame_.plate) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipelines_->plate);
        pc.mode = {0U, slot(geo::group::plate, 0, 0), w.plate_tile, 0U};
        cmd.pushConstants<layouts::ground_ground::PushConstants>(*pipelines_->layout, frame::push_stages, 0, pc);
        cmd.draw(6, 1, 0, 0);
        r.counters.draw("ground plate", 2);
        return;
    }
    // where the world draws: each wanted tile's box, by the tile drawing it
    const auto n = static_cast<std::uint32_t>(frame_.tile_plates.size());
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipelines_->tile_plate);
    pc.mode = {0U, slot(geo::group::plate, 0, 0), w.tile_plates, 0U};
    cmd.pushConstants<layouts::ground_ground::PushConstants>(*pipelines_->layout, frame::push_stages, 0, pc);
    cmd.draw(6, n, 0, 0);
    r.counters.draw("ground tile plates", 2ULL * n);
}

bool Ground::canopy_filtered(const frame::FrameState& state) const noexcept {
    return frame_.canopy && state.mode == frame::Mode::full && (state.block.info.x & shaders::FRAME_FIELDS) != 0U &&
           pipelines_ != nullptr && *pipelines_->canopy_filtered;
}

void Ground::write_canopy(std::vector<std::uint32_t>& words, const frame::FrameState& state) {
    Words& w = *words_;
    w.canopy = static_cast<std::uint32_t>(words.size());
    if (!canopy_filtered(state) || !state.view) return;
    // the canopy in the user's woods, where the palette changes them
    if (const auto woods =
            state.palette != nullptr ? state.palette->colour(style::palette_slot::woods) : std::nullopt) {
        const std::array<fx::Argb, 256> table = fx::canopy_table_of(*woods);
        words.insert(words.end(), table.begin(), table.end());
    } else {
        const std::array<fx::Argb, 256>& table = fx::canopy_table();
        words.insert(words.end(), table.begin(), table.end());
    }
    // the app's map reads the field where the ground lies, as the clouds' shadows on the ground do (the user, 27
    // October: "The leafs and water streaks should be drawn with the object like buildings are")
    if (state.grounded) {
        const std::array<float, 9> map =
            water_map(state.view->camera(), 0.0, state.camera.density, state.camera.width_px, state.camera.height_px);
        for (const float v : map) words.push_back(std::bit_cast<std::uint32_t>(v));
    }
}

void Ground::write_palette(std::vector<std::uint32_t>& words, const frame::FrameState& state) {
    // the styles of the packs drawn: the active one's first, then the coarser one's and its neighbours' (a frame
    // cell's windows beside a country's pack may be made with another), so their tiles' fills move alike
    const auto style_of = [](const scene::ResidentPack* p) -> const tiles::Style* {
        return p != nullptr && p->source ? p->source->pack.style() : nullptr;
    };
    std::array<const tiles::Style*, 2 + scene::max_neighbours> drawn{};
    std::size_t n = 0;
    const auto add = [&](const tiles::Style* s) {
        const std::span<const tiles::Style* const> seen = std::span(drawn).first(n);
        if (s != nullptr && n < drawn.size() && std::ranges::find(seen, s) == seen.end()) {
            drawn.at(n++) = s;
        }
    };
    add(style_of(state.active_pack));
    if (n == 0) return; // no pack drawn: no fill
    add(style_of(state.coarser_pack));
    for (const scene::ResidentPack* p : state.neighbour_packs) add(style_of(p));
    const std::span<const tiles::Style* const> styles = std::span(drawn).first(n);
    if (state.palette == nullptr) return;
    const bool night = frame_.night;
    const bool same = std::ranges::equal(palette_styles_, styles) && palette_night_ == night &&
                      std::memcmp(&palette_of_, state.palette, sizeof palette_of_) == 0;
    if (!same) {
        palette_table_ = ground_palette(styles, state.palette, night);
        palette_of_ = *state.palette;
        palette_styles_.assign(styles.begin(), styles.end());
        palette_night_ = night;
    }
    if (palette_table_.empty()) return;
    words[words_->theme + 3] = static_cast<std::uint32_t>(words.size());
    words.insert(words.end(), palette_table_.begin(), palette_table_.end());
}

std::vector<std::uint32_t> ground_palette(const tiles::Style& style, const style::PaletteBlock* palette, bool night) {
    const std::array<const tiles::Style*, 1> one{&style};
    return ground_palette(one, palette, night);
}

std::vector<std::uint32_t> ground_palette(std::span<const tiles::Style* const> styles,
                                          const style::PaletteBlock* palette, bool night) {
    std::vector<std::uint32_t> table;
    if (palette == nullptr) return table;
    const auto put = [&table](geo::Rgba from, geo::Rgba to) {
        const std::uint32_t f = from.packed();
        const std::uint32_t t = to.packed();
        if (f == t || (f >> 24U) == 0U) return;
        if (table.empty()) table.assign(std::size_t{2} * palette_pairs, 0U);
        for (std::uint32_t k = 0; k < palette_pairs; ++k) {
            const std::size_t at = std::size_t{2} * ((palette_hash(f) + k) & (palette_pairs - 1));
            if (table[at] == f) return; // the first colour's move wins
            if (table[at] == 0U) {
                table[at] = f;
                table[at + 1] = t;
                return;
            }
        }
    };
    // each colour of the style a slot moves, with its move, by day, or at night as the fills darken it (lawns and
    // areas .18, the rest .2); the big roads' asphalt by day or at night as the style has it
    for (const tiles::Style* style : styles) {
        for (const geo::GroundSlot& s : geo::ground_slots(*style, night)) {
            if (!s.darkens) {
                const std::uint32_t moved = style::paint(palette, s.code, s.own, s.colour);
                if (s.own != 0U && moved != s.colour) put(geo::rgba(s.colour), geo::rgba(moved));
                continue;
            }
            const std::uint32_t to = style::paint(palette, s.code, s.own, s.colour);
            if (to == s.colour) continue;
            if (!night) {
                put(geo::rgba(s.colour), geo::rgba(to));
                continue;
            }
            for (const double k : {0.18, 0.2}) put(geo::darken(geo::rgba(s.colour), k), geo::darken(geo::rgba(to), k));
        }
    }
    return table;
}

void Ground::record_canopy(const frame::Recording& r) {
    if (!frame_.canopy) return;
    const vk::raii::CommandBuffer& cmd = r.frame.cmd;
    // the union of the drawn canopy rings in the stencil, then one composite at .55 where it is set
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipelines_->canopy_union);
    push(r, 0, 0);
    for (std::size_t i = 0; i < frame_.tiles.size(); ++i) {
        const DrawnTile& t = frame_.tiles[i];
        const geo::Words draw = t.ground->layout.canopy;
        if (draw.count == 0 || !t.pass->ranges[0]) continue;
        cmd.draw(draw.count, 1, (t.pass->ranges[0].offset / 4) + draw.first, static_cast<std::uint32_t>(i));
        r.counters.draw("ground canopy", draw.count / 3);
    }
    const bool filtered = canopy_filtered(r.state);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                     filtered ? *pipelines_->canopy_filtered : *pipelines_->canopy_composite);
    const Words& w = *words_;
    layouts::ground_ground::PushConstants pc{};
    pc.at = {w.tiles, w.slots, w.theme, w.runs};
    pc.mode = {0U, slot(geo::group::canopy, 0, 0), filtered ? w.canopy : 0U, filtered && r.state.grounded ? 1U : 0U};
    pc.rows = {0.0F, 0.0F, fx::canopy_opacity, 0.0F};
    pc.colour = {0U, 0U, geo::Rgba{.r = 0, .g = 0, .b = 0, .a = 255}.packed(), 0U};
    cmd.pushConstants<layouts::ground_ground::PushConstants>(*pipelines_->layout, frame::push_stages, 0, pc);
    cmd.draw(3, 1, 0, 0);
    r.counters.draw("ground canopy", 1);
}

void Ground::emit(const frame::FrameState& state, twin::Stream& out, std::uint32_t phase) const {
    if (phase != phase_opaque || !frame_.valid) return;
    out.layer(twin::Layer::ground);
    // every element hangs from the frame's root group (the SVG's `<g clip-path="url(#vb)">`). render defines its `mat`
    // filter with weather alone: draw_under's group names it always (without weather a reference to nothing, which
    // the parser drops and the renders draw unfiltered), and render opens its group around the areas, the roads and
    // draw_over only with weather
    const std::int32_t mat = frame_.weather ? out.filter("mat") : twin::none;
    const std::int32_t above = frame_.weather ? out.group({.node = {.filter = mat}, .parent = out.root()}) : out.root();
    emit_sky(state, out);
    emit_fills(state, out, mat, above);
    emit_water(state, out);
    emit_lines(state, out, above);
    emit_park_shadows(state, out, above);
    emit_shadows(state, out);
    emit_quays(state, out);
    emit_lit(out);
    emit_pools(out);
}

} // namespace atlas::passes
