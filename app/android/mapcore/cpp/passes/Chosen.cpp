// What the app has chosen, shown by its own shape (passes/Chosen.hpp).
#include "passes/Chosen.hpp"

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
#include <cmath>
#include <cstring>
#include <numbers>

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

} // namespace

Chosen::~Chosen() { Chosen::release(); }

std::uint32_t Chosen::ground_slots(const frame::FrameState& state) const {
    if (!*rim_ || state.chosen == nullptr || state.chosen->shapes.empty() || !state.view.has_value()) return 0;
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
        const double k = std::cos(g.rings.front().front()[0] * std::numbers::pi / 180.0);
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
    const frame::Chosen* chosen = state.chosen;
    if (chosen == nullptr || !segments_ || !*rim_ || !state.view.has_value()) return;
    const view::View& view = *state.view;
    const double density = view.device().density;
    const bool night = shaders::theme_has(state.block.theme, shaders::THEME_NIGHT);
    const auto segment = [&s](const std::array<float, 3>& a, const std::array<float, 3>& b, double half, double reach,
                              const Colour& colour) {
        if (s.segments.size() >= max_segments) return;
        s.segments.push_back({.a = {a[0], a[1], a[2], static_cast<float>(half)},
                              .b = {b[0], b[1], b[2], static_cast<float>(reach)},
                              .colour = {colour[0], colour[1], colour[2], colour[3]}});
    };

    // The ground shapes: the polygons' fills, then their strokes and the lines' casings and strokes.
    if (ground_slots(state) != 0) {
        if (filled_for_ != chosen) make_fills(*chosen);
        const view::GroundFrame& ground = *place_frame(state);
        const view::Vec3& eye = view.camera().eye();
        const auto at = [&](const std::array<double, 2>& p) {
            return std::array<float, 3>{static_cast<float>(ground.x(p[0], p[1]) - eye.x), static_cast<float>(-eye.y),
                                        static_cast<float>(ground.z(p[0], p[1]) - eye.z)};
        };
        for (const Fill& f : fills_) {
            if (s.corners.size() + f.corners.size() > max_corners) break;
            const Colour c = premultiplied(chosen->shapes[f.shape].fill);
            for (const std::array<double, 2>& p : f.corners) {
                const std::array<float, 3> e = at(p);
                s.corners.push_back({.at = {e[0], e[1], e[2], 1.0F}, .colour = {c[0], c[1], c[2], c[3]}});
            }
        }
        s.fills.count = static_cast<std::uint32_t>(s.corners.size());
        s.strokes.first = static_cast<std::uint32_t>(s.segments.size());
        const auto run = [&](const std::vector<std::array<double, 2>>& ring, bool closed, double half,
                             const Colour& colour) {
            const std::size_t n = ring.size();
            const std::size_t pieces = closed ? n : (n > 0 ? n - 1 : 0);
            for (std::size_t k = 0; k < pieces; ++k) segment(at(ring[k]), at(ring[(k + 1) % n]), half, 0.0, colour);
        };
        for (const frame::GroundShape& g : chosen->shapes) {
            const double half = static_cast<double>(g.width_dp) * density / 2.0;
            if (g.line) {
                // a white casing a dp wider each side, then the line's colour
                for (const auto& ring : g.rings) run(ring, false, half + density, premultiplied(0xE6FFFFFFU));
                for (const auto& ring : g.rings) run(ring, false, half, premultiplied(g.stroke));
            } else if (((g.stroke >> 24U) & 0xFFU) != 0) {
                for (const auto& ring : g.rings) run(ring, true, half, premultiplied(g.stroke));
            }
        }
        s.strokes.count = static_cast<std::uint32_t>(s.segments.size()) - s.strokes.first;
    }

    // The rims (and their glows at night) of the chosen buildings the cover draws: listed ones first, the chosen one
    // over them. Each the top of its walls (`top`), else its base and its corners.
    const auto rims = [&](double chosen_half, double listed_half, double chosen_reach, double listed_reach, bool glow,
                          bool top) {
        for (const bool listed : {true, false}) {
            for (const frame::FrameState::ChosenOutline& o : state.chosen_outlines) {
                if (o.listed != listed || o.outline == nullptr) continue;
                const scene::Outline& ol = *o.outline;
                const shaders::TilePlace& t = o.place;
                const auto placed = [&t](const std::array<float, 2>& p, float y) {
                    return std::array<float, 3>{(p[0] * t.scale.x) + t.offset.x, y + t.offset.y, p[1] + t.offset.z};
                };
                const double half = listed ? listed_half : chosen_half;
                const double reach = listed ? listed_reach : chosen_reach;
                const Colour c = glow ? lifted(o.rgb, 0.35, listed ? 0.45 : 0.7)
                                      : lifted(o.rgb, listed ? listed_lift : (night ? night_rim_lift : rim_lift),
                                               listed ? 0.9 : 1.0);
                const std::size_t n = ol.ring.size();
                for (std::size_t k = 0; k < n; ++k) {
                    const std::array<float, 2>& a = ol.ring[k];
                    const std::array<float, 2>& b = ol.ring[(k + 1) % n];
                    if (top) {
                        segment(placed(a, ol.eaves), placed(b, ol.eaves), half, reach, c);
                    } else {
                        segment(placed(a, ol.base), placed(b, ol.base), half, reach, c);
                        segment(placed(a, ol.base), placed(a, ol.eaves), half, reach, c);
                    }
                }
            }
        }
    };
    if (night && (chosen->look & frame::chosen_look::glow) != 0) {
        s.glows.first = static_cast<std::uint32_t>(s.segments.size());
        for (const bool top : {true, false}) {
            rims(rim_dp * density / 2.0, listed_rim_dp * density / 2.0, glow_dp * density, listed_glow_dp * density,
                 true, top);
        }
        s.glows.count = static_cast<std::uint32_t>(s.segments.size()) - s.glows.first;
    }
    if ((chosen->look & frame::chosen_look::rim) != 0) {
        // the tops of the walls first: they alone show through what stands in front (a building's own walls hide its
        // back corners and base, which would read as a wire frame)
        s.rims.first = static_cast<std::uint32_t>(s.segments.size());
        rims(rim_dp * density / 2.0, listed_rim_dp * density / 2.0, 0.0, 0.0, false, true);
        s.through = {.first = s.rims.first, .count = static_cast<std::uint32_t>(s.segments.size()) - s.rims.first};
        rims(rim_dp * density / 2.0, listed_rim_dp * density / 2.0, 0.0, 0.0, false, false);
        s.rims.count = static_cast<std::uint32_t>(s.segments.size()) - s.rims.first;
    }

    const std::uint32_t at = state.slot & 1U;
    if (!s.segments.empty()) {
        std::memcpy(segments_.bytes().data() + (at * segments_slot_bytes), s.segments.data(),
                    s.segments.size() * segment_bytes);
        segments_.flush();
    }
    if (!s.corners.empty()) {
        std::memcpy(corners_.bytes().data() + (at * corners_slot_bytes), s.corners.data(),
                    s.corners.size() * corner_bytes);
        corners_.flush();
    }
}

