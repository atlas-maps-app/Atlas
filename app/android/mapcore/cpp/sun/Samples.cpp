#include "sun/Samples.hpp"

#include "base/assert.hpp"
#include "base/log.hpp"
#include "base/pymath/PyMath.hpp"
#include "geometry/Seams.hpp"
#include "tiles/LeastFace.hpp"
#include "tiles/Simplify.hpp"
#include "tiles/layers/Buildings.hpp"
#include "tiles/layers/Ground.hpp"
#include "tiles/layers/Lines.hpp"
#include "tiles/layers/Points.hpp"
#include "tiles/layers/Water.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace atlas::sun {

namespace {

namespace pm = atlas::pymath;
namespace tl = atlas::tiles;

// ---------------------------------------------------------------- the port's vectors (render/city.py, real.py)

/// A point of the ground (the port's V2 of x and z).
struct V2 {
    double x = 0.0;
    double z = 0.0;

    constexpr V2() noexcept = default;
    constexpr V2(double px, double pz) noexcept : x(px), z(pz) {}
};

/// geometry::split of a ring of these V2s (two doubles, x then z, as geometry's).
[[nodiscard]] geometry::Split split_of(std::span<const V2> poly, std::span<const std::uint8_t> seam,
                                       double least_face) {
    static_assert(std::is_standard_layout_v<V2> && sizeof(V2) == 2 * sizeof(double), "V2 is x then z, two doubles");
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): V2 is two doubles, x then z
    return geometry::split_xz({reinterpret_cast<const double*>(poly.data()), 2 * poly.size()}, seam, least_face);
}

/// A point or a direction in space (the port's V3).
struct V3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    constexpr V3() noexcept = default;
    constexpr V3(double px, double py, double pz) noexcept : x(px), y(py), z(pz) {}
};

[[nodiscard]] V3 vsub(const V3& a, const V3& b) noexcept { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
[[nodiscard]] double vdot(const V3& a, const V3& b) noexcept { return (a.x * b.x) + (a.y * b.y) + (a.z * b.z); }
[[nodiscard]] V3 vcross(const V3& a, const V3& b) noexcept {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}
[[nodiscard]] V3 vnorm(const V3& a) noexcept {
    const double l = pm::sqrt(vdot(a, a));
    return {a.x / l, a.y / l, a.z / l};
}
[[nodiscard]] V3 neg(const V3& v) noexcept { return {-v.x, -v.y, -v.z}; }

/// `cen(q)`: each coordinate's Python sum over the points, divided by their count.
[[nodiscard]] V3 cen(std::span<const V3> q) noexcept {
    pm::Summer sx;
    pm::Summer sy;
    pm::Summer sz;
    for (const V3& p : q) {
        sx.add(p.x);
        sy.add(p.y);
        sz.add(p.z);
    }
    const auto n = static_cast<double>(q.size());
    return {sx.value() / n, sy.value() / n, sz.value() / n};
}

/// Real.centroid: the Python sums of x and of z over the ring, divided by its size.
[[nodiscard]] V2 centroid(std::span<const V2> poly) noexcept {
    pm::Summer sx;
    pm::Summer sz;
    for (const V2& p : poly) {
        sx.add(p.x);
        sz.add(p.z);
    }
    const auto n = static_cast<double>(poly.size());
    return {sx.value() / n, sz.value() / n};
}

/// PyMath.dist of two points of the ground.
[[nodiscard]] double dist(const V2& a, const V2& b) noexcept {
    const std::array<double, 2> p{a.x, a.z};
    const std::array<double, 2> q{b.x, b.z};
    return pm::dist(p, q);
}

/// PyMath.dist of two points in space.
[[nodiscard]] double dist3(const V3& a, const V3& b) noexcept {
    const std::array<double, 3> p{a.x, a.y, a.z};
    const std::array<double, 3> q{b.x, b.y, b.z};
    return pm::dist(p, q);
}

/// Real.pip: the even-odd rule over a ring, its arithmetic in its order.
[[nodiscard]] bool pip(double x, double z, std::span<const V2> poly) noexcept {
    bool ins = false;
    const std::size_t n = poly.size();
    std::size_t j = n - 1;
    for (std::size_t i = 0; i < n; ++i) {
        const double xi = poly[i].x;
        const double zi = poly[i].z;
        const double xj = poly[j].x;
        const double zj = poly[j].z;
        if (((zi > z) != (zj > z)) && x < (((xj - xi) * (z - zi)) / ((zj - zi) + 1e-12)) + xi) ins = !ins;
        j = i;
    }
    return ins;
}

/// Real.signedArea.
[[nodiscard]] double signed_area(std::span<const V2> poly) noexcept {
    double s = 0.0;
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const V2& p = poly[i];
        const V2& q = poly[(i + 1) % n];
        s += (p.x * q.z) - (q.x * p.z);
    }
    return s / 2;
}

/// Kotlin's Double.toInt(): truncation toward zero, NaN to 0, saturating at Int's limits.
[[nodiscard]] int kt_int(double v) noexcept {
    if (std::isnan(v)) return 0;
    if (v >= 2147483647.0) return std::numeric_limits<int>::max();
    if (v <= -2147483648.0) return std::numeric_limits<int>::min();
    return static_cast<int>(v);
}

/// `max(range(n), key=lambda i: dist(poly[i], poly[i + 1]))`: the first longest side.
[[nodiscard]] std::size_t longest_first(std::span<const V2> poly) noexcept {
    const std::size_t n = poly.size();
    std::size_t best = 0;
    double bd = dist(poly[0], poly[1 % n]);
    for (std::size_t i = 1; i < n; ++i) {
        const double dd = dist(poly[i], poly[(i + 1) % n]);
        if (dd > bd) {
            bd = dd;
            best = i;
        }
    }
    return best;
}

/// `max((dist(poly[i], poly[i + 1]), i) for i in range(n))[1]`: the longest side, the last of equals.
[[nodiscard]] std::size_t longest_last(std::span<const V2> poly) noexcept {
    const std::size_t n = poly.size();
    std::size_t best = 0;
    double bd = dist(poly[0], poly[1 % n]);
    for (std::size_t i = 1; i < n; ++i) {
        const double dd = dist(poly[i], poly[(i + 1) % n]);
        if (dd >= bd) {
            bd = dd;
            best = i;
        }
    }
    return best;
}

/// The mitred corners of a ring whose sides moved `dl` along their normals, inward (inset_ring's) or outward
/// (offset_ring's), capped at 2.6 dl (Amsterdam.mitre).
[[nodiscard]] std::vector<V2> mitre(std::span<const V2> poly, double dl, bool inward) {
    const std::size_t n = poly.size();
    const std::size_t i0 = longest_first(poly);
    const V2 a0 = poly[i0];
    const V2 c0 = poly[(i0 + 1) % n];
    double l0 = dist(a0, c0);
    if (l0 == 0.0) l0 = 1.0;
    const double side_x = ((a0.x + c0.x) / 2) - (((c0.z - a0.z) / l0) * 0.05);
    const double side_z = ((a0.z + c0.z) / 2) + (((c0.x - a0.x) / l0) * 0.05);
    const int s = pip(side_x, side_z, poly) ? 1 : -1;
    struct Line {
        double px;
        double pz;
        double dx;
        double dz;
    };
    std::vector<Line> lines;
    lines.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const V2 a = poly[i];
        const V2 c = poly[(i + 1) % n];
        const double ex = c.x - a.x;
        const double ez = c.z - a.z;
        double le = pm::hypot(ex, ez);
        if (le == 0.0) le = 1.0;
        if (inward) {
            const double nx = (-ez / le) * s;
            const double nz = (ex / le) * s;
            lines.push_back({.px = a.x + (nx * dl), .pz = a.z + (nz * dl), .dx = ex / le, .dz = ez / le});
        } else {
            lines.push_back(
                {.px = a.x + (((ez / le) * s) * dl), .pz = a.z - (((ex / le) * s) * dl), .dx = ex / le, .dz = ez / le});
        }
    }
    std::vector<V2> out;
    out.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const Line& l1 = lines[(i + n - 1) % n];
        const Line& l2 = lines[i];
        const double den = (l1.dx * l2.dz) - (l1.dz * l2.dx);
        double x = 0.0;
        double z = 0.0;
        if (std::abs(den) < 1e-4) {
            x = l2.px;
            z = l2.pz;
        } else {
            const double t = (((l2.px - l1.px) * l2.dz) - ((l2.pz - l1.pz) * l2.dx)) / den;
            x = l1.px + (l1.dx * t);
            z = l1.pz + (l1.dz * t);
        }
        const double vx = x - poly[i].x;
        const double vz = z - poly[i].z;
        const double m = pm::hypot(vx, vz);
        if (m > 2.6 * dl) {
            x = poly[i].x + (((vx / m) * 2.6) * dl);
            z = poly[i].z + (((vz / m) * 2.6) * dl);
        }
        out.emplace_back(x, z);
    }
    return out;
}

/// Whether some side of `out` runs against its side in `poly` (Amsterdam.turned).
[[nodiscard]] bool turned(std::span<const V2> poly, std::span<const V2> out) noexcept {
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const double e0x = poly[(i + 1) % n].x - poly[i].x;
        const double e0z = poly[(i + 1) % n].z - poly[i].z;
        const double e1x = out[(i + 1) % n].x - out[i].x;
        const double e1z = out[(i + 1) % n].z - out[i].z;
        if ((e0x * e1x) + (e0z * e1z) < 0) return true;
    }
    return false;
}

/// Amsterdam.insetRing: the ring moved `dl` inward, or nothing where it is too thin or too notched.
[[nodiscard]] std::optional<std::vector<V2>> inset_ring(std::span<const V2> poly, double dl) {
    std::vector<V2> out = mitre(poly, dl, true);
    const double so = signed_area(out);
    const double sp = signed_area(poly);
    if (so * sp <= 0 || std::abs(so) < 0.2 * std::abs(sp)) return std::nullopt;
    if (turned(poly, out)) return std::nullopt;
    for (const V2& p : out) {
        if (!pip(p.x, p.z, poly)) return std::nullopt;
    }
    return out;
}

/// Amsterdam.offsetRing: the ring moved `dl` outward (a kit's eaves), or nothing where a side would turn over.
[[nodiscard]] std::optional<std::vector<V2>> offset_ring(std::span<const V2> poly, double dl) {
    std::vector<V2> out = mitre(poly, dl, false);
    if (turned(poly, out)) return std::nullopt;
    return out;
}

// ---------------------------------------------------------------- tags as the port reads them

