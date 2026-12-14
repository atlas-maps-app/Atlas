// What the app has chosen, shown by its own shape (passes/Chosen.hpp).
#include "passes/Chosen.hpp"

#include "base/log.hpp"
#include "base/pymath/PyMath.hpp"
#include "frame/FrameBuilder.hpp"
#include "frame/FrameLayout.hpp"
#include "gen/spirv/overlay/chosen.hpp"
#include "gpu/Descriptors.hpp"
#include "passes/PlacePoint.hpp"
#include "scene/House.hpp"
#include "view/Camera.hpp"

#include <mapbox/earcut.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>

namespace atlas::passes {

namespace {

namespace cs = layouts::overlay_chosen;

constexpr std::size_t segment_bytes = sizeof(cs::ChosenSegment);
constexpr std::size_t corner_bytes = sizeof(cs::ChosenPoint);
constexpr std::size_t segments_slot_bytes = Chosen::max_segments * segment_bytes;
constexpr std::size_t corners_slot_bytes = Chosen::max_corners * corner_bytes;

/// The kinds of draw (chosen.slang's CHOSEN_).
constexpr std::uint32_t kind_fill = 0;
constexpr std::uint32_t kind_stroke = 1;
constexpr std::uint32_t kind_rim = 2;
constexpr std::uint32_t kind_through = 3;
constexpr std::uint32_t kind_glow = 4;

/// A colour, premultiplied sRGB 0 to 1.
using Colour = std::array<float, 4>;

/// 0xRRGGBB lifted toward white by `lift`, at alpha `alpha`, premultiplied.
[[nodiscard]] Colour lifted(std::uint32_t rgb, double lift, double alpha) noexcept {
    const auto channel = [&](std::uint32_t shift) {
        const double c = static_cast<double>((rgb >> shift) & 0xFFU) / 255.0;
        return static_cast<float>((c + ((1.0 - c) * lift)) * alpha);
    };
    return {channel(16U), channel(8U), channel(0U), static_cast<float>(alpha)};
}

/// 0xAARRGGBB, premultiplied.
[[nodiscard]] Colour premultiplied(std::uint32_t argb) noexcept {
    const double a = static_cast<double>((argb >> 24U) & 0xFFU) / 255.0;
    return lifted(argb & 0xFF'FFFFU, 0.0, a);
}

/// The box round a shape's points on the screen: how far it spans (device px, its longer side).
struct Span {
    double x0 = std::numeric_limits<double>::infinity();
    double y0 = std::numeric_limits<double>::infinity();
    double x1 = -std::numeric_limits<double>::infinity();
    double y1 = -std::numeric_limits<double>::infinity();
    void add(const std::optional<view::Vec2>& p) noexcept {
        if (!p) return;
        x0 = std::min(x0, p->x);
        y0 = std::min(y0, p->y);
        x1 = std::max(x1, p->x);
        y1 = std::max(y1, p->y);
    }
    [[nodiscard]] bool empty() const noexcept { return x1 < x0; }
    [[nodiscard]] float px() const noexcept { return static_cast<float>(std::max(x1 - x0, y1 - y0)); }
};

} // namespace

Chosen::~Chosen() { Chosen::release(); }

std::uint32_t Chosen::ground_slots(const frame::FrameState& state) const {
    if (!made_ || state.chosen == nullptr || state.chosen->shapes.empty() || !state.view.has_value()) return 0;
    if (place_frame(state) == nullptr || places_on_sphere(state)) return 0;
    return 1;
}

void Chosen::make_fills(const frame::Chosen& chosen) {
    fills_.clear();
    filled_for_ = &chosen;
    for (std::size_t i = 0; i < chosen.shapes.size(); ++i) {
        const frame::GroundShape& g = chosen.shapes[i];
        if (g.line || g.rings.empty() || g.rings.front().size() < 3 || ((g.fill >> 24U) & 0xFFU) == 0) continue;
        // its rings on a plane about its first point (east and north, degrees of latitude): earcut's triangles there
        // are the street's, the corners kept as places
        const double k = pymath::cos(pymath::radians(g.rings.front().front()[0]));
        std::vector<std::vector<std::array<double, 2>>> plane;
        std::vector<std::array<double, 2>> places;
        for (const std::vector<std::array<double, 2>>& ring : g.rings) {
            std::size_t n = ring.size();
            if (n >= 2 && ring.front() == ring.back()) --n; // closed by its first point
            if (n < 3) continue;
            std::vector<std::array<double, 2>>& p = plane.emplace_back();
            for (std::size_t j = 0; j < n; ++j) {
                p.push_back({ring[j][1] * k, ring[j][0]});
                places.push_back(ring[j]);
            }
        }
        if (plane.empty()) continue;
        const std::vector<std::uint32_t> triangles = mapbox::earcut<std::uint32_t>(plane);
        Fill f{.shape = i, .corners = {}};
        f.corners.reserve(triangles.size());
        for (const std::uint32_t t : triangles) f.corners.push_back(places[t]);
        fills_.push_back(std::move(f));
    }
}

void Chosen::update(const frame::FrameState& state) {
    Slot& s = slots_.at(state.slot & 1U);
    s.segments.clear();
    s.corners.clear();
    s.fills = {};
    s.strokes = {};
    s.glows = {};
    s.rims = {};
    s.through = {};
    s.ground_slot = first_ground_slot();
    gathered_.clear();
    just_made_ = false;
    const frame::Chosen* chosen = state.chosen;
    // The pipelines: their making started with the first frame something is chosen; once done, the frame after this
    // one draws (this one's painter slots were laid out without the pass's).
    if (making_ && done_.load(std::memory_order_acquire)) {
        if (maker_.joinable()) maker_.join();
        making_ = false;
        const double ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - making_started_).count();
        if (making_result_) {
            made_ = std::move(*making_result_);
            just_made_ = true;
            log::info("vk chosen: {} pipelines made with the first frame something was chosen ({:.1f} ms in the "
                      "driver, {:.0f} ms until a frame took them)",
                      making_stats_.count, making_stats_.ms, ms);
        } else {
            failed_ = true;
            log::warn("vk chosen: its pipelines were not made, the pins stay: {}", making_result_.error().text());
        }
        making_result_ = nullptr;
        return;
    }
    if (chosen == nullptr || !state.view.has_value()) return;
    if (!made_) {
        if (!making_ && !failed_ && later_.has_value() && later_->output != nullptr) {
            making_ = true;
            making_started_ = std::chrono::steady_clock::now();
            done_.store(false, std::memory_order_relaxed);
            making_stats_ = {};
            maker_ = std::jthread([this, later = *later_] {
                making_result_ = make(later, making_stats_);
                done_.store(true, std::memory_order_release);
            });
        }
        return;
    }
    const view::View& view = *state.view;
    const double density = view.device().density;
    const bool night = shaders::theme_has(state.block.theme, shaders::THEME_NIGHT);
    const bool rim_on = (chosen->look & frame::chosen_look::rim) != 0;
    const bool glow_on = night && (chosen->look & frame::chosen_look::glow) != 0;
    // What each shape's look asks of the buffers, and what of it they hold: the ground shapes', then the chosen
    // outlines'. A shape goes into them whole or not at all, and counts as shown (its pin gives way) only when whole:
    // never neither, whatever the app sends.
    for (const frame::GroundShape& g : chosen->shapes) gathered_.push_back({.key = g.key});
    const std::size_t outlines_at = gathered_.size();
    for (const frame::FrameState::ChosenOutline& o : state.chosen_outlines) gathered_.push_back({.key = o.key});
    const auto segment = [&s](Gathered& t, const std::array<float, 3>& a, const std::array<float, 3>& b, double half,
                              double reach, const Colour& colour) {
        if (s.segments.size() >= max_segments) return;
        s.segments.push_back({.a = {a[0], a[1], a[2], static_cast<float>(half)},
                              .b = {b[0], b[1], b[2], static_cast<float>(reach)},
                              .colour = {colour[0], colour[1], colour[2], colour[3]}});
        ++t.put;
    };

