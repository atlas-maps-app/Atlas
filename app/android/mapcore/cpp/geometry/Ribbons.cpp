// The renders' line geometry on the ground (geometry/Ribbons.hpp): city.py and regions.py line for line, in the port's
// order (R/City.kt ribbon, R/Regions.kt offsetLine, dashes and drawOver's near, R/Real.kt signedArea and centroid).
#include "geometry/Ribbons.hpp"

#include "base/pymath/PyMath.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace atlas::geometry {

namespace pm = atlas::pymath;

namespace {

/// Inner point i of pts moved `off` sideways (left positive), mitred (Ribbons.hpp's Bend::mitre): on the bisector of
/// its two segments' left normals, |off| / cos(turn / 2) out, at most mitre_limit · |off|, and on the inside of the
/// bend no farther along either segment than that segment's length. Nothing where a segment beside it has no length
/// or the line turns straight back: the renders' chord normal stands there.
std::optional<P2> mitred(std::span<const P2> pts, std::size_t i, double off) {
    const P2& a = pts[i - 1];
    const P2& p = pts[i];
    const P2& b = pts[i + 1];
    const double l1 = std::hypot(p.x - a.x, p.z - a.z);
    const double l2 = std::hypot(b.x - p.x, b.z - p.z);
    if (!(l1 > 0.0) || !(l2 > 0.0)) return std::nullopt;
    const double d1x = (p.x - a.x) / l1;
    const double d1z = (p.z - a.z) / l1;
    const double d2x = (b.x - p.x) / l2;
    const double d2z = (b.z - p.z) / l2;
    // the sum of the left normals (-dz, dx), 2 cos(turn / 2) long
    const double mx = -(d1z + d2z);
    const double mz = d1x + d2x;
    const double ml = std::hypot(mx, mz);
    if (!(ml > 1e-9)) return std::nullopt;
    double out = std::min(std::abs(off) / (ml / 2), mitre_limit * std::abs(off));
    // the inside: the side the second segment turns toward (d1 × d2 > 0: the left normal's)
    const double turn = (d1x * d2z) - (d1z * d2x);
    if ((turn > 0.0) == (off > 0.0) && turn != 0.0) {
        const double sin_half = std::sqrt(std::max(0.0, (1.0 - ((d1x * d2x) + (d1z * d2z))) / 2));
        if (sin_half > 0.0) out = std::min(out, std::min(l1, l2) / sin_half);
    }
    const double k = (off > 0.0 ? out : -out) / ml;
    return P2{.x = p.x + (mx * k), .z = p.z + (mz * k)};
}

} // namespace

void ribbon(std::span<const P2> pts, double w, std::vector<P2>& out, Bend bend) {
    const std::size_t n = pts.size();
    const std::size_t at = out.size();
    out.resize(at + (2 * n));
    for (std::size_t i = 0; i < n; ++i) {
        if (bend == Bend::mitre && i > 0 && i + 1 < n) {
            const std::optional<P2> l = mitred(pts, i, w / 2);
            const std::optional<P2> r = mitred(pts, i, -(w / 2));
            if (l && r) {
                out[at + i] = *l;
                out[at + (2 * n) - 1 - i] = *r;
                continue;
            }
        }
        double dx = 0;
        double dz = 0;
        if (i == 0) {
            dx = pts[1].x - pts[0].x;
            dz = pts[1].z - pts[0].z;
        } else if (i == n - 1) {
            dx = pts[n - 1].x - pts[n - 2].x;
            dz = pts[n - 1].z - pts[n - 2].z;
        } else {
            dx = pts[i + 1].x - pts[i - 1].x;
            dz = pts[i + 1].z - pts[i - 1].z;
        }
        double l = pm::hypot(dx, dz);
        if (l == 0.0) l = 1.0; // `math.hypot(*d) or 1`
        const double nx = -dz / l;
        const double nz = dx / l;
        // pts[i] + nx * w / 2: the product, then the half, then the sum
        out[at + i] = {.x = pts[i].x + ((nx * w) / 2), .z = pts[i].z + ((nz * w) / 2)};
        out[at + (2 * n) - 1 - i] = {.x = pts[i].x - ((nx * w) / 2), .z = pts[i].z - ((nz * w) / 2)};
    }
}