/// Whether a code point is one PyRe.isSpace counts as white space.
[[nodiscard]] bool py_space(char32_t c) noexcept {
    switch (c) {
    case U'\t':
    case U'\n':
    case U'\v':
    case U'\f':
    case U'\r':
    case U' ':
    case U'\u0085':
    case U'\u00A0':
    case U'\u1680':
    case U'\u2028':
    case U'\u2029':
    case U'\u202F':
    case U'\u205F':
    case U'\u3000': return true;
    default: return (c >= U'\u001C' && c <= U'\u001F') || (c >= U'\u2000' && c <= U'\u200A');
    }
}

/// One code point of UTF-8 text at `i` (advancing it), or U+FFFD for a broken sequence.
[[nodiscard]] char32_t next_code_point(std::string_view s, std::size_t& i) noexcept {
    const auto b0 = static_cast<unsigned char>(s[i++]);
    if (b0 < 0x80U) return b0;
    const int extra = b0 >= 0xF0U ? 3 : b0 >= 0xE0U ? 2 : b0 >= 0xC0U ? 1 : -1;
    if (extra < 0) return U'\uFFFD';
    char32_t c = b0 & (0x3FU >> static_cast<unsigned>(extra));
    for (int k = 0; k < extra; ++k) {
        if (i >= s.size()) return U'\uFFFD';
        c = (c << 6U) | (static_cast<unsigned char>(s[i++]) & 0x3FU);
    }
    return c;
}

/// `PyRe.strip(v).uppercase()` as far as COMPASS and Real.num can tell: Python's white space stripped, ASCII letters
/// upper-cased, the long s (U+017F) as S (the one letter outside ASCII that upper-cases into a compass letter), and
/// every other code point as one byte that is no key's and no digit (the port would read a digit of another script as a
/// number: no roof:direction holds one).
[[nodiscard]] std::string strip_upper(std::string_view v) {
    std::vector<char32_t> cps;
    for (std::size_t i = 0; i < v.size();) cps.push_back(next_code_point(v, i));
    std::size_t a = 0;
    std::size_t b = cps.size();
    while (a < b && py_space(cps[a])) ++a;
    while (b > a && py_space(cps[b - 1])) --b;
    std::string out;
    for (std::size_t k = a; k < b; ++k) {
        char32_t c = cps[k];
        if (c >= U'a' && c <= U'z') c = c - U'a' + U'A';
        if (c == U'\u017F') c = U'S';
        if (c < 0x80U) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('\x01'); // stands for any other code point: it matches no key and no digit
        }
    }
    return out;
}

/// A decimal `-?D+(.D+)?` as the double nearest it, as Java's Double.parseDouble reads it: Clinger's fast path where
/// its digits fit 2^53 and its fraction 22 places (one rounding of exact operands), else the C library's strtod
/// (correctly rounded on Bionic, glibc and Apple's libc alike; the core's locale is C).
[[nodiscard]] double decimal(std::string_view text) {
    static constexpr std::array<double, 23> powers = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                                                      1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                                                      1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
    const bool negative = !text.empty() && text[0] == '-';
    std::uint64_t mantissa = 0;
    std::size_t digits = 0;
    std::size_t fraction = 0;
    bool point = false;
    for (std::size_t i = negative ? 1 : 0; i < text.size(); ++i) {
        if (text[i] == '.') {
            point = true;
            continue;
        }
        if (digits == 0 && text[i] == '0' && !point) continue; // leading zeros carry nothing
        ++digits;
        if (point) ++fraction;
        if (digits <= 19) mantissa = (mantissa * 10) + static_cast<std::uint64_t>(text[i] - '0');
    }
    if (digits <= 19 && mantissa <= (std::uint64_t{1} << 53U) && fraction < powers.size()) {
        const double v = static_cast<double>(mantissa) / powers[fraction];
        return negative ? -v : v;
    }
    const std::string copy(text);
    return std::strtod(copy.c_str(), nullptr);
}

/// Real.num over an upper-cased, stripped value: `re.match(r'\s*(-?\d+(?:\.\d+)?)')` as a double, or nothing.
[[nodiscard]] std::optional<double> leading_number(std::string_view s) noexcept {
    std::size_t i = 0;
    const std::size_t start = i;
    if (i < s.size() && s[i] == '-') ++i;
    const std::size_t d0 = i;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
    if (i == d0) return std::nullopt;
    if (i + 1 < s.size() && s[i] == '.' && s[i + 1] >= '0' && s[i + 1] <= '9') {
        ++i;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
    }
    return decimal(s.substr(start, i - start));
}

/// Amsterdam.COMPASS: the sixteen points of the compass, 22.5° apart from north.
[[nodiscard]] std::optional<double> compass(std::string_view v) noexcept {
    static constexpr std::array<std::string_view, 16> points = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
                                                                "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (points[i] == v) return static_cast<double>(i) * 22.5;
    }
    return std::nullopt;
}

// ---------------------------------------------------------------- a building's values at a level

/// The slots of a building's attributes in a layer (the building and part layers, or the variant layer).
struct Slots {
    std::uint8_t h;
    std::uint8_t min;
    std::uint8_t roof_h;
    std::uint8_t levels;
    std::uint8_t roof;
    std::uint8_t orient;
    std::uint8_t mat_draw;
    std::uint8_t wall_rgb;
    std::uint8_t wall_slot;
    std::uint8_t hidden;
    std::uint8_t no_win;
    std::uint8_t flags;
    std::uint8_t tag_building;
    std::uint8_t tag_part;
    std::uint8_t tag_direction;
    std::uint8_t guessed;
};

template <class Columns>
consteval Slots slots_in(const Columns& c) {
    return {tl::slot_of(c, "h"),
            tl::slot_of(c, "min"),
            tl::slot_of(c, "roof_h"),
            tl::slot_of(c, "levels"),
            tl::slot_of(c, "roof"),
            tl::slot_of(c, "orient"),
            tl::slot_of(c, "mat_draw"),
            tl::slot_of(c, "wall_rgb"),
            tl::slot_of(c, "wall_slot"),
            tl::slot_of(c, "hidden"),
            tl::slot_of(c, "no_win"),
            tl::slot_of(c, "flags"),
            tl::slot_of(c, "tag:building"),
            tl::slot_of(c, "tag:building:part"),
            tl::slot_of(c, "tag:roof:direction"),
            tl::slot_of(c, "guessed")};
}

constexpr Slots record_slots = slots_in(tl::building::columns);
constexpr Slots variant_slots = slots_in(tl::variant::columns);

/// A building's or part's values as the scene at the level holds them. A null height or roof height reads 0, so its
/// Python truth is `!= 0` (NaN true, as Python's).
struct Values {
    bool has_h = false; ///< draw_building reads h: a building without one is never drawn
    double h = 0.0;
    double min = 0.0;
    double roof_h = 0.0;
    bool has_levels = false;
    std::int64_t levels = 0;
    std::optional<std::string_view> roof;
    std::optional<std::string_view> orient;
    std::optional<std::string_view> mat_draw;
    std::uint32_t wall_rgb = 0;  ///< surface_colour(b, None)
    std::uint16_t wall_slot = 0; ///< the walls' slot in the user's palette, with its bits (style/Palette.hpp)
    std::optional<std::string_view> btype;
    bool part_tag = false;
    std::optional<std::string_view> direction;
    bool hidden = false;
    bool no_win = false;
    std::uint64_t flags = 0;
    bool shape_guessed = false; ///< the loader guessed the roof's shape (`guessed` holds roof:shape)
};

[[nodiscard]] Values values_of(const tl::Layer& l, const Slots& s, std::size_t i) noexcept {
    Values v;
    const std::optional<double> h = l.decimal(s.h, i);
    v.has_h = h.has_value();
    v.h = h.value_or(0.0);
    v.min = l.decimal(s.min, i).value_or(0.0);
    v.roof_h = l.decimal(s.roof_h, i).value_or(0.0);
    // its levels outside what a building holds (tl::building::most_levels) read as unmapped, as stage P reads such a
    // tag, and as geometry/Walls.cpp's values_of reads them
    const std::optional<std::int64_t> levels = l.nullable_integer(s.levels, i);
    v.has_levels = levels && *levels >= 1 && *levels <= tl::building::most_levels;
    v.levels = v.has_levels ? *levels : 0;
    v.roof = l.string(s.roof, i);
    v.orient = l.string(s.orient, i);
    v.mat_draw = l.string(s.mat_draw, i);
    v.wall_rgb = static_cast<std::uint32_t>(l.integer(s.wall_rgb, i)) & 0xFF'FFFFU;
    v.wall_slot = static_cast<std::uint16_t>(l.integer(s.wall_slot, i) & 0x3FF);
    v.btype = l.string(s.tag_building, i);
    v.part_tag = l.string(s.tag_part, i).has_value();
    v.direction = l.string(s.tag_direction, i);
    v.hidden = l.boolean(s.hidden, i).value_or(false);
    v.no_win = l.boolean(s.no_win, i).value_or(false);
    v.flags = static_cast<std::uint64_t>(l.integer(s.flags, i));
    v.shape_guessed = l.list_holds(s.guessed, i, tl::building::guessed_roof_shape);
    return v;
}

[[nodiscard]] bool is(const std::optional<std::string_view>& v, std::string_view s) noexcept {
    return v.has_value() && *v == s;
}

/// A ring at the level, in metres in the pack's frame, and where `seam` is given its seams there by its marks
/// (geometry::seams_at; empty where it has none).
void ring_at(const tl::RingView& ring, std::uint8_t level, const tl::Frame& frame, std::vector<std::uint32_t>& kept,
             std::vector<V2>& out, std::vector<std::uint8_t>* seam = nullptr) {
    kept.resize(ring.size());
    const tl::Simplified s = tl::simplify(ring, level, frame, kept);
    out.clear();
    for (std::size_t k = 0; k < s.count; ++k) out.emplace_back(frame.x(ring.lon[kept[k]]), frame.z(ring.lat[kept[k]]));
    if (seam != nullptr) geometry::seams_at(ring, std::span<const std::uint32_t>(kept).first(s.count), *seam);
}

/// A tile's variants at `level` (none at level 0), by their base feature's layer and source order.
using Variants = std::unordered_map<std::uint64_t, std::uint32_t>;

[[nodiscard]] Variants variants_at(const tl::Tile& tile, std::uint8_t level) {
    Variants variants;
    const tl::Layer* var = tile.layer(tl::LayerId::variant);
    if (var != nullptr && level > 0) {
        for (std::uint32_t i = 0; i < var->count; ++i) {
            if (var->integer(tl::variant::tolerance, i) != level) continue;
            const auto layer = static_cast<std::uint64_t>(var->integer(tl::variant::layer, i));
            const auto index = static_cast<std::uint64_t>(var->integer(tl::variant::index, i));
            variants[(layer << 56U) | index] = i;
        }
    }
    return variants;
}

