// The water's reflections on the host's Vulkan (passes/Reflections.cpp): at the Westerkerk home by day with the sun set
// (no shadow on the water) and at night with the hour's weather (the streaks), the ground drawn alone with its
// reflections and without them. Where the frame without them shows the bare water (wgrad under its tint: nothing later
// on the ground covers it), a pixel whose samples the reflections cover alike is what their group composites there over
// the water, under the tint: the latest face's colour at the group's opacity over wgrad's; a window row's or a
// streak's at its opacity over the face under it (a streak's colour and opacity its gradient's at the pixel's centre);
// and a pixel they leave bare is the bare water. The faces are polygons (a wall's grown by its .3 stroke's half width),
// circles and ellipses, at the standard 4x sample positions, the latest painter slot winning. Held so to the
// reflections the frame decided, their corners where the vertex stage places them (ground_places.hpp), and to the
// twin's.
#if !defined(__ANDROID__)

#include "base/pymath/PyMath.hpp"
#include "passes/Ground.hpp"
#include "tests/ground/ground_draw.hpp"
#include "tests/ground/ground_places.hpp"
#include "tests/ground/ground_support.hpp"
#include "twin/Twin.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace atlas;

namespace {

/// The standard 4x sample positions within a pixel.
constexpr std::array<std::array<double, 2>, 4> samples{
    {{0.375, 0.125}, {0.875, 0.375}, {0.125, 0.625}, {0.625, 0.875}}};

/// A reflection in device px: its polygons (a window rows' path has several) and half stroke, or its circle, or
/// its ellipse (a streak: its opacity and its gradient's stops, ARGB with each stop's opacity in its alpha); its
/// colour, its slot, whether it is drawn at an opacity of its own (a window row, a streak).
struct Face {
    std::vector<std::vector<std::array<double, 2>>> polys;
    double hw = 0;
    bool circle = false;
    bool ellipse = false;
    double cx = 0;
    double cy = 0;
    double rx = 0;
    double ry = 0;
    double opacity = 1;
    std::array<std::uint32_t, 3> stops{};
    std::uint32_t colour = 0;
    std::uint32_t slot = 0;
    bool sheer = false;
};

/// Whether x lies in the convex polygon or within hw of it, and how far it lies from that shape's boundary.
std::pair<bool, double> polygon_at(const std::vector<std::array<double, 2>>& p, double hw, double x, double y) {
    double twice = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const auto& a = p[i];
        const auto& b = p[(i + 1) % p.size()];
        twice += (a[0] * b[1]) - (b[0] * a[1]);
    }
    const double sgn = twice >= 0 ? 1.0 : -1.0;
    bool inside = true;
    double nearest = 1e30;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const auto& a = p[i];
        const auto& b = p[(i + 1) % p.size()];
        const double ex = b[0] - a[0];
        const double ey = b[1] - a[1];
        const double qx = x - a[0];
        const double qy = y - a[1];
        if (sgn * ((ex * qy) - (ey * qx)) < 0) inside = false;
        const double l2 = (ex * ex) + (ey * ey);
        const double t = l2 > 0 ? std::clamp(((qx * ex) + (qy * ey)) / l2, 0.0, 1.0) : 0.0;
        nearest = std::min(nearest, pymath::hypot(qx - (ex * t), qy - (ey * t)));
    }
    const bool covered = inside || (hw > 0 && nearest <= hw);
    return {covered, inside && hw == 0 ? nearest : std::abs(nearest - hw)};
}

/// Whether a face covers (x, y), and how far (x, y) lies from its boundary (an ellipse's: along its smaller radius).
std::pair<bool, double> face_at(const Face& f, double x, double y) {
    if (f.circle) {
        const double d = pymath::hypot(x - f.cx, y - f.cy);
        return {d <= f.rx, std::abs(d - f.rx)};
    }
    if (f.ellipse) {
        const double u = pymath::hypot((x - f.cx) / f.rx, (y - f.cy) / f.ry);
        return {u <= 1.0, std::abs(u - 1.0) * std::min(f.rx, f.ry)};
    }
    bool covered = false;
    double from = 1e30;
    for (const auto& p : f.polys) {
        const auto [c, d] = polygon_at(p, f.hw, x, y);
        covered = covered || c;
        from = std::min(from, d);
    }
    return {covered, from};
}