void offset_line(std::span<const P2> pts, double off, std::vector<P2>& out, Bend bend) {
    const std::size_t n = pts.size();
    for (std::size_t i = 0; i < n; ++i) {
        if (bend == Bend::mitre && i > 0 && i + 1 < n && off != 0.0) {
            if (const std::optional<P2> m = mitred(pts, i, off)) {
                out.push_back(*m);
                continue;
            }
        }
        const P2& p = pts[i];
        const P2& a = pts[i == 0 ? 0 : i - 1];
        const P2& b = pts[i + 1 < n ? i + 1 : n - 1];
        const double dx = b.x - a.x;
        const double dz = b.z - a.z;
        double l = pm::hypot(dx, dz);
        if (l == 0.0) l = 1.0; // `math.hypot(dx, dz) or 1`
        // p[0] - dz / L * off: the quotient, then the product, then the difference
        out.push_back({p.x - ((dz / l) * off), p.z + ((dx / l) * off)});
    }
}

void dashes(std::span<const P2> pts, double on, double off, std::vector<Dash>& out) {
    double s0 = 0.0;
    const double period = on + off;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        const P2& a = pts[i];
        const P2& b = pts[i + 1];
        const std::array<double, 2> pa{a.x, a.z};
        const std::array<double, 2> pb{b.x, b.z};
        const double l = pm::dist(pa, pb);
        if (l < 1e-6) continue;
        double k = pm::floor(s0 / period) * period; // dash starts at multiples of the period, in line distance
        while (k < s0 + l) {
            const double d0 = pm::max(k, s0);
            const double d1 = pm::min(k + on, s0 + l);
            if (d1 > d0) {
                const double f0 = (d0 - s0) / l;
                const double f1 = (d1 - s0) / l;
                out.push_back({.a = {.x = a.x + ((b.x - a.x) * f0), .z = a.z + ((b.z - a.z) * f0)},
                               .b = {.x = a.x + ((b.x - a.x) * f1), .z = a.z + ((b.z - a.z) * f1)}});
            }
            k += period;
        }
        s0 += l;
    }
}

std::uint64_t dash_turns(std::span<const P2> pts, double on, double off, std::uint64_t most) {
    double s0 = 0.0;
    const double period = on + off;
    std::uint64_t n = 0;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        const P2& a = pts[i];
        const P2& b = pts[i + 1];
        const double l = pm::dist(std::array<double, 2>{a.x, a.z}, std::array<double, 2>{b.x, b.z});
        if (l < 1e-6) continue;
        // dashes' own walk: from the period's multiple at or before s0, a period a turn, while short of s0 + l
        n += turns_upto(pm::floor(s0 / period) * period, s0 + l, period, most - n,
                        [period](double k) { return k + period; });
        if (n > most) return most + 1;
        s0 += l;
    }
    return n;
}

bool near_radius(std::span<const P2> pts, double tx, double tz, double radius) noexcept {
    const std::size_t n = pts.size();
    if (n == 0) return false;
    const std::size_t step = n / 8 > 1 ? n / 8 : 1;
    auto within = [&](const P2& p) { return !(pm::hypot(p.x - tx, p.z - tz) > radius); };
    for (std::size_t i = 0; i < n; i += step) {
        if (within(pts[i])) return true;
    }
    return within(pts[n - 1]);
}

std::array<double, 4> near_box(std::span<const P2> pts) noexcept {
    const std::size_t n = pts.size();
    if (n == 0) return {0, -1, 0, 0};
    const std::size_t step = n / 8 > 1 ? n / 8 : 1;
    std::array<double, 4> b{pts[0].x, pts[0].x, pts[0].z, pts[0].z};
    auto add = [&](const P2& p) {
        b = {pm::min(b[0], p.x), pm::max(b[1], p.x), pm::min(b[2], p.z), pm::max(b[3], p.z)};
    };
    for (std::size_t i = 0; i < n; i += step) add(pts[i]);
    add(pts[n - 1]);
    return b;
}

double signed_area(std::span<const P2> ring) noexcept {
    double s = 0.0; // `s = 0; s += ...`: plain float addition in order, whatever the Python
    const std::size_t n = ring.size();
    for (std::size_t i = 0; i < n; ++i) {
        const P2& p = ring[i];
        const P2& q = ring[(i + 1) % n];
        s += (p.x * q.z) - (q.x * p.z);
    }
    return s / 2;
}

P2 centroid(std::span<const P2> ring) noexcept {
    pm::Summer sx;
    pm::Summer sz;
    for (const P2& p : ring) {
        sx.add(p.x);
        sz.add(p.z);
    }
    const auto n = static_cast<double>(ring.size());
    return {.x = sx.value() / n, .z = sz.value() / n};
}

} // namespace atlas::geometry