/// Record `i` of the building or part layer `l` (`layer_id`) as the scene at the level holds it: its values, its
/// variant's where it has one at the level, and its ring at the level in metres in the pack's frame, into `poly`, its
/// seams there into `seam`.
[[nodiscard]] Values record_at(const tl::Tile& tile, const tl::Layer& l, tl::LayerId layer_id, std::uint32_t i,
                               const Variants& variants, std::uint8_t level, const tl::Frame& frame,
                               std::vector<std::uint32_t>& kept, std::vector<V2>& poly,
                               std::vector<std::uint8_t>& seam) {
    const auto index = static_cast<std::uint64_t>(l.integer(tl::building::index, i));
    const auto it = variants.find((static_cast<std::uint64_t>(layer_id) << 56U) | index);
    const tl::Layer* var = tile.layer(tl::LayerId::variant);
    const Values v = it != variants.end() ? values_of(*var, variant_slots, it->second) : values_of(l, record_slots, i);
    ring_at(l.ring(tl::building::ring, i), level, frame, kept, poly, &seam);
    return v;
}

/// Whether a record is a solid: a building or a part not hidden, with a height (render's `solids`).
[[nodiscard]] bool is_solid(Source /*source*/, const Values& v, const std::vector<V2>& poly) noexcept {
    return !v.hidden && v.h != 0.0 && !poly.empty(); // a part below the ground is hidden too (core-p14)
}

/// Whether the water mirrors a record (Amsterdam.reflections): within 16 m of a quay edge, not hidden, with a height
/// (`if b.get('hidden') or not b['h']: continue`). Every mirror is a solid.
[[nodiscard]] bool is_mirror(const Values& v, std::span<const V2> poly) noexcept {
    return (v.flags & tl::building::flag_near_water) != 0 && !v.hidden && v.h != 0.0 && !poly.empty();
}

/// The building and part layers, in the order the renders list their records (buildings, then parts).
constexpr std::array<std::pair<tl::LayerId, Source>, 2> record_layers{
    std::pair{tl::LayerId::building, Source::building}, std::pair{tl::LayerId::part, Source::part}};

// ---------------------------------------------------------------- the samples of one building

constexpr std::array<std::string_view, 5> reflected = {"gabled", "hipped", "skillion", "quadruple_saltbox",
                                                       "pyramidal"};
constexpr std::array<std::string_view, 4> paris_fronts = {"limestone", "plaster", "stone", "sandstone"};

template <std::size_t N>
[[nodiscard]] bool in(const std::optional<std::string_view>& v, const std::array<std::string_view, N>& set) noexcept {
    return v.has_value() && std::ranges::find(set, *v) != set.end();
}

/// Writes one building's (or part's) samples into a tile's lists.
class BuildingSamples {
public:
    /// `lean`: a frame cell's level's tile, whose walls are their one cell each, without a kit's band or windows
    /// (geometry::Builder's lean). `windows_before`: the tile's windows before this record's (its window group's
    /// samples), which its own follow. `least_face`: its tile's level's (tiles/LeastFace.hpp).
    BuildingSamples(TileSamples& out, const Region& region, Source source, std::uint32_t record, std::uint32_t solid,
                    bool lean = false, std::uint32_t windows_before = 0, double least_face = 0.0) noexcept
        : out_(out), region_(region), source_(source), record_(record), solid_(solid), lean_(lean),
          windows_before_(windows_before), least_face_(least_face) {}

    /// Everything the renders can draw of the building with `v` over footprint `poly`, whose seams are `seam` (empty:
    /// none).
    void all(const Values& v, std::span<const V2> poly, std::span<const std::uint8_t> seam) {
        if (v.hidden) return;                 // an outline drawn by its parts, or what is below the ground: never drawn
        if (!v.has_h || poly.empty()) return; // draw_building reads h: a building without one is not drawn
        // a ring with seams, split once: its pieces for the walls and the roofs, its edges nothing stands on for both
        const geometry::Split parts = seam.empty() ? geometry::Split{} : split_of(poly, seam, least_face_);
        if ((v.flags & tl::building::flag_houseboat) != 0) houseboat(v, poly, parts.off);
        building(v, poly, seam.empty() ? nullptr : &parts);
        if (is_mirror(v, poly)) {
            mirror = out_.size();
            reflection(v, poly, !seam.empty(), parts.off);
        }
    }

    /// The window group's samples, written apart and appended after the tile's other samples.
    TileSamples windows;
    /// Its reflection's first sample, where the water mirrors it (else no_face).
    std::uint32_t mirror = no_face;

private:
    /// The record's ring's number of edge `edge` of the piece being sampled (edges_), as geometry::Builder's.
    [[nodiscard]] std::uint32_t ring_edge(std::uint32_t edge) const noexcept {
        return edge < edges_.size() ? edges_[edge] : edge;
    }

    void add(Kind k, std::uint32_t edge, std::uint32_t part, const V3& p, std::uint32_t face) {
        out_.add(k, source_, record_, ring_edge(edge), part, p.x, p.y, p.z, face, solid_);
    }

    /// A ring's roof as drawn (geometry/Walls.cpp's lay_roof): its shape, its height where it is pitched (else 0), the
    /// walls' top under it, and a skillion's downhill direction and the slope's span along it.
    struct Laid {
        std::optional<std::string_view> roof;
        double rh = 0.0;
        double wall_top = 0.0;
        bool skillion = false;
        V2 dirv{0.0, 0.0};
        double p0 = 0.0;
        double span = 1.0;
    };

    [[nodiscard]] static Laid lay(const Values& v, std::span<const V2> poly,
                                  const std::optional<std::string_view>& roof, double rh) {
        Laid l{.roof = roof, .rh = rh, .wall_top = v.h - rh, .skillion = is(roof, "skillion") && rh != 0.0};
        if (l.skillion) {
            l.dirv = roof_dir(v, poly);
            double lo = (poly[0].x * l.dirv.x) + (poly[0].z * l.dirv.z);
            double hi = lo;
            for (std::size_t i = 1; i < poly.size(); ++i) {
                const double pr = (poly[i].x * l.dirv.x) + (poly[i].z * l.dirv.z);
                lo = pm::min(lo, pr);
                hi = pm::max(hi, pr);
            }
            l.p0 = lo;
            l.span = pm::max(0.5, hi - l.p0);
        }
        return l;
    }

    /// _draw_building's walls, windows and roof (the lens off). A ring without seams as it is (`parts` null); one
    /// with seams piece by piece, as geometry/Walls.cpp's draw has it (geometry/Seams.hpp's split): every drawn
    /// piece's walls in the ring's order, then every piece's roof, a piece without a courtyard under the building's
    /// roof by itself, one with a courtyard flat; a sample keeps its edge's number on the ring.
    void building(const Values& v, std::span<const V2> poly, const geometry::Split* parts) {
        std::optional<std::string_view> roof = v.roof;
        if (is(roof, "quadruple_saltbox")) roof = "hipped"; // closest shape this renderer draws
        const double rh = geometry::drawn_pitched(roof, v.roof_h, false) ? v.roof_h : 0.0;
        if (parts == nullptr) {
            const Laid l = lay(v, poly, roof, rh);
            walls(v, poly, {}, l);
            roof_of(v, poly, l);
            return;
        }
        struct Piece {
            std::span<const std::uint32_t> edges;
            std::vector<V2> poly;
            std::vector<std::uint8_t> off;
            Laid laid;
        };
        std::vector<Piece> pieces;
        pieces.reserve(parts->pieces.size());
        for (const geometry::Piece& part : parts->pieces) {
            if (!part.drawn) continue;
            Piece& p = pieces.emplace_back();
            p.edges = part.edges;
            p.poly.reserve(p.edges.size());
            for (const std::uint32_t e : p.edges) p.poly.push_back(poly[e]);
            if (part.courtyard) {
                p.off.reserve(p.edges.size());
                for (const std::uint32_t e : p.edges) p.off.push_back(parts->off[e]);
            }
            p.laid = lay(v, p.poly, roof, part.courtyard || p.poly.size() < 3 ? 0.0 : rh);
            edges_ = p.edges;
            walls(v, p.poly, p.off, p.laid);
        }
        for (const Piece& p : pieces) {
            edges_ = p.edges;
            roof_of(v, p.poly, p.laid);
        }
        edges_ = {};
    }

    /// The roof of a ring laid as `l`, and after it the plain box's flat top where its shape is a guess.
    void roof_of(const Values& v, std::span<const V2> poly, const Laid& l) {
        roofs(v, poly, l.roof, v.h, l.rh, l.wall_top, l.skillion, l.dirv, l.span);
        // a guessed shape drawn pitched: the plain box's flat top in its place after it, seen from above
        // (geometry/Roofs.cpp's plain_top; its walls up to it take their cells' samples)
        if (v.shape_guessed && l.rh != 0.0) {
            const V2 ce = centroid(poly);
            add(Kind::plain_top, 0, 0, {ce.x, v.h + 0.05, ce.z}, no_face);
        }
    }