    // The buildings first: a building's rim is a few segments, and at the core's bounds the strokes of one long street
    // must not take every rim. Each one whole or not at all, the chosen one before the listed: its glow's (at night)
    // and its rim's segments, the top of its walls and its base and corners, three a corner each.
    fits_.assign(state.chosen_outlines.size(), false);
    std::size_t room = max_segments;
    for (const bool listed : {false, true}) {
        for (std::size_t j = 0; j < state.chosen_outlines.size(); ++j) {
            const frame::FrameState::ChosenOutline& o = state.chosen_outlines[j];
            if (o.listed != listed || o.outline == nullptr) continue;
            const std::size_t need = 3 * o.outline->ring.size() * ((rim_on ? 1U : 0U) + (glow_on ? 1U : 0U));
            gathered_.at(outlines_at + j).wanted = static_cast<std::uint32_t>(need);
            if (need > room) continue; // left out whole: its pin stays
            fits_[j] = true;
            room -= need;
        }
    }
    // The rims (and their glows at night) of the chosen buildings the cover draws: listed ones first, the chosen one
    // over them. Each the top of its walls (`top`), else its base and its corners.
    const auto rims = [&](double chosen_half, double listed_half, double chosen_reach, double listed_reach, bool glow,
                          bool top) {
        for (const bool listed : {true, false}) {
            for (std::size_t j = 0; j < state.chosen_outlines.size(); ++j) {
                const frame::FrameState::ChosenOutline& o = state.chosen_outlines[j];
                if (o.listed != listed || o.outline == nullptr || !fits_[j]) continue;
                const scene::Outline& ol = *o.outline;
                const shaders::TilePlace& t = o.place;
                Gathered& g = gathered_.at(outlines_at + j);
                const auto placed = [&t](const std::array<float, 2>& p, float y) {
                    return std::array<float, 3>{(p[0] * t.scale.x) + t.offset.x, y + t.offset.y, p[1] + t.offset.z};
                };
                const double half = listed ? listed_half : chosen_half;
                const double reach = listed ? listed_reach : chosen_reach;
                const Colour c = glow ? lifted(o.rgb, 0.35, listed ? 0.45 : 0.7)
                                      : lifted(o.rgb,
                                               listed ? (night ? night_listed_lift : listed_lift)
                                                      : (night ? night_rim_lift : rim_lift),
                                               listed ? 0.9 : 1.0);
                const std::size_t n = ol.ring.size();
                for (std::size_t k = 0; k < n; ++k) {
                    const std::array<float, 2>& a = ol.ring[k];
                    const std::array<float, 2>& b = ol.ring[(k + 1) % n];
                    if (top) {
                        segment(g, placed(a, ol.eaves), placed(b, ol.eaves), half, reach, c);
                    } else {
                        segment(g, placed(a, ol.base), placed(b, ol.base), half, reach, c);
                        segment(g, placed(a, ol.base), placed(a, ol.eaves), half, reach, c);
                    }
                }
            }
        }
    };
    if (glow_on) {
        s.glows.first = static_cast<std::uint32_t>(s.segments.size());
        for (const bool top : {true, false}) {
            rims(rim_dp * density / 2.0, listed_rim_dp * density / 2.0, glow_dp * density, listed_glow_dp * density,
                 true, top);
        }
        s.glows.count = static_cast<std::uint32_t>(s.segments.size()) - s.glows.first;
    }
    if (rim_on) {
        // the tops of the walls first: they alone show through what stands in front (a building's own walls hide its
        // back corners and base, which would read as a wire frame)
        s.rims.first = static_cast<std::uint32_t>(s.segments.size());
        rims(rim_dp * density / 2.0, listed_rim_dp * density / 2.0, 0.0, 0.0, false, true);
        s.through = {.first = s.rims.first, .count = static_cast<std::uint32_t>(s.segments.size()) - s.rims.first};
        rims(rim_dp * density / 2.0, listed_rim_dp * density / 2.0, 0.0, 0.0, false, false);
        s.rims.count = static_cast<std::uint32_t>(s.segments.size()) - s.rims.first;
    }
    // each building drawn as chosen (its rim whole, or its tint), and how far it spans: its base and the top of its
    // walls
    if (state.chosen_shown != nullptr && (chosen->look & (frame::chosen_look::rim | frame::chosen_look::tint)) != 0) {
        const view::Vec3& eye = view.camera().eye();
        for (std::size_t j = 0; j < state.chosen_outlines.size(); ++j) {
            const frame::FrameState::ChosenOutline& o = state.chosen_outlines[j];
            const Gathered& g = gathered_.at(outlines_at + j);
            if (o.outline == nullptr || o.key == 0 || g.put != g.wanted) continue;
            const scene::Outline& ol = *o.outline;
            const shaders::TilePlace& t = o.place;
            Span box;
            for (const std::array<float, 2>& p : ol.ring) {
                for (const float y : {ol.base, ol.eaves}) {
                    box.add(view.device_proj({static_cast<double>((p[0] * t.scale.x) + t.offset.x) + eye.x,
                                              static_cast<double>(y + t.offset.y) + eye.y,
                                              static_cast<double>(p[1] + t.offset.z) + eye.z}));
                }
            }
            if (!box.empty()) state.chosen_shown->shapes.push_back({.key = o.key, .span_px = box.px()});
        }
    }