gpu::Result<void> Chosen::prepare(const frame::PassContext& context) {
    release();
    // In the owner mode every scene pipeline writes its painter slot: nothing chosen has one there (the frame builder
    // gives no outline under the painter switch), so the pass makes nothing.
    if (context.owners) return {};
    const vk::raii::Device& d = context.device.handle();
    ATLAS_GPU_LET(module, frame::make_module(context, "overlay_chosen", spirv::overlay_chosen));
    module_ = std::move(module);
    const std::array bindings{gpu::Binding{.slot = cs::chosen_segments.binding,
                                           .type = vk::DescriptorType::eStorageBuffer,
                                           .stages = vk::ShaderStageFlagBits::eVertex},
                              gpu::Binding{.slot = cs::chosen_points.binding,
                                           .type = vk::DescriptorType::eStorageBuffer,
                                           .stages = vk::ShaderStageFlagBits::eVertex}};
    ATLAS_GPU_LET(set_layout, gpu::make_set_layout(d, bindings));
    set_layout_ = std::move(set_layout);
    const std::array<std::span<const gpu::Binding>, 1> kinds{bindings};
    ATLAS_GPU_LET(pool, gpu::make_pool(d, kinds, 2));
    pool_ = std::move(pool);
    for (Slot& s : slots_) {
        ATLAS_GPU_LET(made, gpu::allocate_set(d, pool_, set_layout_));
        s.set = std::move(made);
    }
    ATLAS_GPU_LET(segments,
                  context.device.memory().buffer(2 * segments_slot_bytes, vk::BufferUsageFlagBits::eStorageBuffer,
                                                 gpu::MemoryUse::upload));
    segments_ = std::move(segments);
    ATLAS_GPU_LET(corners,
                  context.device.memory().buffer(2 * corners_slot_bytes, vk::BufferUsageFlagBits::eStorageBuffer,
                                                 gpu::MemoryUse::upload));
    corners_ = std::move(corners);
    for (std::size_t s = 0; s < slots_.size(); ++s) {
        gpu::SetWriter(*slots_.at(s).set)
            .buffer(cs::chosen_segments.binding, vk::DescriptorType::eStorageBuffer, segments_.handle(),
                    s * segments_slot_bytes, segments_slot_bytes)
            .buffer(cs::chosen_points.binding, vk::DescriptorType::eStorageBuffer, corners_.handle(),
                    s * corners_slot_bytes, corners_slot_bytes)
            .apply(d);
    }
    const std::array<vk::DescriptorSetLayout, 1> extra{*set_layout_};
    ATLAS_GPU_LET(layout, context.layout.make_layout(extra));
    layout_ = std::move(layout);
    // The fills: over the ground drawn before them at their painter slot, under what stands up, nothing written but
    // colour.
    gpu::GraphicsDesc fill{
        .label = {.name = "chosen fills", .module = "overlay_chosen", .configuration = context.configuration},
        .module = *module_,
        .vertex = "chosen_fill_vs",
        .fragment = "chosen_fs",
        .layout = *layout_,
        .target = context.pass.scene_target(),
        .depth_test = true,
        .depth_write = false,
        .depth_op = vk::CompareOp::eGreaterOrEqual};
    fill.blends[0] = gpu::Blend::over();
    if (fill.target.colour_count == 2) fill.blends[1] = gpu::Blend::untouched();
    ATLAS_GPU_LET(fill_made, frame::make_pipeline(context, fill, frame::Overdraw::translucent));
    fill_ = std::move(fill_made);
    // The ground's strokes, the same with segments.
    gpu::GraphicsDesc stroke = fill;
    stroke.label.name = "chosen strokes";
    stroke.vertex = "chosen_segment_vs";
    ATLAS_GPU_LET(stroke_made, frame::make_pipeline(context, stroke, frame::Overdraw::translucent));
    stroke_ = std::move(stroke_made);
    // The rims: over what they outline and what lies behind them, at their own (led) depth.
    gpu::GraphicsDesc rim = stroke;
    rim.label.name = "chosen rims";
    ATLAS_GPU_LET(rim_made, frame::make_pipeline(context, rim, frame::Overdraw::translucent));
    rim_ = std::move(rim_made);
    // Through what stands in front of them.
    gpu::GraphicsDesc through = stroke;
    through.label.name = "chosen through";
    through.depth_op = vk::CompareOp::eLess;
    ATLAS_GPU_LET(through_made, frame::make_pipeline(context, through, frame::Overdraw::translucent));
    through_ = std::move(through_made);
    // The glows: at the rims' depth, so what stands in front hides them, each pixel the lighter of the glow and the
    // frame (glows that overlap at a corner do not add up).
    gpu::GraphicsDesc glow = stroke;
    glow.label.name = "chosen glows";
    glow.blends[0] = gpu::Blend::lighter();
    ATLAS_GPU_LET(glow_made, frame::make_pipeline(context, glow, frame::Overdraw::translucent));
    glow_ = std::move(glow_made);
    return {};
}