    /// The walls of a ring laid as `l`, and their windows: an edge nothing stands on (`seam`: geometry::Split's off
    /// for the ring's edges, empty where a wall stands on each) draws
    /// nothing.
    void walls(const Values& v, std::span<const V2> poly, std::span<const std::uint8_t> seam, const Laid& l) {
        const double h = v.h;
        const double y0 = v.min;
        const double rh = l.rh;
        const double wall_top = l.wall_top;
        const bool modern = (v.flags & tl::building::flag_modern) != 0;
        const bool church = (v.flags & tl::building::flag_church) != 0;
        const bool part = v.part_tag && !church;
        const bool skillion = l.skillion;
        const V2 dirv = l.dirv;
        const double p0 = l.p0;
        const double span = l.span;
        const auto sk_top = [&](const V2& p) { return h - ((rh * (((p.x * dirv.x) + (p.z * dirv.z)) - p0)) / span); };
        const bool windowed = !lean_ && !part && !is(v.btype, "houseboat") && !v.no_win && v.has_levels;
        // a kit's stucco ground floor (trad_wall's band, drawn with weather), on a building that stands on the street
        // (not a part, nor a houseboat: a boat with weather)
        const bool band = !lean_ && region_.kit_band && (v.flags & tl::building::flag_kit) != 0 &&
                          (v.flags & tl::building::flag_kit_band) != 0 &&
                          (v.flags & tl::building::flag_houseboat) == 0 && !part && y0 <= 0.5;
        for (const geometry::WallEdge<V2> w : geometry::walls_of(poly, seam)) {
            const std::size_t i = w.edge;
            const V2 a = w.a;
            const V2 bb = w.b;
            const double ex = bb.x - a.x;
            const double ez = bb.z - a.z;
            const double elen = pm::hypot(ex, ez);
            if (elen < 0.3) continue;
            const V3 nrm = vnorm({ez, 0.0, -ex});
            const std::uint32_t face = out_.add_face(nrm.x, nrm.y, nrm.z);
            const auto e = static_cast<std::uint32_t>(i);
            const auto cell = [&](Kind k, int r, int nrow, int c, int ncol) {
                const double ya = y0 + (((wall_top - y0) * r) / nrow);
                const double yb = y0 + (((wall_top - y0) * (r + 1)) / nrow);
                const double u0 = static_cast<double>(c) / ncol;
                const double u1 = static_cast<double>(c + 1) / ncol;
                add(k, e, static_cast<std::uint32_t>((r * ncol) + c),
                    {(a.x + ((ex * (u0 + u1)) / 2)) + (nrm.x * 0.15), (ya + yb) / 2,
                     (a.z + ((ez * (u0 + u1)) / 2)) + (nrm.z * 0.15)},
                    face);
            };
            // the wall as one cell (460 m away and beyond), then as ncol × nrow cells (nearer), when they differ and
            // its columns are within what their record holds (past them its walls draw it as its one cell near too)
            cell(Kind::wall, 0, 1, 0, 1);
            const int ncol = std::max(1, kt_int(elen / 9));
            const int nrow = std::max(1, std::min(3, kt_int((wall_top - y0) / 7)));
            if (!lean_ && (ncol != 1 || nrow != 1) && ncol <= tl::building::most_wall_cols) {
                for (int r = 0; r < nrow; ++r) {
                    for (int c = 0; c < ncol; ++c) cell(Kind::cell, r, nrow, c, ncol);
                }
            }
            // the band: bh = min(bd['h'], (wall_top - y0) * 0.45), lit at (a + ex * .5 + nrm * .2, y0 + bh / 2)
            if (band) {
                const double bh = pm::min(*region_.kit_band, (wall_top - y0) * 0.45);
                add(Kind::band, e, 0,
                    {(a.x + (ex * .5)) + (nrm.x * .2), y0 + (bh / 2), (a.z + (ez * .5)) + (nrm.z * .2)}, face);
            }
            if (skillion) {
                const double ta = sk_top(a);
                const double tb = sk_top(bb);
                if (pm::max(ta, tb) > wall_top + 0.05) {
                    add(Kind::skillion_wall, e, 0,
                        {((a.x + bb.x) / 2) + (nrm.x * .15), (wall_top + ((ta + tb) / 2)) / 2,
                         ((a.z + bb.z) / 2) + (nrm.z * .15)},
                        face);
                }
            }
            if (windowed && elen > 2.2) wall_windows(v, a, ex, ez, elen, nrm, e, y0, wall_top, modern);
        }
    }

    /// The windows of one wall: a row per level (the shop floor's row too), bays by the wall's length.
    void wall_windows(const Values& v, const V2& a, double ex, double ez, double elen, const V3& nrm, std::uint32_t e,
                      double y0, double wall_top, bool modern) {
        const int lv = static_cast<int>(v.levels); // within tl::building::most_levels (values_of)
        const double fh = (wall_top - y0) / std::max(1, lv);
        const bool paris = region_.paris && !modern && in(v.mat_draw, paris_fronts);
        const int wcols = std::max(1, kt_int(elen / (paris ? 2.9 : modern ? 3.4 : 2.1)));
        // none where its bays pass what its record holds, or where its windows would take the tile past the most a
        // frame draws, as geometry::Builder's walls and number_windows have them (a window's sample is found by its
        // place in the tile's window group)
        if (wcols > tl::building::most_window_cols) return;
        const std::uint64_t own = static_cast<std::uint64_t>(std::max(0, lv)) * static_cast<std::uint64_t>(wcols);
        if (std::uint64_t{windows_before_} + windows.size() + own > tl::building::most_tile_windows) return;
        const std::uint32_t wall = windows.add_face(nrm.x, nrm.y, nrm.z); // the wall's face, in the window group's list
        std::uint32_t k = 0;
        for (int r = 0; r < lv; ++r) {
            double ya = (y0 + (r * fh)) + (fh * (r != 0 ? 0.22 : 0.3));
            double yb = ya + (fh * (r != 0 ? (modern ? 0.62 : 0.58) : 0.5));
            if (paris) {
                ya = (y0 + (r * fh)) + (fh * 0.13);
                yb = ya + (fh * 0.73);
            }
            for (int c = 0; c < wcols; ++c) {
                const double u0 = (c + (modern ? 0.1 : paris ? 0.31 : 0.28)) / wcols;
                const double u1 = (c + (modern ? 0.9 : paris ? 0.69 : 0.72)) / wcols;
                windows.add(Kind::window, source_, record_, ring_edge(e), k++,
                            (a.x + ((ex * (u0 + u1)) / 2)) + (nrm.x * 0.2), (ya + yb) / 2,
                            (a.z + ((ez * (u0 + u1)) / 2)) + (nrm.z * 0.2), wall, solid_);
            }
        }
    }

    /// Amsterdam.roofDir: a skillion's downhill direction, roof:direction when mapped, else out through the longest
    /// wall.
    [[nodiscard]] static V2 roof_dir(const Values& v, std::span<const V2> poly) {
        const std::string d = strip_upper(v.direction.value_or(std::string_view{}));
        std::optional<double> deg = compass(d);
        if (!deg && !d.empty()) deg = leading_number(d);
        if (deg) {
            const double r = pm::radians(*deg);
            return {pm::sin(r), -pm::cos(r)};
        }
        const std::size_t n = poly.size();
        const std::size_t i = longest_last(poly);
        const V2 a = poly[i];
        const V2 c = poly[(i + 1) % n];
        const V2 ce = centroid(poly);
        double nx = c.z - a.z;
        double nz = -(c.x - a.x);
        double ln = pm::hypot(nx, nz);
        if (ln == 0.0) ln = 1.0;
        nx /= ln;
        nz /= ln;
        if ((nx * (((a.x + c.x) / 2) - ce.x)) + (nz * (((a.z + c.z) / 2) - ce.z)) < 0) {
            nx = -nx;
            nz = -nz;
        }
        return {nx, nz};
    }

    /// The roof by its shape, as _draw_building chooses it (no tradition: render tiles carry none).
    void roofs(const Values& v, std::span<const V2> poly, const std::optional<std::string_view>& roof, double h,
               double rh, double wall_top, bool skillion, const V2& dirv, double span) {
        const std::size_t n = poly.size();
        if (is(roof, "pyramidal") && rh != 0.0) {
            const V2 ce = centroid(poly);
            const V3 apex{ce.x, h, ce.z};
            for (std::size_t i = 0; i < n; ++i) {
                const V2 a = poly[i];
                const V2 bb = poly[(i + 1) % n];
                const std::array<V3, 3> tri{V3{a.x, wall_top, a.z}, V3{bb.x, wall_top, bb.z}, apex};
                V3 nr = vnorm(vcross(vsub(tri[1], tri[0]), vsub(tri[2], tri[0])));
                if (nr.y < 0) nr = neg(nr);
                add(Kind::pyramid, static_cast<std::uint32_t>(i), 0, cen(tri), out_.add_face(nr.x, nr.y, nr.z));
            }
        } else if ((is(roof, "gabled") || is(roof, "hipped")) && rh != 0.0) {
            gable_roof(v, poly, is(roof, "hipped"), h, rh, wall_top);
            // a tradition's kit draws its own roof with weather (geometry/Roofs.cpp's kit_roof), never a houseboat's;
            // its eaves the kit's where the loader's roof is gabled or hipped (trad['eaves'], before a
            // quadruple_saltbox is drawn as hipped)
            if ((v.flags & tl::building::flag_kit) != 0 && (v.flags & tl::building::flag_houseboat) == 0) {
                const bool eaved = is(v.roof, "gabled") || is(v.roof, "hipped");
                kit_roof(v, poly, is(roof, "hipped"), h, rh, wall_top, eaved ? region_.kit_eaves.value_or(0.0) : 0.0);
            }
        } else if (skillion) {
            const double s = rh / span;
            const V3 nr = vnorm({dirv.x * s, 1.0, dirv.z * s});
            const V2 ce = centroid(poly);
            add(Kind::skillion, 0, 0, {ce.x, (h - (rh / 2)) + 0.1, ce.z}, out_.add_face(nr.x, nr.y, nr.z));
        } else if (is(roof, "mansard") && rh != 0.0) {
            mansard(poly, h, rh, wall_top);
        } else {
            const V2 ce = centroid(poly); // the top as drawn when the eye is above it: tested whatever the sun
            add(Kind::top, 0, 0, {ce.x, h + 0.05, ce.z}, no_face);
        }
    }

    /// Amsterdam.gableRoof: the ridge along the longest side (across it where roof:orientation says), pulled in at
    /// both ends on a hipped roof; each side gives a slope, a hip's triangle or a gable's wall.
    void gable_roof(const Values& v, std::span<const V2> poly, bool hipped, double h, double rh, double wall_top) {
        const std::size_t n = poly.size();
        const std::size_t i0 = longest_last(poly);
        const V2 a0 = poly[i0];
        const V2 b0 = poly[(i0 + 1) % n];
        double ux = b0.x - a0.x;
        double uz = b0.z - a0.z;
        const double lg = pm::hypot(ux, uz);
        ux /= lg;
        uz /= lg;
        if (is(v.orient, "across")) {
            const double t = ux;
            ux = -uz;
            uz = t;
        }
        const V2 ce = centroid(poly);
        const double cx = ce.x;
        const double cz = ce.z;
        double s0 = ((poly[0].x - cx) * ux) + ((poly[0].z - cz) * uz);
        double s1 = s0;
        for (std::size_t i = 1; i < n; ++i) {
            const double pr = ((poly[i].x - cx) * ux) + ((poly[i].z - cz) * uz);
            s0 = pm::min(s0, pr);
            s1 = pm::max(s1, pr);
        }
        const double inset = hipped ? pm::min(rh, (s1 - s0) / 2) : 0.0;
        const auto on_ridge = [&](const V3& p) {
            const double sv = pm::min(s1 - inset, pm::max(s0 + inset, ((p.x - cx) * ux) + ((p.z - cz) * uz)));
            return V3{cx + (ux * sv), h, cz + (uz * sv)};
        };
        for (std::size_t i = 0; i < n; ++i) {
            const V2 a = poly[i];
            const V2 bb = poly[(i + 1) % n];
            const V3 pa{a.x, wall_top, a.z};
            const V3 pb{bb.x, wall_top, bb.z};
            const V3 qa = on_ridge(pa);
            const V3 qb = on_ridge(pb);
            const auto e = static_cast<std::uint32_t>(i);
            if (dist3(qa, qb) < 0.3 && hipped) {
                const std::array<V3, 3> tri{pa, pb, qa};
                V3 nr = vnorm(vcross(vsub(tri[1], tri[0]), vsub(tri[2], tri[0])));
                if (nr.y < 0) nr = neg(nr);
                add(Kind::hip, e, 0, cen(tri), out_.add_face(nr.x, nr.y, nr.z));
                continue;
            }
            if (dist3(qa, qb) < 0.3) {
                const std::array<V3, 3> tri{pa, pb, V3{(qa.x + qb.x) / 2, h, (qa.z + qb.z) / 2}};
                const V3 nr = vnorm({bb.z - a.z, 0.0, -(bb.x - a.x)});
                const V3 c = cen(tri);
                add(Kind::gable, e, 0, {c.x + (nr.x * .2), c.y, c.z + (nr.z * .2)}, out_.add_face(nr.x, nr.y, nr.z));
                continue;
            }
            const std::array<V3, 4> q{pa, pb, qb, qa};
            V3 nr = vnorm(vcross(vsub(q[1], q[0]), vsub(q[3], q[0])));
            if (nr.y < 0) nr = neg(nr);
            add(Kind::slope, e, 0, cen(q), out_.add_face(nr.x, nr.y, nr.z));
        }
    }