    // The ground shapes, in the room the buildings leave: the polygons' fills, then their strokes and the lines'
    // casings and strokes; each whole or not at all.
    if (ground_slots(state) != 0) {
        if (filled_for_ != chosen) make_fills(*chosen);
        const view::GroundFrame& ground = *place_frame(state);
        const view::Vec3& eye = view.camera().eye();
        const auto at = [&](const std::array<double, 2>& p) {
            return std::array<float, 3>{static_cast<float>(ground.x(p[0], p[1]) - eye.x), static_cast<float>(-eye.y),
                                        static_cast<float>(ground.z(p[0], p[1]) - eye.z)};
        };
        for (const Fill& f : fills_) {
            Gathered& t = gathered_.at(f.shape);
            t.wanted += static_cast<std::uint32_t>(f.corners.size());
            if (s.corners.size() + f.corners.size() > max_corners) continue;
            const Colour c = premultiplied(chosen->shapes[f.shape].fill);
            for (const std::array<double, 2>& p : f.corners) {
                const std::array<float, 3> e = at(p);
                s.corners.push_back({.at = {e[0], e[1], e[2], 1.0F}, .colour = {c[0], c[1], c[2], c[3]}});
            }
            t.put += static_cast<std::uint32_t>(f.corners.size());
        }
        s.fills.count = static_cast<std::uint32_t>(s.corners.size());
        s.strokes.first = static_cast<std::uint32_t>(s.segments.size());
        const auto pieces = [](const std::vector<std::array<double, 2>>& ring, bool closed) {
            const std::size_t n = ring.size();
            return closed ? n : (n > 0 ? n - 1 : 0);
        };
        const auto run = [&](Gathered& t, const std::vector<std::array<double, 2>>& ring, bool closed, double half,
                             const Colour& colour) {
            const std::size_t n = ring.size();
            for (std::size_t k = 0; k < pieces(ring, closed); ++k) {
                segment(t, at(ring[k]), at(ring[(k + 1) % n]), half, 0.0, colour);
            }
        };
        for (std::size_t i = 0; i < chosen->shapes.size(); ++i) {
            const frame::GroundShape& g = chosen->shapes[i];
            Gathered& t = gathered_.at(i);
            const bool stroked = g.line || ((g.stroke >> 24U) & 0xFFU) != 0;
            if (!stroked) continue;
            std::size_t need = 0;
            for (const auto& ring : g.rings) need += pieces(ring, !g.line) * (g.line ? 2U : 1U);
            t.wanted += static_cast<std::uint32_t>(need);
            if (s.segments.size() + need > max_segments) continue; // left out whole: its pin stays
            const double half = static_cast<double>(g.width_dp) * density / 2.0;
            if (g.line) {
                // a white casing a dp wider each side, then the line's colour
                for (const auto& ring : g.rings) run(t, ring, false, half + density, premultiplied(0xE6FFFFFFU));
                for (const auto& ring : g.rings) run(t, ring, false, half, premultiplied(g.stroke));
            } else {
                for (const auto& ring : g.rings) run(t, ring, true, half, premultiplied(g.stroke));
            }
        }
        s.strokes.count = static_cast<std::uint32_t>(s.segments.size()) - s.strokes.first;
        // each shape drawn whole, and how far it spans, for the markers pass (frame/Chosen.hpp's pin_gives_way)
        if (state.chosen_shown != nullptr) {
            for (std::size_t i = 0; i < chosen->shapes.size(); ++i) {
                const frame::GroundShape& g = chosen->shapes[i];
                const Gathered& t = gathered_.at(i);
                if (g.key == 0 || t.wanted == 0 || t.put != t.wanted) continue;
                Span box;
                for (const auto& ring : g.rings) {
                    for (const std::array<double, 2>& p : ring) box.add(place_point(state, view, ground, p[0], p[1]));
                }
                if (!box.empty()) state.chosen_shown->shapes.push_back({.key = g.key, .span_px = box.px()});
            }
        }
    }