/// What a sample shows of the reflections: the latest face (its index + 1; 0: none), the latest opaque one, and how
/// many faces at an opacity of their own lie over that.
struct Top {
    std::uint32_t top = 0;
    std::uint32_t opaque = 0;
    std::uint32_t sheers = 0;
    friend bool operator==(const Top&, const Top&) = default;
};

std::array<double, 3> channels(std::uint32_t argb) {
    return {static_cast<double>((argb >> 16U) & 0xFFU), static_cast<double>((argb >> 8U) & 0xFFU),
            static_cast<double>(argb & 0xFFU)};
}

std::array<double, 3> channels(const style::Rgb8& c) {
    return {static_cast<double>(c.r), static_cast<double>(c.g), static_cast<double>(c.b)};
}

/// A streak's colour and opacity at the pixel centred on (x, y): its gradient's stops at 0, .5 and 1 interpolated,
/// each channel and the opacity apart, at its distance from the centre in radii, times its own opacity.
std::pair<std::array<double, 3>, double> streak_at(const Face& f, double x, double y) {
    const double u = std::clamp(pymath::hypot((x - f.cx) / f.rx, (y - f.cy) / f.ry), 0.0, 1.0);
    const std::size_t from = u <= 0.5 ? 0 : 1;
    const double k = (u - (0.5 * static_cast<double>(from))) / 0.5;
    const std::array<double, 3> a = channels(f.stops[from]);
    const std::array<double, 3> b = channels(f.stops[from + 1]);
    const double oa = static_cast<double>(f.stops[from] >> 24U) / 255.0;
    const double ob = static_cast<double>(f.stops[from + 1] >> 24U) / 255.0;
    std::array<double, 3> c{};
    for (std::size_t i = 0; i < 3; ++i) c[i] = a[i] + ((b[i] - a[i]) * k);
    return {c, (oa + ((ob - oa) * k)) * f.opacity};
}

/// The reflections the frame decided, each at its slot: a wall's, a gable's and a window rows' faces where the vertex
/// stage places their corners, a tree's circles and a streak's ellipse as decided.
std::vector<Face> decided_faces(const passes::Ground& g, const frame::FrameState& state) {
    using Kind = passes::Reflection::Kind;
    const passes::GroundFrame& f = g.decided();
    const test::Places places(state);
    const auto density = static_cast<double>(state.block.camera.frame.z);
    std::vector<Face> out;
    for (std::uint32_t j = 0; j < f.reflections.size(); ++j) {
        const passes::Reflection& e = f.reflections[j];
        const passes::DrawnTile& t = f.tiles[e.tile];
        const tiles::ReflectionsStyle& rs = t.ground->reflection_style;
        Face face;
        face.slot = g.slot(geometry::group::reflection, j, 0);
        face.colour = e.colour;
        if (e.kind == Kind::tree) {
            face.circle = true;
            for (const passes::ReflectionCircle& c : std::span(f.reflection_circles).subspan(e.first, e.count)) {
                face.cx = c.cx * density;
                face.cy = c.cy * density;
                face.rx = c.r * density;
                out.push_back(face);
            }
            continue;
        }
        if (e.kind == Kind::streak) {
            const passes::ReflectionStreak& k = f.reflection_streaks[e.first];
            face.ellipse = true;
            face.sheer = true;
            face.cx = k.cx * density;
            face.cy = k.cy * density;
            face.rx = k.rx * density;
            face.ry = k.ry * density;
            face.opacity = k.opacity;
            for (std::size_t i = 0; i < face.stops.size(); ++i) {
                face.stops[i] = passes::stop_argb(rs.streak[i], rs.streak_opacity[i]);
            }
            out.push_back(face);
            continue;
        }
        for (const passes::ReflectionFace& q : std::span(f.reflection_faces).subspan(e.first, e.count)) {
            const std::vector<view::Point> at = places.face(t, std::span<const view::Vec3>(q.q).first(q.n));
            if (!at.empty()) face.polys.push_back(places.device(at));
        }
        if (face.polys.empty()) continue;
        if (e.kind == Kind::wall) face.hw = 0.3 * density / 2;
        if (e.kind == Kind::windows) {
            face.opacity = rs.windows_opacity;
            face.sheer = rs.windows_opacity < 1.0;
        }
        out.push_back(std::move(face));
    }
    return out;
}