    /// Amsterdam.tradRoof's samples: each gable end facing out (its centroid 0.2 m out along its outward normal), then
    /// each slope or hip from the eaves' ring (its centroid), as geometry/Roofs.cpp's kit_roof lays them out.
    void kit_roof(const Values& v, std::span<const V2> poly, bool hipped, double h, double rh, double wall_top,
                  double eaves) {
        const std::size_t n = poly.size();
        const std::size_t i0 = longest_first(poly);
        double ux = poly[(i0 + 1) % n].x - poly[i0].x;
        double uz = poly[(i0 + 1) % n].z - poly[i0].z;
        double lg = pm::hypot(ux, uz);
        if (lg == 0.0) lg = 1.0;
        ux /= lg;
        uz /= lg;
        if (is(v.orient, "across")) {
            const double t = ux;
            ux = -uz;
            uz = t;
        }
        const V2 ce = centroid(poly);
        double far = std::abs((-(poly[0].x - ce.x) * uz) + ((poly[0].z - ce.z) * ux));
        for (std::size_t i = 1; i < n; ++i) {
            far = pm::max(far, std::abs((-(poly[i].x - ce.x) * uz) + ((poly[i].z - ce.z) * ux)));
        }
        const double slope = rh / pm::max(1.0, far);
        double e = eaves;
        std::optional<std::vector<V2>> offset = e != 0.0 ? offset_ring(poly, e) : std::nullopt;
        if (!offset) e = 0.0;
        const std::vector<V2> ring = offset ? std::move(*offset) : std::vector<V2>(poly.begin(), poly.end());
        const auto extent = [&](std::span<const V2> pp) {
            double s0 = ((pp[0].x - ce.x) * ux) + ((pp[0].z - ce.z) * uz);
            double s1 = s0;
            for (std::size_t i = 1; i < pp.size(); ++i) {
                const double pr = ((pp[i].x - ce.x) * ux) + ((pp[i].z - ce.z) * uz);
                s0 = pm::min(s0, pr);
                s1 = pm::max(s1, pr);
            }
            return std::array<double, 2>{s0, s1};
        };
        if (!hipped) {
            const auto [s0, s1] = extent(poly);
            for (std::size_t i = 0; i < n; ++i) {
                const V2 a = poly[i];
                const V2 bb = poly[(i + 1) % n];
                const double qa = pm::min(s1, pm::max(s0, ((a.x - ce.x) * ux) + ((a.z - ce.z) * uz)));
                const double qb = pm::min(s1, pm::max(s0, ((bb.x - ce.x) * ux) + ((bb.z - ce.z) * uz)));
                if (std::abs(qa - qb) > 0.3) continue;
                const V3 apex{ce.x + ((ux * (qa + qb)) / 2), h, ce.z + ((uz * (qa + qb)) / 2)};
                V3 nr = vnorm({bb.z - a.z, 0.0, -(bb.x - a.x)});
                if (pip(((a.x + bb.x) / 2) + (nr.x * 0.05), ((a.z + bb.z) / 2) + (nr.z * 0.05), poly)) nr = neg(nr);
                const std::array<V3, 3> tri{V3{a.x, wall_top, a.z}, V3{bb.x, wall_top, bb.z}, apex};
                const V3 c = cen(tri);
                add(Kind::gable, static_cast<std::uint32_t>(i), 0, {c.x + (nr.x * .2), c.y, c.z + (nr.z * .2)},
                    out_.add_face(nr.x, nr.y, nr.z));
            }
        }
        const auto [s0, s1] = extent(ring);
        const double ye = wall_top - (e * slope);
        const double inset = hipped ? pm::min(rh + e, (s1 - s0) / 2) : 0.0;
        const auto on_ridge = [&](const V3& p) {
            const double sv = pm::min(s1 - inset, pm::max(s0 + inset, ((p.x - ce.x) * ux) + ((p.z - ce.z) * uz)));
            return V3{ce.x + (ux * sv), h, ce.z + (uz * sv)};
        };
        const std::size_t m = ring.size();
        for (std::size_t i = 0; i < m; ++i) {
            const V3 pa{ring[i].x, ye, ring[i].z};
            const V3 pb{ring[(i + 1) % m].x, ye, ring[(i + 1) % m].z};
            const V3 qa = on_ridge(pa);
            const V3 qb = on_ridge(pb);
            const bool end = dist3(qa, qb) < 0.3;
            if (end && !hipped) continue;
            const std::array<V3, 4> q = end ? std::array<V3, 4>{pa, pb, qa, qa} : std::array<V3, 4>{pa, pb, qb, qa};
            const std::size_t corners = end ? 3 : 4;
            V3 nr = vnorm(vcross(vsub(q[1], q[0]), vsub(q[corners - 1], q[0])));
            if (nr.y < 0) nr = neg(nr);
            add(end ? Kind::hip : Kind::slope, static_cast<std::uint32_t>(i), 0,
                cen(std::span<const V3>(q.data(), corners)), out_.add_face(nr.x, nr.y, nr.z));
        }
    }

    /// Amsterdam.mansard: the steep faces up to the inset top, the dormers in them, and the top.
    void mansard(std::span<const V2> poly, double h, double rh, double wall_top) {
        const std::size_t n = poly.size();
        std::optional<std::vector<V2>> found;
        for (const double dl : {pm::min(1.4, rh * 0.36), pm::min(0.8, rh * 0.22)}) {
            found = inset_ring(poly, dl);
            if (found) break;
        }
        const std::vector<V2> ins = found ? std::move(*found) : std::vector<V2>(poly.begin(), poly.end());
        for (std::size_t i = 0; i < n; ++i) {
            const V2 a = poly[i];
            const V2 bb = poly[(i + 1) % n];
            const V2 ia = ins[i];
            const V2 ib = ins[(i + 1) % n];
            const double elen = dist(a, bb);
            if (elen < 0.3) continue;
            const std::array<V3, 4> q{V3{a.x, wall_top, a.z}, V3{bb.x, wall_top, bb.z}, V3{ib.x, h, ib.z},
                                      V3{ia.x, h, ia.z}};
            V3 nr = vnorm(vcross(vsub(q[1], q[0]), vsub(q[3], q[0])));
            if (nr.y < 0) nr = neg(nr);
            if (std::abs(nr.y) < 1e-3) { // upright: face it outward
                nr = vnorm({bb.z - a.z, 0.0, -(bb.x - a.x)});
                if (pip(((a.x + bb.x) / 2) + (nr.x * 0.05), ((a.z + bb.z) / 2) + (nr.z * 0.05), poly)) nr = neg(nr);
            }
            const V3 c = cen(q);
            const auto e = static_cast<std::uint32_t>(i);
            add(Kind::mansard, e, 0, {c.x + (nr.x * .25), c.y + (nr.y * .25), c.z + (nr.z * .25)},
                out_.add_face(nr.x, nr.y, nr.z));
            if (elen < 2.4 || rh < 2.4) continue;
            const V3 wn = std::abs(nr.y) < 0.999 ? vnorm({nr.x, 0.0, nr.z}) : V3{0.0, 0.0, 1.0};
            const double f = 0.3;
            const double yt = wall_top + pm::min(rh - 0.3, (f * rh) + 1.75);
            add(Kind::dormer, e, 0, {c.x + (wn.x * .4), yt, c.z + (wn.z * .4)}, out_.add_face(wn.x, wn.y, wn.z));
        }
        const V2 ce = centroid(ins);
        add(Kind::mansard_top, 0, 0, {ce.x, h + 0.05, ce.z}, no_face);
    }

    /// Amsterdam.drawHouseboat's walls: the hull at the waterline and the set-back cabin.
    void houseboat(const Values& v, std::span<const V2> poly, std::span<const std::uint8_t> off) {
        const double wy = region_.water_y;
        const V2 ce = centroid(poly);
        const double lo = wy - 0.15;
        const double deck = wy + 0.7;
        const double top = pm::max(deck + 1.6, (wy + 0.3) + v.h);
        std::vector<V2> cab;
        cab.reserve(poly.size());
        for (const V2& p : poly) cab.emplace_back(ce.x + ((p.x - ce.x) * 0.84), ce.z + ((p.z - ce.z) * 0.8));
        boat_walls(Kind::hull, poly, off, lo, deck);
        boat_walls(Kind::cabin, cab, off, deck, top); // the cabin's corners are the hull's, drawn in: the same edges
    }

    void boat_walls(Kind kind, std::span<const V2> pp, std::span<const std::uint8_t> off, double y0, double y1) {
        for (const geometry::WallEdge<V2> w : geometry::walls_of(pp, off)) {
            const std::size_t i = w.edge;
            const V2 a = w.a;
            const V2 c = w.b;
            const double ex = c.x - a.x;
            const double ez = c.z - a.z;
            const double elen = pm::hypot(ex, ez);
            if (elen < 0.2) continue;
            const V3 nrm = vnorm({ez, 0.0, -ex});
            add(kind, static_cast<std::uint32_t>(i), 0,
                {((a.x + c.x) / 2) + (nrm.x * .2), (y0 + y1) / 2, ((a.z + c.z) / 2) + (nrm.z * .2)},
                out_.add_face(nrm.x, nrm.y, nrm.z));
        }
    }

    /// Amsterdam.reflections: each wall of a building within 16 m of a quay, lit by the sample at the real wall's
    /// middle.
    /// `seamed`: its ring has seams (its roof mirrors flat); `off`: the ring's edges nothing stands on (the split's).
    void reflection(const Values& v, std::span<const V2> poly, bool seamed, std::span<const std::uint8_t> seam) {
        const double wy = region_.water_y;
        const bool boat = is(v.btype, "houseboat");
        const double y0 = boat ? wy + 0.3 : v.min;
        const double h = boat ? (v.h + wy) + 0.3 : v.h;
        const double rh = in(v.roof, reflected) && v.roof_h != 0.0 && !seamed ? v.roof_h : 0.0;
        const double top = h - rh;
        for (const geometry::WallEdge<V2> w : geometry::walls_of(poly, seam)) {
            const std::size_t i = w.edge;
            const V2 a = w.a;
            const V2 bb = w.b;
            const double ex = bb.x - a.x;
            const double ez = bb.z - a.z;
            const double elen = pm::hypot(ex, ez);
            if (elen < 0.3) continue;
            const V3 nrm = vnorm({ez, 0.0, -ex});
            add(Kind::reflection, static_cast<std::uint32_t>(i), 0,
                {((a.x + bb.x) / 2) + (nrm.x * .2), (y0 + top) / 2, ((a.z + bb.z) / 2) + (nrm.z * .2)},
                out_.add_face(nrm.x, nrm.y, nrm.z));
        }
    }