    const std::uint32_t at = state.slot & 1U;
    if (!s.segments.empty()) {
        std::memcpy(made_->segments.bytes().data() + (at * segments_slot_bytes), s.segments.data(),
                    s.segments.size() * segment_bytes);
        made_->segments.flush();
    }
    if (!s.corners.empty()) {
        std::memcpy(made_->corners.bytes().data() + (at * corners_slot_bytes), s.corners.data(),
                    s.corners.size() * corner_bytes);
        made_->corners.flush();
    }
}

gpu::Result<void> Chosen::prepare(const frame::PassContext& context) {
    release();
    // In the owner mode every scene pipeline writes its painter slot: nothing chosen has one there (the frame builder
    // gives no outline under the painter switch), so the pass makes nothing, ever.
    if (context.owners) return {};
    // Nothing is made until something is chosen: what the making takes, kept.
    later_ = Later{.device = &context.device,
                   .cache = &context.cache,
                   .watch = context.watch,
                   .pass = &context.pass,
                   .output = &context.output,
                   .layout = &context.layout,
                   .configuration = std::string(context.configuration),
                   .overdraw = context.overdraw,
                   .overdraw_module = context.overdraw_module,
                   .owner_module = context.owner_module};
    return {};
}

void Chosen::release_targets() noexcept {
    // the output goes: a making under way finishes first (it binds the output, though it reads nothing of it)
    if (maker_.joinable()) maker_.join(); // what it made is taken by the next update, as it would have been
    if (later_) later_->output = nullptr;
}

gpu::Result<void> Chosen::prepare_targets(const frame::PassContext& context) {
    if (later_) later_->output = &context.output;
    return {};
}

gpu::Result<std::unique_ptr<Chosen::Made>> Chosen::make(const Later& later, frame::PipelineStats& stats) {
    const frame::PassContext context{.device = *later.device,
                                     .cache = *later.cache,
                                     .watch = later.watch,
                                     .pass = *later.pass,
                                     .output = *later.output,
                                     .layout = *later.layout,
                                     .configuration = later.configuration,
                                     .overdraw = later.overdraw,
                                     .stats = &stats,
                                     .overdraw_module = later.overdraw_module,
                                     .owners = false,
                                     .owner_module = later.owner_module};
    auto m = std::make_unique<Made>();
    const vk::raii::Device& d = context.device.handle();
    ATLAS_GPU_LET(module, frame::make_module(context, "overlay_chosen", spirv::overlay_chosen));
    m->module = std::move(module);
    const std::array bindings{gpu::Binding{.slot = cs::chosen_segments.binding,
                                           .type = vk::DescriptorType::eStorageBuffer,
                                           .stages = vk::ShaderStageFlagBits::eVertex},
                              gpu::Binding{.slot = cs::chosen_points.binding,
                                           .type = vk::DescriptorType::eStorageBuffer,
                                           .stages = vk::ShaderStageFlagBits::eVertex}};
    ATLAS_GPU_LET(set_layout, gpu::make_set_layout(d, bindings));
    m->set_layout = std::move(set_layout);
    const std::array<std::span<const gpu::Binding>, 1> kinds{bindings};
    ATLAS_GPU_LET(pool, gpu::make_pool(d, kinds, 2));
    m->pool = std::move(pool);
    for (vk::raii::DescriptorSet& set : m->sets) {
        ATLAS_GPU_LET(made, gpu::allocate_set(d, m->pool, m->set_layout));
        set = std::move(made);
    }
    ATLAS_GPU_LET(segments,
                  context.device.memory().buffer(2 * segments_slot_bytes, vk::BufferUsageFlagBits::eStorageBuffer,
                                                 gpu::MemoryUse::upload));
    m->segments = std::move(segments);
    ATLAS_GPU_LET(corners,
                  context.device.memory().buffer(2 * corners_slot_bytes, vk::BufferUsageFlagBits::eStorageBuffer,
                                                 gpu::MemoryUse::upload));
    m->corners = std::move(corners);
    for (std::size_t s = 0; s < m->sets.size(); ++s) {
        gpu::SetWriter(*m->sets.at(s))
            .buffer(cs::chosen_segments.binding, vk::DescriptorType::eStorageBuffer, m->segments.handle(),
                    s * segments_slot_bytes, segments_slot_bytes)
            .buffer(cs::chosen_points.binding, vk::DescriptorType::eStorageBuffer, m->corners.handle(),
                    s * corners_slot_bytes, corners_slot_bytes)
            .apply(d);
    }
    const std::array<vk::DescriptorSetLayout, 1> extra{*m->set_layout};
    ATLAS_GPU_LET(layout, context.layout.make_layout(extra));
    m->layout = std::move(layout);
    // The fills: over the ground drawn before them at their painter slot, under what stands up, nothing written but
    // colour.
    gpu::GraphicsDesc fill{
        .label = {.name = "chosen fills", .module = "overlay_chosen", .configuration = context.configuration},
        .module = *m->module,
        .vertex = "chosen_fill_vs",
        .fragment = "chosen_fs",
        .layout = *m->layout,
        .target = context.pass.scene_target(),
        .depth_test = true,
        .depth_write = false,
        .depth_op = vk::CompareOp::eGreaterOrEqual};
    fill.blends[0] = gpu::Blend::over();
    if (fill.target.colour_count == 2) fill.blends[1] = gpu::Blend::untouched();
    ATLAS_GPU_LET(fill_made, frame::make_pipeline(context, fill, frame::Overdraw::translucent));
    m->fill = std::move(fill_made);
    // The ground's strokes, the same with segments.
    gpu::GraphicsDesc stroke = fill;
    stroke.label.name = "chosen strokes";
    stroke.vertex = "chosen_segment_vs";
    ATLAS_GPU_LET(stroke_made, frame::make_pipeline(context, stroke, frame::Overdraw::translucent));
    m->stroke = std::move(stroke_made);
    // The rims: over what they outline and what lies behind them, at their own (led) depth.
    gpu::GraphicsDesc rim = stroke;
    rim.label.name = "chosen rims";
    ATLAS_GPU_LET(rim_made, frame::make_pipeline(context, rim, frame::Overdraw::translucent));
    m->rim = std::move(rim_made);
    // Through what stands in front of them.
    gpu::GraphicsDesc through = stroke;
    through.label.name = "chosen through";
    through.depth_op = vk::CompareOp::eLess;
    ATLAS_GPU_LET(through_made, frame::make_pipeline(context, through, frame::Overdraw::translucent));
    m->through = std::move(through_made);
    // The glows: at the rims' depth, so what stands in front hides them, each pixel the lighter of the glow and the
    // frame (glows that overlap at a corner do not add up).
    gpu::GraphicsDesc glow = stroke;
    glow.label.name = "chosen glows";
    glow.blends[0] = gpu::Blend::lighter();
    ATLAS_GPU_LET(glow_made, frame::make_pipeline(context, glow, frame::Overdraw::translucent));
    m->glow = std::move(glow_made);
    return m;
}

void Chosen::stop_making() noexcept {
    if (maker_.joinable()) maker_.join();
    making_ = false;
    just_made_ = false;
    making_result_ = nullptr;
    done_.store(false, std::memory_order_relaxed);
}

void Chosen::release() noexcept {
    stop_making();
    made_.reset();
    later_.reset();
    failed_ = false;
    for (Slot& s : slots_) {
        s.segments.clear();
        s.corners.clear();
        s.fills = {};
        s.strokes = {};
        s.glows = {};
        s.rims = {};
        s.through = {};
    }
}

void Chosen::record(const frame::Recording& recording, std::uint32_t phase) {
    const Slot& s = slots_.at(recording.state.slot & 1U);
    if (!made_) return;
    const Made& m = *made_;
    const vk::raii::CommandBuffer& cmd = recording.frame.cmd;
    const auto draw = [&](const vk::raii::Pipeline& pipeline, std::uint32_t kind, Range range, bool segments,
                          float share, std::string_view name) {
        if (range.count == 0) return;
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m.layout, 2, *m.sets.at(recording.state.slot & 1U),
                               {});
        cs::ChosenPush push{};
        push.mode = {kind, s.ground_slot, std::bit_cast<std::uint32_t>(share), 0U};
        cmd.pushConstants<cs::ChosenPush>(*m.layout, frame::push_stages, 0, push);
        if (segments) {
            cmd.draw(range.count * 6, 1, range.first * 6, 0);
            recording.counters.draw(name, range.count * 2ULL, 1);
        } else {
            cmd.draw(range.count, 1, range.first, 0);
            recording.counters.draw(name, range.count / 3ULL, 1);
        }
    };
    if (phase == ground_phase) {
        draw(m.fill, kind_fill, s.fills, false, 1.0F, "chosen fills");
        draw(m.stroke, kind_stroke, s.strokes, true, 1.0F, "chosen strokes");
    } else {
        draw(m.glow, kind_glow, s.glows, true, 1.0F, "chosen glows");
        draw(m.through, kind_through, s.through, true, through_share, "chosen through");
        draw(m.rim, kind_rim, s.rims, true, 1.0F, "chosen rims");
    }
}

} // namespace atlas::passes