/// What a frame's reflections came to: its faces, pixels of bare water, those the reflections wholly cover (and those
/// of them under a face at an opacity of its own, and under a streak), their colours told apart by a boundary's sample,
/// and wrong; the pixels they leave bare that are not the water's.
struct Tally {
    std::size_t faces = 0;
    std::size_t bare = 0;
    std::size_t whole = 0;
    std::size_t sheer = 0;
    std::size_t streak = 0;
    std::size_t boundary = 0;
    std::size_t wrong = 0;
    std::size_t stray = 0;
    double farthest = 0; ///< the most levels a wholly covered pixel away from every boundary lies from its colour
    std::string first;
};

/// The home's reflections held to the twin's, and to those its frame decided.
struct Home {
    Tally twins;
    Tally decided;
};

/// The home drawn in `theme` with its reflections and without, held to both; none if it was not drawn.
std::optional<Home> home(const test::Session& session, const std::string& dir, const style::ThemeBlock& theme) {
    const style::CameraState camera = test::home_camera();
    std::vector<Face> twins;
    std::vector<Face> decided;
    double group = 0;
    double tint = 0;
    double wgrad_y1 = 0;
    double wgrad_y2 = 0;
    style::ThemeBlock th{};
    const auto a = test::draw_ground(
        session, camera, theme, dir, "amsterdam",
        [&](passes::Ground& g, const frame::FrameState& state) {
            twin::Stream s;
            g.emit(state, s, passes::Ground::phase_opaque);
            const twin::Decoded d = twin::decode(s.bytes());
            REQUIRE(d.error.empty());
            const passes::GroundFrame& f = g.decided();
            REQUIRE(!f.reflections.empty());
            const tiles::ReflectionsStyle& rs = f.tiles[f.reflections.front().tile].ground->reflection_style;
            group = f.night ? rs.opacity[1] : rs.opacity[0];
            tint = f.night ? 0.04 : 0.12;
            wgrad_y1 = f.wgrad_y1;
            wgrad_y2 = f.wgrad_y2;
            th = state.theme;
            const auto density = static_cast<double>(state.block.camera.frame.z);
            const std::uint32_t first = g.slot(geometry::group::reflection, 0, 0);
            const auto count = static_cast<std::uint32_t>(f.reflections.size());
            for (const twin::Element& e : d.document.elements) {
                if (e.layer != twin::Layer::ground) continue;
                if (e.slot < first || e.slot >= first + count) continue;
                Face face;
                face.slot = e.slot;
                face.colour = e.style.fill.argb;
                if (e.kind == twin::Op::circle) {
                    face.circle = true;
                    face.cx = static_cast<double>(e.points[0].x) * density;
                    face.cy = static_cast<double>(e.points[0].y) * density;
                    face.rx = static_cast<double>(e.points[1].x) * density;
                    twins.push_back(face);
                    continue;
                }
                if (e.kind == twin::Op::ellipse) {
                    REQUIRE(e.style.fill.kind == twin::Paint::Kind::gradient);
                    const twin::Document::GradientDef& gd =
                        d.document.gradients[static_cast<std::size_t>(e.style.fill.ref)];
                    REQUIRE(gd.colours.size() == 3);
                    face.ellipse = true;
                    face.sheer = true;
                    face.cx = static_cast<double>(e.points[0].x) * density;
                    face.cy = static_cast<double>(e.points[0].y) * density;
                    face.rx = static_cast<double>(e.points[1].x) * density;
                    face.ry = static_cast<double>(e.points[1].y) * density;
                    face.opacity = static_cast<double>(e.node.opacity);
                    face.stops = {gd.colours[0], gd.colours[1], gd.colours[2]};
                    twins.push_back(face);
                    continue;
                }
                if (e.kind != twin::Op::path) continue;
                face.sheer = e.node.opacity < 1.0F;
                face.opacity = static_cast<double>(e.node.opacity);
                face.hw = e.style.stroke.kind == twin::Paint::Kind::none
                              ? 0.0
                              : static_cast<double>(e.style.stroke_width) * density / 2;
                std::size_t start = 0;
                for (const std::uint32_t end : e.subpath_ends) {
                    std::vector<std::array<double, 2>> p;
                    p.reserve(end - start);
                    for (std::size_t k = start; k < end; ++k) {
                        p.push_back({static_cast<double>(e.points[k].x) * density,
                                     static_cast<double>(e.points[k].y) * density});
                    }
                    face.polys.push_back(std::move(p));
                    start = end;
                }
                twins.push_back(std::move(face));
            }
            decided = decided_faces(g, state);
        },
        40, [](passes::Ground& g) { g.draw_wind_glints(false); });
    ATLAS_REQUIRE_OR_RETURN(std::nullopt, a.has_value(), "the home was not drawn with its reflections");
    for (const std::string& m : session.take_messages()) CHECK_MESSAGE(false, m);
    const auto b = test::draw_ground(session, camera, theme, dir, "amsterdam", {}, 40, [](passes::Ground& g) {
        g.draw_reflections(false);
        g.draw_wind_glints(false);
    });
    ATLAS_REQUIRE_OR_RETURN(std::nullopt, b.has_value(), "the home was not drawn without its reflections");
    CHECK(b->decided.reflections.empty());
    const std::uint32_t w = a->pixels.width;
    const std::uint32_t h = a->pixels.height;
    const auto density = static_cast<double>(camera.density);
    const std::array<double, 3> top = channels(th.water_top);
    const std::array<double, 3> bottom = channels(th.water_bottom);
    const std::array<double, 3> water = channels(th.water);
    // wgrad at a row's pixel centres, and under the tint: the bare water
    const auto water_at = [&](std::size_t row) {
        const double css_y = (static_cast<double>(row) + 0.5) / density;
        const double t = wgrad_y2 != wgrad_y1 ? std::clamp((css_y - wgrad_y1) / (wgrad_y2 - wgrad_y1), 0.0, 1.0)
                                              : (css_y < wgrad_y1 ? 0.0 : 1.0);
        std::array<std::array<double, 3>, 2> out{};
        for (std::size_t c = 0; c < 3; ++c) {
            out[0][c] = top[c] + ((bottom[c] - top[c]) * t);
            out[1][c] = (out[0][c] * (1 - tint)) + (water[c] * tint);
        }
        return out;
    };
    // the pixels of bare water without the reflections, and their neighbours too (where the water's clip cuts a pixel,
    // the land or the quay on its other samples may look as dark as the water at night)
    std::vector<std::uint8_t> plain_water(std::size_t{w} * h, 0);
    for (std::size_t i = 0; i < std::size_t{w} * h; ++i) {
        const std::array<double, 3> plain = water_at(i / w)[1];
        const std::uint8_t* pb = &b->pixels.rgba[i * 4];
        bool is_bare = true;
        for (std::size_t c = 0; c < 3; ++c) is_bare = is_bare && std::abs(static_cast<double>(pb[c]) - plain[c]) <= 2;
        plain_water[i] = is_bare ? 1 : 0;
    }
    const auto bare_around = [&](std::size_t row, std::size_t column) {
        if (row == 0 || column == 0 || row + 1 >= h || column + 1 >= w) return false;
        for (std::size_t y = row - 1; y <= row + 1; ++y) {
            for (std::size_t x = column - 1; x <= column + 1; ++x) {
                if (plain_water[(y * w) + x] == 0) return false;
            }
        }
        return true;
    };
    const auto held_to = [&](std::vector<Face> faces) {
        Tally out;
        out.faces = faces.size();
        std::ranges::stable_sort(faces, {}, &Face::slot);
        // each sample's reflections, and whether it lies within a print step (0.1 CSS px) of a face's boundary, where
        // the GPU's float corners may print a step off the CPU's
        const double step = 0.1 * density;
        std::vector<std::array<Top, 4>> tops(std::size_t{w} * h);
        std::vector<std::uint8_t> near_edge(std::size_t{w} * h, 0);
        for (std::uint32_t fi = 0; fi < faces.size(); ++fi) {
            const Face& f = faces[fi];
            double x0 = f.cx - f.rx;
            double x1 = f.cx + f.rx;
            double y0 = f.cy - (f.ellipse ? f.ry : f.rx);
            double y1 = f.cy + (f.ellipse ? f.ry : f.rx);
            if (!f.circle && !f.ellipse) {
                x0 = y0 = 1e30;
                x1 = y1 = -1e30;
                for (const auto& p : f.polys) {
                    for (const auto& q : p) {
                        x0 = std::min(x0, q[0]);
                        x1 = std::max(x1, q[0]);
                        y0 = std::min(y0, q[1]);
                        y1 = std::max(y1, q[1]);
                    }
                }
            }
            const double grow = f.hw + 1;
            for (auto y = static_cast<std::int64_t>(std::max(0.0, std::floor(y0 - grow)));
                 y <= static_cast<std::int64_t>(std::min(static_cast<double>(h) - 1, std::floor(y1 + grow))); ++y) {
                for (auto x = static_cast<std::int64_t>(std::max(0.0, std::floor(x0 - grow)));
                     x <= static_cast<std::int64_t>(std::min(static_cast<double>(w) - 1, std::floor(x1 + grow))); ++x) {
                    const std::size_t i = (static_cast<std::size_t>(y) * w) + static_cast<std::size_t>(x);
                    for (std::size_t k = 0; k < samples.size(); ++k) {
                        const auto [covered, from] =
                            face_at(f, static_cast<double>(x) + samples[k][0], static_cast<double>(y) + samples[k][1]);
                        if (from < step) near_edge[i] = 1;
                        if (!covered) continue;
                        Top& t = tops[i][k];
                        if (t.top == fi + 1) continue; // a path's faces cover a sample once
                        t.top = fi + 1;
                        if (f.sheer) {
                            ++t.sheers;
                        } else {
                            t.opaque = fi + 1;
                            t.sheers = 0;
                        }
                    }
                }
            }
        }
        for (std::size_t i = 0; i < std::size_t{w} * h; ++i) {
            const std::size_t row = i / w;
            const std::size_t column = i % w;
            if (!bare_around(row, column)) continue;
            const auto [wg, plain] = water_at(row);
            const std::uint8_t* pb = &b->pixels.rgba[i * 4];
            const std::uint8_t* pa = &a->pixels.rgba[i * 4];
            ++out.bare;
            const std::array<Top, 4>& s = tops[i];
            if (s[1] != s[0] || s[2] != s[0] || s[3] != s[0]) continue;
            std::array<double, 3> want = plain;
            if (s[0].top == 0) {
                // none of its samples: the bare water
                bool same = true;
                for (std::size_t c = 0; c < 3; ++c) same = same && pa[c] == pb[c];
                if (!same && near_edge[i] == 0) ++out.stray;
                continue;
            }
            if (s[0].sheers > 1) continue; // a row or a streak over another: not composited here
            ++out.whole;
            // the group's layer at the sample (premultiplied), composited at the group's opacity over wgrad, under the
            // tint
            std::array<double, 3> layer{};
            double alpha = 1;
            const Face& f = faces[s[0].top - 1];
            std::array<double, 3> fc = channels(f.colour);
            double fa = f.opacity;
            if (f.ellipse) {
                ++out.streak;
                const auto [c, o] = streak_at(f, static_cast<double>(column) + 0.5, static_cast<double>(row) + 0.5);
                fc = c;
                fa = o;
            }
            if (!f.sheer) {
                layer = fc;
            } else {
                ++out.sheer;
                if (s[0].opaque != 0) {
                    const std::array<double, 3> under = channels(faces[s[0].opaque - 1].colour);
                    for (std::size_t c = 0; c < 3; ++c) layer[c] = (fc[c] * fa) + (under[c] * (1 - fa));
                } else {
                    for (std::size_t c = 0; c < 3; ++c) layer[c] = fc[c] * fa;
                    alpha = fa;
                }
            }
            for (std::size_t c = 0; c < 3; ++c) {
                const double comp = (layer[c] * group) + (wg[c] * (1 - (group * alpha)));
                want[c] = (comp * (1 - tint)) + (water[c] * tint);
            }
            double worst = 0;
            for (std::size_t c = 0; c < 3; ++c) worst = std::max(worst, std::abs(static_cast<double>(pa[c]) - want[c]));
            if (near_edge[i] == 0) out.farthest = std::max(out.farthest, worst);
            // two levels; under a window row or a streak half a level where the water or the face under it was written
            // and a level a blend, its own and the tint's (lavapipe blends 8-bit targets in fixed point)
            if (worst <= (f.sheer ? 2.5 : 2.0)) continue;
            if (near_edge[i] != 0) {
                ++out.boundary;
                continue;
            }
            if (out.wrong == 0) {
                out.first =
                    std::format("pixel {} {}: {} {} {}, the reflections' {:.1f} {:.1f} {:.1f} (face #{:06x}{})", column,
                                row, int(pa[0]), int(pa[1]), int(pa[2]), want[0], want[1], want[2],
                                f.colour & 0xFFFFFFU, f.ellipse ? ", a streak" : (f.sheer ? ", a window row" : ""));
            }
            ++out.wrong;
        }
        return out;
    };
    return Home{.twins = held_to(std::move(twins)), .decided = held_to(std::move(decided))};
}

} // namespace

