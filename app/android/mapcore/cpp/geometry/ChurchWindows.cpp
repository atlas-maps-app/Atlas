// A church's own windows (geometry/ChurchWindows.hpp), in render/closeup.py's arithmetic.
#include "geometry/ChurchWindows.hpp"

#include "base/pymath/PyMath.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

namespace atlas::geometry {

namespace {

/// A wall's bays as the renders lay them, and its windows' height on it.
struct Bays {
    double ux = 0; ///< the wall's direction
    double uz = 0;
    std::int64_t nb = 0; ///< its bays
    double bw = 0;       ///< a bay's width
    double wh = 0;       ///< half a window's width
    double ys = 0;       ///< the sill
    double ye = 0;       ///< the arch's spring
};

/// The bays of the wall from `a` to `b` standing from `y0` to `top`, at most `most` of them laid along its whole
/// length; none where church_windows makes none.
std::optional<Bays> bays_of(V2 a, V2 b, double y0, double top, std::uint32_t most) {
    const double ex = b.x - a.x;
    const double ez = b.z - a.z;
    const double elen = pymath::hypot(ex, ez);
    const double hgt = top - y0;
    if (!std::isfinite(elen) || !std::isfinite(y0) || !std::isfinite(hgt)) return std::nullopt;
    if (hgt < 6 || elen < 3) return std::nullopt;
    // nb = max(1, int(elen / 6.2)): a bay of about six metres each, at most `most` (taken before the cast, which a
    // length past the integers' range could not make)
    const double bays = elen / 6.2;
    const std::int64_t nb = bays >= static_cast<double>(most)
                                ? std::int64_t{most}
                                : std::max<std::int64_t>(1, static_cast<std::int64_t>(bays));
    Bays out{.ux = ex / elen, .uz = ez / elen, .nb = nb, .bw = elen / static_cast<double>(nb)};
    out.wh = pymath::min(1.1, out.bw * 0.2); // half the window's width
    out.ys = y0 + pymath::min(3.2, hgt * 0.22);
    out.ye = top - pymath::min(2.4, hgt * 0.14) - out.wh;
    if (out.ye - out.ys < 2) return std::nullopt;
    return out;
}

/// A window's transoms as the renders step them (y += 1.5 from the sill while under the spring), at most `most`.
std::uint32_t transoms_of(const Bays& b, std::uint32_t most) {
    std::uint32_t n = 0;
    double y = b.ys + 1.5;
    while (y < b.ye && n < most) {
        ++n;
        y += 1.5;
    }
    return n;
}

} // namespace

std::vector<ChurchWindow> church_windows(V2 a, V2 b, double y0, double top, V2 nrm) {
    std::vector<ChurchWindow> out;
    const std::optional<Bays> bays = bays_of(a, b, y0, top, most_drawn_church_count);
    if (!bays) return out;
    const auto [ux, uz, nb, bw, wh, ys, ye] = *bays;
    const std::uint32_t transoms = transoms_of(*bays, most_drawn_church_count);
    const auto at = [&](double u, double y, double off) {
        return V3((a.x + (ux * u)) + (nrm.x * off), y, (a.z + (uz * u)) + (nrm.z * off));
    };
    const auto shape = [&](double uc, double off, double grow) {
        const double w = wh + grow;
        std::array<V3, arch_points> pts{};
        pts[0] = at(uc - w, ys - grow, off);
        pts[1] = at(uc + w, ys - grow, off);
        for (std::size_t k = 0; k < 9; ++k) {
            const double t = pymath::pi * static_cast<double>(k) / 8;
            pts[2 + k] = at(uc + (w * pymath::cos(t)), ye + (w * pymath::sin(t)), off);
        }
        return pts;
    };
    out.reserve(static_cast<std::size_t>(nb));
    for (std::int64_t k = 0; k < nb; ++k) {
        const double uc = (static_cast<double>(k) + 0.5) * bw;
        ChurchWindow window{
            .stone = shape(uc, 0.0, 0.22), .reveal = shape(uc, 0.0, 0.0), .glass = shape(uc, -0.38, 0.0)};
        window.lead.reserve(std::size_t{transoms} + 1);
        window.lead.push_back({at(uc, ys, -0.37), at(uc, ye + wh, -0.37)});
        // the transoms as the renders step them: y += 1.5 from the sill while under the spring
        double y = ys + 1.5;
        for (std::uint32_t t = 0; t < transoms; ++t) {
            window.lead.push_back({at(uc - wh, y, -0.37), at(uc + wh, y, -0.37)});
            y += 1.5;
        }
        out.push_back(std::move(window));
    }
    return out;
}

ChurchWindowCounts church_window_counts(V2 a, V2 b, double y0, double top) {
    const std::optional<Bays> bays = bays_of(a, b, y0, top, most_church_count);
    if (!bays) return {};
    return {.bays = static_cast<std::uint32_t>(bays->nb), .transoms = transoms_of(*bays, most_church_count)};
}

} // namespace atlas::geometry