    TileSamples& out_;
    const Region& region_;
    Source source_;
    std::uint32_t record_;
    std::uint32_t solid_;
    bool lean_;
    std::uint32_t windows_before_;
    double least_face_;
    /// Where a piece of the record's ring is being sampled: each of its edges' number on the ring.
    std::span<const std::uint32_t> edges_;
};

// ---------------------------------------------------------------- quay walls (Amsterdam.waterLayer)

} // namespace

QuayMark quay_mark(double ax, double az, double bx, double bz) noexcept {
    return {.mx = (ax + bx) / 2, .mz = (az + bz) / 2, .el = dist(V2{ax, az}, V2{bx, bz})};
}

bool deck_near(const QuayMark& q, const Deck& deck) noexcept {
    const auto& bb = deck.box;
    return bb[0] - q.el <= q.mx && q.mx <= bb[1] + q.el && bb[2] - q.el <= q.mz && q.mz <= bb[3] + q.el;
}

std::vector<QuayMark> quay_marks(const TileStart& start) {
    std::vector<QuayMark> out;
    out.reserve(start.quays.size());
    for (const TileStart::Quay& q : start.quays) out.push_back(quay_mark(q.ax, q.az, q.bx, q.bz));
    return out;
}

tiles::Sha256Digest deck_digest(const Deck& deck) {
    tiles::Sha256 h;
    const std::array<std::uint64_t, 2> sizes{deck.x.size(), deck.z.size()};
    h.update(std::as_bytes(std::span(sizes)));
    h.update(std::as_bytes(std::span(deck.x)));
    h.update(std::as_bytes(std::span(deck.z)));
    h.update(std::as_bytes(std::span(&deck.hw, 1)));
    const std::array<std::byte, 1> road{static_cast<std::byte>(deck.road ? 1 : 0)};
    h.update(road);
    h.update(std::as_bytes(std::span(deck.box)));
    return h.finish();
}

tiles::Sha256Digest near_digest(std::span<const QuayMark> quays, std::span<const Deck> decks,
                                std::span<const tiles::Sha256Digest> digests) {
    double x0 = std::numeric_limits<double>::infinity();
    double x1 = -x0;
    double z0 = x0;
    double z1 = -x0;
    double most = 0.0;
    for (const QuayMark& q : quays) {
        if (std::isnan(q.mx) || std::isnan(q.mz) || std::isnan(q.el)) continue; // near no deck
        x0 = std::min(x0, q.mx);
        x1 = std::max(x1, q.mx);
        z0 = std::min(z0, q.mz);
        z1 = std::max(z1, q.mz);
        most = std::max(most, q.el);
    }
    std::vector<tiles::Sha256Digest> hits;
    const double w = most + 1.0;
    for (std::size_t d = 0; d < decks.size(); ++d) {
        const auto& bb = decks[d].box;
        const bool meets = bb[0] <= x1 + w && bb[1] >= x0 - w && bb[2] <= z1 + w && bb[3] >= z0 - w;
        if (!meets) continue;
        if (std::ranges::any_of(quays, [&](const QuayMark& q) { return deck_near(q, decks[d]); })) {
            hits.push_back(digests[d]);
        }
    }
    std::ranges::sort(hits);
    const auto [first, last] = std::ranges::unique(hits);
    hits.erase(first, last);
    tiles::Sha256 h;
    for (const tiles::Sha256Digest& d : hits) h.update(d);
    return h.finish();
}

bool same_ground(const tiles::Frame& frame, const Region& region, const tiles::Frame& f, const Region& r) noexcept {
    return frame.lat0 == f.lat0 && frame.lon0 == f.lon0 && frame.kx == f.kx && frame.kz == f.kz &&
           region.water_y == r.water_y && region.paris == r.paris && region.tone == r.tone &&
           region.no_shadows == r.no_shadows && region.kit_eaves == r.kit_eaves && region.kit_band == r.kit_band;
}

namespace {

/// Whether (x, z) lies under a bridge's deck (waterLayer's underDeck).
[[nodiscard]] bool under_deck(double x, double z, std::span<const Deck> decks) {
    std::vector<V2> ring;
    for (const Deck& dk : decks) {
        const auto& bb = dk.box;
        if (!dk.road) {
            if (bb[0] <= x && x <= bb[1] && bb[2] <= z && z <= bb[3]) {
                ring.clear();
                for (std::size_t i = 0; i < dk.x.size(); ++i) ring.emplace_back(dk.x[i], dk.z[i]);
                if (pip(x, z, ring)) return true;
            }
            continue;
        }
        const bool in_box = bb[0] <= x && x <= bb[1] && bb[2] <= z && z <= bb[3]; // false for a NaN, as the port's
        if (!in_box) continue;
        for (std::size_t i = 0; i + 1 < dk.x.size(); ++i) {
            const double ax = dk.x[i];
            const double az = dk.z[i];
            const double ux = dk.x[i + 1] - ax;
            const double uz = dk.z[i + 1] - az;
            double l2 = (ux * ux) + (uz * uz);
            if (l2 == 0.0) l2 = 1.0;
            const double t = pm::max(0.0, pm::min(1.0, (((x - ax) * ux) + ((z - az) * uz)) / l2));
            if (pm::hypot((ax + (ux * t)) - x, (az + (uz * t)) - z) < dk.hw) return true;
        }
    }
    return false;
}

/// The samples and steps a tile's quay walls may still take (most_tile_quay_samples, most_tile_quay_steps), and the
/// edges left out past them.
struct QuayRoom {
    std::uint64_t samples = most_tile_quay_samples;
    std::uint64_t steps = most_tile_quay_steps;
    std::uint32_t cut = 0;
};

/// One quay edge's samples: its pieces outside bridge decks, each at half the water's depth, and a tall wall's
/// bands where the region draws them. None where they or its steps along a deck would take the tile past `room`, or
/// an edge before it in the tile was left out.
void quay_samples(TileSamples& out, const Region& region, std::uint32_t record, const V2& a, const V2& b, double nx,
                  double nz, double wy, std::span<const Deck> decks, std::vector<QuayPiece>& drawn, QuayRoom& room) {
    struct Piece {
        V2 a;
        V2 b;
    };
    if (room.cut > 0) {
        ++room.cut;
        return;
    }
    std::vector<Piece> pieces;
    const QuayMark mark = quay_mark(a.x, a.z, b.x, b.z);
    const double el = mark.el;
    const bool near_deck = std::ranges::any_of(decks, [&](const Deck& dk) { return deck_near(mark, dk); });
    if (near_deck) {
        const int k = std::max(1, kt_int(el / 2.0));
        if (std::cmp_greater(k, room.steps)) {
            ++room.cut;
            return;
        }
        room.steps -= static_cast<std::uint64_t>(k);
        std::optional<V2> run;
        for (int j = 0; j < k; ++j) {
            const double u0 = static_cast<double>(j) / k;
            const double u1 = static_cast<double>(j + 1) / k;
            if (under_deck(a.x + (((b.x - a.x) * (u0 + u1)) / 2), a.z + (((b.z - a.z) * (u0 + u1)) / 2), decks)) {
                if (run) {
                    pieces.push_back({.a = *run, .b = V2(a.x + ((b.x - a.x) * u0), a.z + ((b.z - a.z) * u0))});
                    run.reset();
                }
            } else if (!run) {
                run = V2{a.x + ((b.x - a.x) * u0), a.z + ((b.z - a.z) * u0)};
            }
        }
        if (run) pieces.push_back({.a = *run, .b = b});
    } else {
        pieces.push_back({.a = a, .b = b});
    }
    const bool bands = region.tone && wy < -2;
    // a tall quay wall in sun: in pieces of about 5 m, three bands high
    const auto columns = [](const Piece& p) { return std::max<std::int64_t>(1, pm::ceil_int(dist(p.a, p.b) / 5.0)); };
    // its samples, counted before any is made, to past the room left at most
    std::uint64_t n = 0;
    for (const Piece& p : pieces) {
        const auto k = static_cast<std::uint64_t>(bands ? columns(p) : 0);
        n += k > room.samples ? room.samples + 1 : 1 + (3 * k);
        if (n > room.samples) {
            ++room.cut;
            return;
        }
    }
    room.samples -= n;
    const std::uint32_t face = out.add_face(nx, 0.0, nz);
    std::uint32_t part = 0;
    for (const Piece& p : pieces) {
        const double px = (p.a.x + p.b.x) / 2;
        const double pz = (p.a.z + p.b.z) / 2;
        drawn.push_back({.record = record, .ax = p.a.x, .az = p.a.z, .bx = p.b.x, .bz = p.b.z, .sample = out.size()});
        out.add(Kind::quay, Source::quay, record, 0, part++, px + (nx * .3), wy / 2, pz + (nz * .3), face, no_solid);
        if (!bands) continue;
        const int k = static_cast<int>(columns(p));
        drawn.back().bands = out.size();
        drawn.back().columns = static_cast<std::uint32_t>(k);
        constexpr int nb = 3;
        for (int j = 0; j < k; ++j) {
            const V2 pa{p.a.x + (((p.b.x - p.a.x) * j) / k), p.a.z + (((p.b.z - p.a.z) * j) / k)};
            const V2 pb{p.a.x + (((p.b.x - p.a.x) * (j + 1)) / k), p.a.z + (((p.b.z - p.a.z) * (j + 1)) / k)};
            for (int m = 0; m < nb; ++m) {
                const double ya = (wy + 0.35) - (((wy + 0.35) * m) / nb);
                const double yb = (wy + 0.35) - (((wy + 0.35) * (m + 1)) / nb);
                out.add(Kind::quay_band, Source::quay, record, 0, part++, ((pa.x + pb.x) / 2) + (nx * .3),
                        (ya + yb) / 2, ((pa.z + pb.z) / 2) + (nz * .3), face, no_solid);
            }
        }
    }
}

/// Appends `w`'s samples to `out`, their faces renumbered.
void append(TileSamples& out, const TileSamples& w) {
    const auto faces = static_cast<std::uint32_t>(out.nx.size());
    out.nx.insert(out.nx.end(), w.nx.begin(), w.nx.end());
    out.ny.insert(out.ny.end(), w.ny.begin(), w.ny.end());
    out.nz.insert(out.nz.end(), w.nz.begin(), w.nz.end());
    for (std::uint32_t i = 0; i < w.size(); ++i) {
        out.add(w.kind[i], w.source[i], w.owner[i], w.edge[i], w.part[i], w.x[i], w.y[i], w.z[i],
                w.face[i] == no_face ? no_face : w.face[i] + faces, w.skip[i]);
    }
}

/// Whether each record of layer `l` lies in a cell of `live` (every record of a layer without cells).
[[nodiscard]] std::vector<std::uint8_t> live_records(const tl::Layer* l, std::uint64_t live) {
    if (l == nullptr) return {};
    std::vector<std::uint8_t> out(l->count, 1);
    for (std::size_t c = 0; c + 1 < l->cell_first.size(); ++c) {
        if (c < 64 && ((live >> c) & 1U) != 0) continue;
        const auto [first, last] = l->cell(c);
        for (std::uint32_t i = first; i < last && i < l->count; ++i) out[i] = 0;
    }
    return out;
}

/// Whether each record of each list (Source's order) lies in a cell of `live`.
[[nodiscard]] std::array<std::vector<std::uint8_t>, 4> kept_of(const tiles::Tile& tile, std::uint64_t live) {
    return {live_records(tile.layer(tl::LayerId::building), live), live_records(tile.layer(tl::LayerId::part), live),
            live_records(tile.layer(tl::LayerId::tree), live), live_records(tile.layer(tl::LayerId::quay), live)};
}

/// Leaves the records outside the cells of `live` (`kept`: kept_of's) to another tile of the scene (make_tile's
/// `live`): their solids out of the tile's (the others' renumbered, and their samples' skips with them), their samples
/// and their trees' crowns lit as their faces turn to the sun, with no march.
void leave_out(const std::array<std::vector<std::uint8_t>, 4>& kept, SunTile& st) {
    const auto held = [&kept](Source src, std::uint32_t record) {
        const std::vector<std::uint8_t>& k = kept.at(static_cast<std::size_t>(src));
        return record >= k.size() || k[record] != 0;
    };
    // the solids the tile keeps, each one's new place
    TileSolids& from = st.solids;
    TileSolids solids;
    std::vector<std::uint32_t> moved(from.size(), no_solid);
    for (std::uint32_t s = 0; s < from.size(); ++s) {
        if (!held(from.source[s], from.record[s])) continue;
        moved[s] = solids.size();
        const std::span<const double> xs = from.xs(s);
        const std::span<const double> zs = from.zs(s);
        solids.x.insert(solids.x.end(), xs.begin(), xs.end());
        solids.z.insert(solids.z.end(), zs.begin(), zs.end());
        solids.first.push_back(static_cast<std::uint32_t>(solids.x.size()));
        solids.h.push_back(from.h[s]);
        solids.min.push_back(from.min[s]);
        solids.source.push_back(from.source[s]);
        solids.record.push_back(from.record[s]);
    }
    st.solids = std::move(solids);
    TileSamples& samples = st.samples;
    for (std::uint32_t i = 0; i < samples.size(); ++i) {
        std::uint32_t& skip = samples.skip[i];
        if (!held(samples.source[i], samples.owner[i])) {
            skip = no_march;
        } else if (skip != no_solid) {
            skip = moved[skip];
        }
    }
}

} // namespace

