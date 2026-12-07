// What the app has chosen, shown by its own shape (frame/Chosen.hpp): the chosen buildings' rims and, at night, their
// glows; and the shapes on the ground, a polygon's fill and stroke, a line's casing and stroke.
//
// A rim follows a chosen building's outline as its tile has it (scene/House.hpp's outline_of): its footprint at its
// base, the top of its walls (its eaves, under a pitched roof) and its corners, drawn at their true depth a little
// nearer than the faces they outline, so they show over the building and under whatever stands in front of it; where
// something does, the top of its walls shows through it, dashed and fainter (its own walls hide its back corners and
// base, which stay hidden). The chosen one's rim is its colour lit toward white, 2.5 dp wide; a listed one's lighter
// and 1.75 dp. At night a soft glow of its colour lies round the rim at the rim's depth, each pixel the lighter of the
// glow and the frame. The buildings pass tints their walls and roofs (passes/Light.cpp).
//
// A ground shape lies on the street at the pass's one painter slot, after every ground slot of the passes before it
// in the registry (the ground's: its land, areas, roads and marks) and before the canal names and the ground's tail
// (the shadows): over the land and the roads, under what stands up (true depth is nearer than every painter slot),
// the labels and the markers. Only on the flat ground: where the world bends (a camera beyond 150 km) none is drawn.
//
// Drawn in the scene subpass (shaders/overlay/chosen.slang): the ground shapes among the ground's translucent layers
// (after its marks, before the canal names), the rims after the roofs' thin edges. Not under the painter switch, nor
// in the owner mode. With nothing chosen the pass takes no painter slot and records nothing. The pass's own set (2)
// holds each frame slot's segments and fill corners, written each frame something is chosen.
#pragma once

#include "frame/Chosen.hpp"
#include "frame/Pass.hpp"
#include "gen/layouts.hpp"
#include "gpu/Memory.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace atlas::passes {

/// The chosen pass.
class Chosen final : public frame::Pass {
public:
    /// The most segments and fill corners a frame draws (the rims of 16 buildings of a few hundred corners, a park's
    /// outline of thousands of points): past them the rest is left out.
    static constexpr std::uint32_t max_segments = 16384;
    static constexpr std::uint32_t max_corners = 98304;

    /// The rims' widths (dp), how much lighter than its colour a rim is (toward white: the chosen one by day, at night,
    /// a listed one), a through rim's share of its colour, a glow's reach (dp: the chosen one's, a listed one's).
    static constexpr double rim_dp = 2.5;
    static constexpr double listed_rim_dp = 1.75;
    static constexpr double rim_lift = 0.25;
    static constexpr double night_rim_lift = 0.4;
    static constexpr double listed_lift = 0.55;
    static constexpr float through_share = 0.5F;
    static constexpr double glow_dp = 16.0;
    static constexpr double listed_glow_dp = 10.0;

    Chosen() = default;
    Chosen(const Chosen&) = delete;
    Chosen& operator=(const Chosen&) = delete;
    Chosen(Chosen&&) = delete;
    Chosen& operator=(Chosen&&) = delete;
    ~Chosen() override;

    [[nodiscard]] std::string_view name() const noexcept override { return "chosen"; }
    [[nodiscard]] std::span<const frame::Phase> phases() const noexcept override { return phase_list; }
    [[nodiscard]] gpu::Result<void> prepare(const frame::PassContext& context) override;
    void release() noexcept override;
    [[nodiscard]] std::uint32_t ground_slots(const frame::FrameState& state) const override;
    void update(const frame::FrameState& state) override;
    void record(const frame::Recording& recording, std::uint32_t phase) override;

private:
    static constexpr std::uint32_t ground_phase = 0;
    static constexpr std::uint32_t rim_phase = 1;
    /// The ground shapes after the ground's marks (600) and before the canal names (650); the rims after the roofs'
    /// thin edges and the house's rim (1000) and lines (1001).
    static constexpr std::array<frame::Phase, 2> phase_list{
        frame::Phase{.slot = frame::Slot::translucent, .order = 640, .id = ground_phase},
        frame::Phase{.slot = frame::Slot::translucent, .order = 1002, .id = rim_phase}};

    /// A range of a frame slot's segments or corners.
    struct Range {
        std::uint32_t first = 0;
        std::uint32_t count = 0;
    };
    /// A frame slot's own: its set, this frame's segments and corners, and which of them each draw takes.
    struct Slot {
        vk::raii::DescriptorSet set{nullptr};
        std::vector<layouts::overlay_chosen::ChosenSegment> segments;
        std::vector<layouts::overlay_chosen::ChosenPoint> corners;
        Range fills;
        Range strokes;
        Range glows;
        Range rims;
        Range through; ///< the rims' part drawn through what stands in front: the tops of the walls
        std::uint32_t ground_slot = 0;
    };
    std::array<Slot, 2> slots_{};

    /// A polygon's triangles, made once for a chosen set (its corners' latitudes and longitudes, three a triangle).
    struct Fill {
        std::size_t shape = 0;
        std::vector<std::array<double, 2>> corners;
    };
    const frame::Chosen* filled_for_ = nullptr;
    std::vector<Fill> fills_;
    void make_fills(const frame::Chosen& chosen);

    // ---- What prepare makes.
    gpu::Buffer segments_; // two frame slots' segments
    gpu::Buffer corners_;  // two frame slots' fill corners
    vk::raii::DescriptorSetLayout set_layout_{nullptr};
    vk::raii::DescriptorPool pool_{nullptr};
    vk::raii::PipelineLayout layout_{nullptr};
    vk::raii::ShaderModule module_{nullptr};
    vk::raii::Pipeline fill_{nullptr};
    vk::raii::Pipeline stroke_{nullptr};
    vk::raii::Pipeline glow_{nullptr};
    vk::raii::Pipeline through_{nullptr};
    vk::raii::Pipeline rim_{nullptr};
};

} // namespace atlas::passes