void Chosen::release() noexcept {
    rim_.clear();
    through_.clear();
    glow_.clear();
    stroke_.clear();
    fill_.clear();
    layout_.clear();
    for (Slot& s : slots_) {
        s.set.clear();
        s.segments.clear();
        s.corners.clear();
        s.fills = {};
        s.strokes = {};
        s.glows = {};
        s.rims = {};
        s.through = {};
    }
    pool_.clear();
    set_layout_.clear();
    module_.clear();
    segments_ = gpu::Buffer{};
    corners_ = gpu::Buffer{};
}

void Chosen::record(const frame::Recording& recording, std::uint32_t phase) {
    const Slot& s = slots_.at(recording.state.slot & 1U);
    if (!*rim_) return;
    const vk::raii::CommandBuffer& cmd = recording.frame.cmd;
    const auto draw = [&](const vk::raii::Pipeline& pipeline, std::uint32_t kind, Range range, bool segments,
                          float share, std::string_view name) {
        if (range.count == 0) return;
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout_, 2, *s.set, {});
        cs::ChosenPush push{};
        push.mode = {kind, s.ground_slot, std::bit_cast<std::uint32_t>(share), 0U};
        cmd.pushConstants<cs::ChosenPush>(*layout_, frame::push_stages, 0, push);
        if (segments) {
            cmd.draw(range.count * 6, 1, range.first * 6, 0);
            recording.counters.draw(name, range.count * 2ULL, 1);
        } else {
            cmd.draw(range.count, 1, range.first, 0);
            recording.counters.draw(name, range.count / 3ULL, 1);
        }
    };
    if (phase == ground_phase) {
        draw(fill_, kind_fill, s.fills, false, 1.0F, "chosen fills");
        draw(stroke_, kind_stroke, s.strokes, true, 1.0F, "chosen strokes");
    } else {
        draw(glow_, kind_glow, s.glows, true, 1.0F, "chosen glows");
        draw(through_, kind_through, s.through, true, through_share, "chosen through");
        draw(rim_, kind_rim, s.rims, true, 1.0F, "chosen rims");
    }
}

} // namespace atlas::passes