const char* name_of(Kind kind) noexcept {
    switch (kind) {
    case Kind::wall: return "wall";
    case Kind::cell: return "cell";
    case Kind::skillion_wall: return "skillion_wall";
    case Kind::window: return "window";
    case Kind::pyramid: return "pyramid";
    case Kind::hip: return "hip";
    case Kind::gable: return "gable";
    case Kind::slope: return "slope";
    case Kind::skillion: return "skillion";
    case Kind::top: return "top";
    case Kind::mansard: return "mansard";
    case Kind::dormer: return "dormer";
    case Kind::mansard_top: return "mansard_top";
    case Kind::hull: return "hull";
    case Kind::cabin: return "cabin";
    case Kind::reflection: return "reflection";
    case Kind::quay: return "quay";
    case Kind::quay_band: return "quay_band";
    case Kind::crown: return "crown";
    case Kind::band: return "band";
    case Kind::plain_top: return "plain_top";
    }
    return "?";
}

std::uint32_t TileSamples::add_face(double fx, double fy, double fz) {
    nx.push_back(fx);
    ny.push_back(fy);
    nz.push_back(fz);
    return static_cast<std::uint32_t>(nx.size() - 1);
}

void TileSamples::add(Kind k, Source src, std::uint32_t own, std::uint32_t e, std::uint32_t p, double px, double py,
                      double pz, std::uint32_t f, std::uint32_t s) {
    x.push_back(px);
    y.push_back(py);
    z.push_back(pz);
    face.push_back(f);
    skip.push_back(s);
    kind.push_back(k);
    source.push_back(src);
    owner.push_back(own);
    edge.push_back(static_cast<std::uint16_t>(std::min<std::uint32_t>(e, 0xFFFFU)));
    part.push_back(static_cast<std::uint16_t>(std::min<std::uint32_t>(p, 0xFFFFU)));
}

Region region_of(const tiles::Style& style) noexcept {
    return {.water_y = style.water_y,
            .paris = style.paris,
            .tone = style.tone,
            .no_shadows = style.no_shadows,
            .kit_eaves = style.kit ? std::optional<double>(style.kit->eaves) : std::nullopt,
            .kit_band = style.kit && style.kit->band ? std::optional<double>(style.kit->band->h) : std::nullopt};
}

void collect_decks(const tiles::Tile& tile, const tiles::RenderHead& head, std::uint8_t level, std::vector<Deck>& out) {
    collect_decks(tile, head.frame, level, out);
}

void collect_decks(const tiles::Tile& tile, const tiles::Frame& frame, std::uint8_t level, std::vector<Deck>& out) {
    if (const tl::Layer* roads = tile.layer(tl::LayerId::road)) {
        for (std::uint32_t i = 0; i < roads->count; ++i) {
            if (!roads->boolean(tl::road::bridge, i).value_or(false)) continue;
            const tl::RingView line = roads->ring(tl::road::line, i);
            if (line.size() == 0) continue;
            const double rw = roads->decimal(tl::road::w, i).value_or(0.0);
            Deck d;
            d.road = true;
            d.hw = (rw / 2) + 0.8;
            for (std::size_t k = 0; k < line.size(); ++k) {
                d.x.push_back(frame.x(line.lon[k]));
                d.z.push_back(frame.z(line.lat[k]));
            }
            double x0 = d.x[0];
            double x1 = d.x[0];
            double z0 = d.z[0];
            double z1 = d.z[0];
            for (std::size_t k = 1; k < d.x.size(); ++k) {
                x0 = pm::min(x0, d.x[k]);
                x1 = pm::max(x1, d.x[k]);
                z0 = pm::min(z0, d.z[k]);
                z1 = pm::max(z1, d.z[k]);
            }
            d.box[0] = x0 - rw;
            d.box[1] = x1 + rw;
            d.box[2] = z0 - rw;
            d.box[3] = z1 + rw;
            out.push_back(std::move(d));
        }
    }
    if (const tl::Layer* ground = tile.layer(tl::LayerId::ground)) {
        const std::uint8_t tag_bridge = ground->schema->slot("tag:bridge");
        const std::uint8_t tag_made = ground->schema->slot("tag:man_made");
        std::vector<std::uint32_t> kept;
        std::vector<V2> ring;
        for (std::uint32_t i = 0; i < ground->count; ++i) {
            if (ground->integer(tl::ground::source, i) != tl::ground::source_area) continue;
            const auto bridge = ground->string(tag_bridge, i);
            const bool deck = is(ground->string(tl::ground::kind, i), "bridge") ||
                              is(ground->string(tag_made, i), "bridge") || (bridge.has_value() && *bridge != "no");
            if (!deck) continue;
            ring_at(ground->ring(tl::ground::ring, i), level, frame, kept, ring);
            if (ring.empty()) continue;
            Deck d;
            double x0 = ring[0].x;
            double x1 = ring[0].x;
            double z0 = ring[0].z;
            double z1 = ring[0].z;
            for (const V2& p : ring) {
                d.x.push_back(p.x);
                d.z.push_back(p.z);
                x0 = pm::min(x0, p.x);
                x1 = pm::max(x1, p.x);
                z0 = pm::min(z0, p.z);
                z1 = pm::max(z1, p.z);
            }
            d.box[0] = x0 - 1;
            d.box[1] = x1 + 1;
            d.box[2] = z0 - 1;
            d.box[3] = z1 + 1;
            out.push_back(std::move(d));
        }
    }
}

TileCasters solids_of(const tiles::Tile& tile, const tiles::RenderHead& head, std::uint8_t level) {
    return solids_of(tile, head.frame, level);
}

TileCasters solids_of(const tiles::Tile& tile, const tiles::Frame& frame, std::uint8_t level) {
    TileCasters c;
    const Variants variants = variants_at(tile, level);
    std::vector<std::uint32_t> kept;
    std::vector<V2> poly;
    std::vector<std::uint8_t> seam;
    const double least_face = tl::least_face(tile.header.level);
    for (const auto [layer_id, source] : record_layers) {
        const tl::Layer* l = tile.layer(layer_id);
        if (l == nullptr) continue;
        for (std::uint32_t i = 0; i < l->count; ++i) {
            const Values v = record_at(tile, *l, layer_id, i, variants, level, frame, kept, poly, seam);
            if (!is_solid(source, v, poly)) continue;
            for (const V2& p : poly) {
                c.solids.x.push_back(p.x);
                c.solids.z.push_back(p.z);
            }
            c.solids.first.push_back(static_cast<std::uint32_t>(c.solids.x.size()));
            c.solids.h.push_back(v.h);
            c.solids.min.push_back(v.min);
            c.solids.source.push_back(source);
            c.solids.record.push_back(i);
            if (!is_mirror(v, poly)) continue;
            // the reflections' values: rh where the roof's shape is one they draw, the longest edge a wall stands
            // on (the last of the longest, as max over (dist, k) picks it)
            std::vector<std::uint8_t> off;
            if (!seam.empty()) off = split_of(poly, seam, least_face).off;
            Mirror m{.solid = c.solids.size() - 1,
                     .source = source,
                     .record = i,
                     .h = v.h,
                     .min = v.min,
                     .rh = in(v.roof, reflected) && v.roof_h != 0.0 && seam.empty() ? v.roof_h : 0.0,
                     .levels = v.levels,
                     .wall = v.wall_rgb,
                     .wall_slot = v.wall_slot,
                     .longest = 0,
                     .gabled = is(v.roof, "gabled"),
                     .across = is(v.orient, "across"),
                     .boat = is(v.btype, "houseboat"),
                     .part = v.part_tag,
                     .shape_guessed = v.shape_guessed};
            double longest = -1.0;
            for (const geometry::WallEdge<V2> w : geometry::walls_of(poly, off)) {
                const double d = dist(w.a, w.b);
                if (d >= longest) {
                    longest = d;
                    m.longest = static_cast<std::uint32_t>(w.edge);
                }
            }
            m.off = std::move(off);
            c.mirrors.push_back(std::move(m));
        }
    }
    if (const tl::Layer* trees = tile.layer(tl::LayerId::tree)) {
        for (std::uint32_t i = 0; i < trees->count; ++i) {
            const tl::GridPoint p = trees->point(tl::tree::pos, i);
            c.trees.x.push_back(frame.x(p.lon));
            c.trees.z.push_back(frame.z(p.lat));
            c.trees.h.push_back(trees->decimal(tl::tree::h, i).value_or(0.0));
            c.trees.crown.push_back(trees->decimal(tl::tree::crown, i).value_or(0.0));
            c.trees.gy.push_back(trees->decimal(tl::tree::gy, i).value_or(0.0));
            c.trees.id.push_back(trees->integer(tl::tree::id, i));
        }
    }
    return c;
}