TEST_CASE("ground: the reflections composite as their group over the water, sample for sample") {
    const std::string dir = test::environment("ATLAS_TILES_DIR");
    if (dir.empty()) {
        MESSAGE("ATLAS_TILES_DIR is not set: the reflections are not drawn over the bundled packs here");
        return;
    }
    auto session = test::open_session();
    if (!session) return;
    style::ThemeBlock day = test::sunny();
    day.sun_vector = {0.0, -1.0, 0.0};
    day.sun_elevation = -5.0;
    const std::array<std::pair<const char*, style::ThemeBlock>, 2> moments{
        {{"home by day, the sun set", day}, {"home at night", test::night_weather()}}};
    for (const auto& [label, theme] : moments) {
        const std::optional<Home> drawn = home(*session, dir, theme);
        ATLAS_REQUIRE(drawn.has_value(), std::string(label));
        const std::array<std::pair<std::string, const Tally*>, 2> held{
            {{"the twin's", &drawn->twins}, {"as decided", &drawn->decided}}};
        for (const auto& [whose, tally] : held) {
            const Tally& t = *tally;
            CAPTURE(whose);
            MESSAGE(std::string(label) << ": " << t.faces << " reflections' faces, circles and streaks, " << whose
                                       << "; " << t.bare << " pixels of bare water without them, " << t.whole
                                       << " of them wholly the reflections' (" << t.sheer
                                       << " under a window row or a streak, " << t.streak
                                       << " a streak's): " << t.boundary
                                       << " another colour by a sample within a print step of a boundary, " << t.wrong
                                       << " otherwise, the farthest " << std::format("{:.2f}", t.farthest)
                                       << " levels away; " << t.stray << " left bare but not the water's");
            CHECK(t.faces > 200);
            CHECK(t.whole > 2000);
            CHECK(t.sheer > 100);
            CHECK_MESSAGE(t.wrong == 0, t.first);
            CHECK(t.boundary <= t.whole / 1000);
            CHECK(t.stray == 0);
        }
    }
}

#endif