TileStart start_tile(const tiles::Tile& tile, const tiles::RenderHead& head, const Region& region, std::uint8_t level,
                     std::uint64_t live) {
    TileStart start;
    SunTile& st = start.tile;
    st.key = {tile.header.level, tile.header.x, tile.header.y};
    st.level = level;
    const tl::Frame& frame = head.frame;
    // the solids and trees (solids_of: what the grid holds and what casts the ground's shadows)
    TileCasters casters = solids_of(tile, head, level);
    st.solids = std::move(casters.solids);
    st.trees = std::move(casters.trees);
    const Variants variants = variants_at(tile, level);
    std::vector<std::uint32_t> kept;
    std::vector<V2> poly;
    std::vector<std::uint8_t> seam;
    const double least_face = tl::least_face(tile.header.level);
    TileSamples& windows = start.windows;
    std::vector<std::uint32_t> reflections;
    std::uint32_t next_solid = 0;
    const bool lean = tile.header.level < 14; // geometry::Builder's lean: a frame cell's level's tile
    for (const auto [layer_id, source] : record_layers) {
        const tl::Layer* l = tile.layer(layer_id);
        if (l == nullptr) continue;
        for (std::uint32_t i = 0; i < l->count; ++i) {
            const Values v = record_at(tile, *l, layer_id, i, variants, level, frame, kept, poly, seam);
            // its solid, solids_of's next: the same records in the same order
            std::uint32_t solid = no_solid;
            if (is_solid(source, v, poly)) {
                solid = next_solid++;
                ATLAS_ASSERT(st.solids.source[solid] == source && st.solids.record[solid] == i,
                             "solids_of lists the solids in make_tile's order");
            }
            BuildingSamples b(st.samples, region, source, i, solid, lean, windows.size(), least_face);
            b.all(v, poly, seam);
            append(windows, b.windows);
            if (b.mirror != no_face) reflections.push_back(b.mirror);
        }
    }
    if (!reflections.empty())
        st.reflections = std::make_shared<const std::vector<std::uint32_t>>(std::move(reflections));
    // the trees' crowns: 3/4 up, moved toward the sun by the crown's radius when the bucket is known
    st.samples.crowns_first = st.samples.size();
    for (std::uint32_t i = 0; i < st.trees.x.size(); ++i) {
        st.samples.add(Kind::crown, Source::tree, i, 0, 0, st.trees.x[i], st.trees.h[i] * 0.75, st.trees.z[i], no_face,
                       no_solid);
        st.samples.crown_r.push_back(st.trees.crown[i] / 2);
    }
    st.samples.crowns_end = st.samples.size();
    // the quay walls: every water edge with a wall, cut into pieces outside the bridges' decks once they are known
    if (const tl::Layer* quays = tile.layer(tl::LayerId::quay)) {
        for (std::uint32_t i = 0; i < quays->count; ++i) {
            const tl::RingView e = quays->ring(tl::quay::edge, i);
            if (e.size() < 2) continue;
            const V2 a{frame.x(e.lon[0]), frame.z(e.lat[0])};
            const V2 b{frame.x(e.lon[1]), frame.z(e.lat[1])};
            const double ex = b.x - a.x;
            const double ez = b.z - a.z;
            const double lg = pm::hypot(ex, ez);
            double nx = ez / lg;
            double nz = -ex / lg;
            if (quays->boolean(tl::quay::flip, i).value_or(false)) {
                nx = -nx;
                nz = -nz;
            }
            const double wy = quays->decimal(tl::quay::level, i).value_or(region.water_y);
            start.quays.push_back(
                {.record = i, .ax = a.x, .az = a.z, .bx = b.x, .bz = b.z, .nx = nx, .nz = nz, .wy = wy});
        }
    }
    start.live = live;
    if (live != all_cells) start.kept = kept_of(tile, live);
    return start;
}

SunTile finish_tile(TileStart start, const Region& region, std::span<const Deck> decks) {
    SunTile st = std::move(start.tile);
    // the quay walls: every water edge with a wall, in pieces outside the bridges' decks
    std::vector<QuayPiece> pieces;
    QuayRoom room;
    for (const TileStart::Quay& q : start.quays) {
        quay_samples(st.samples, region, q.record, V2{q.ax, q.az}, V2{q.bx, q.bz}, q.nx, q.nz, q.wy, decks, pieces,
                     room);
    }
    // a tile whose quay edges were left out carries its pieces, none of them for those edges, though it has none
    if (!pieces.empty() || room.cut > 0) st.quays = std::make_shared<const std::vector<QuayPiece>>(std::move(pieces));
    st.quays_cut = room.cut;
    if (room.cut > 0) {
        log::warn(
            "vk sun: {}/{}/{} holds quay walls of more samples or deck steps than a tile takes: {} quay edges are "
            "left out",
            st.key.z, st.key.x, st.key.y, room.cut);
    }
    st.samples.windows_first = st.samples.size();
    append(st.samples, start.windows);
    if (start.live != all_cells) leave_out(start.kept, st);
    return st;
}

SunTile make_tile(const tiles::Tile& tile, const tiles::RenderHead& head, const Region& region, std::uint8_t level,
                  std::span<const Deck> decks, std::uint64_t live) {
    return finish_tile(start_tile(tile, head, region, level, live), region, decks);
}

SunTile solids_tile(const tiles::Tile& tile, const tiles::Frame& frame, std::uint8_t level, std::uint64_t live) {
    SunTile st;
    st.key = {tile.header.level, tile.header.x, tile.header.y};
    st.level = level;
    st.whole = false;
    st.solids = solids_of(tile, frame, level).solids;
    if (live != all_cells) leave_out(kept_of(tile, live), st);
    return st;
}

Tallest tile_tallest(const tiles::Tile& tile, std::uint8_t level) {
    Tallest out;
    std::unordered_map<std::uint64_t, std::uint32_t> variants;
    const tl::Layer* var = tile.layer(tl::LayerId::variant);
    if (var != nullptr && level > 0) {
        for (std::uint32_t i = 0; i < var->count; ++i) {
            if (var->integer(tl::variant::tolerance, i) != level) continue;
            const auto layer = static_cast<std::uint64_t>(var->integer(tl::variant::layer, i));
            variants[(layer << 56U) | static_cast<std::uint64_t>(var->integer(tl::variant::index, i))] = i;
        }
    }
    for (const auto layer_id : {tl::LayerId::building, tl::LayerId::part}) {
        const tl::Layer* l = tile.layer(layer_id);
        if (l == nullptr) continue;
        for (std::uint32_t i = 0; i < l->count; ++i) {
            const auto index = static_cast<std::uint64_t>(l->integer(tl::building::index, i));
            const auto it = variants.find((static_cast<std::uint64_t>(layer_id) << 56U) | index);
            const Values v =
                it != variants.end() ? values_of(*var, variant_slots, it->second) : values_of(*l, record_slots, i);
            if (!v.hidden && v.h != 0.0) {
                if (!out.any) out.first = v.h;
                out.any = true;
                if (!std::isnan(v.h)) {
                    out.most = out.numbers ? pm::max(out.most, v.h) : v.h;
                    out.numbers = true;
                }
            }
        }
    }
    return out;
}

double fold_tallest(std::span<const Tallest> tiles) noexcept {
    // Python's max from the first height on (scene_maxh's fold over every record in the tiles' order): NaN for good
    // where the first is NaN, else the largest of the numbers, NaN never taking a number's place
    const auto first = std::ranges::find_if(tiles, &Tallest::any);
    if (first == tiles.end()) return 0.0;
    if (std::isnan(first->first)) return first->first;
    bool any = false;
    double maxh = 0.0;
    for (const Tallest& t : tiles) {
        if (!t.numbers) continue;
        maxh = any ? pm::max(maxh, t.most) : t.most;
        any = true;
    }
    return maxh;
}

tiles::Result<double> scene_maxh(const tiles::Pack& pack, std::uint8_t level, std::uint8_t zoom,
                                 const TallestByChunk& before, TallestByChunk& parts, std::uint64_t& decoded) {
    parts.clear();
    tl::Zstd zstd;
    tl::TileDecoder decoder;
    std::vector<std::byte> raw;
    std::vector<std::byte> scratch;
    Arena arena(1U << 20U, Growth::grows, "sun maxh");
    const auto by_chunk = [](const auto& a, const auto& b) { return a.first < b.first; };
    std::vector<Tallest> tallest;
    for (const tl::ChunkRef& c : pack.chunks().level(zoom)) {
        const std::pair<tiles::Sha256Digest, Tallest> key{c.sha256, {}};
        if (const auto it = std::ranges::lower_bound(before, key, by_chunk);
            it != before.end() && it->first == c.sha256) {
            tallest.push_back(it->second);
        } else {
            arena.reset();
            auto tile = pack.decode(c, zstd, decoder, arena, raw, scratch);
            if (!tile) return std::unexpected(tile.error());
            tallest.push_back(tile_tallest(*tile, level));
            ++decoded;
        }
        parts.emplace_back(c.sha256, tallest.back());
    }
    std::ranges::sort(parts, by_chunk);
    return fold_tallest(tallest);
}

tiles::Result<double> scene_maxh(const tiles::Pack& pack, std::uint8_t level, std::optional<std::uint8_t> zoom) {
    const tl::RenderHead* head = pack.head();
    if (head == nullptr || head->levels.empty()) return 0.0;
    TallestByChunk parts;
    std::uint64_t decoded = 0;
    return scene_maxh(pack, level, zoom.value_or(head->levels.front()), {}, parts, decoded);
}

} // namespace atlas::sun
