// Where the ground's decided records (passes/Ground.hpp's GroundFrame) lie on the screen, for the tests that hold the
// GPU's pixels to them: a drawn tile's points where the vertex stage places them (view::Projector: the shaders' own
// camera, compiled as C++), its lines and faces cut at the near plane by the passes' own clip
// (passes::ProjectedPoly::clip_edge).
#pragma once

#include "frame/FrameBuilder.hpp"
#include "passes/Ground.hpp"
#include "view/Camera.hpp"
#include "view/Projector.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace atlas::test {

/// Points of the frame, device px: a line's, or an outline's.
using Path = std::vector<std::array<double, 2>>;

/// Places the drawn tiles' points as a frame's vertex stage does, CSS px (snapped where the camera rests). A point is
/// metres in its tile's frame, y up, as the decided records hold them.
class Places {
public:
    explicit Places(const frame::FrameState& state) noexcept : projector_(state.block.camera) {}

    /// Tile `t`'s point `p`; none nearer than the near plane.
    [[nodiscard]] std::optional<view::Point> point(const passes::DrawnTile& t, const view::Vec3& p) const {
        return projector_.css(t.place, local(t, p));
    }

    /// Tile `t`'s line from `a` to `b` from the near plane on: its two ends, or nothing.
    [[nodiscard]] std::vector<view::Point> line(const passes::DrawnTile& t, const view::Vec3& a,
                                                const view::Vec3& b) const {
        const view::Vec3 to = camera_of(t, b);
        std::vector<view::Vec3> cut;
        passes::ProjectedPoly::clip_edge(camera_of(t, a), to, near(), cut);
        if (to.z >= near()) cut.push_back(to);
        return css(cut);
    }

    /// Tile `t`'s face of corners `q` from the near plane on, as Camera.poly cuts it; nothing below three points.
    [[nodiscard]] std::vector<view::Point> face(const passes::DrawnTile& t, std::span<const view::Vec3> q) const {
        std::vector<view::Vec3> cut;
        for (std::size_t i = 0; i < q.size(); ++i) {
            passes::ProjectedPoly::clip_edge(camera_of(t, q[i]), camera_of(t, q[(i + 1) % q.size()]), near(), cut);
        }
        if (cut.size() < 3) cut.clear();
        return css(cut);
    }

    /// `points` (CSS px) in device px as the vertex stage finds them: times the density, in f32.
    [[nodiscard]] Path device(std::span<const view::Point> points) const {
        const float density = projector_.camera().frame.z;
        Path out;
        out.reserve(points.size());
        for (const view::Point& p : points) {
            out.push_back({static_cast<double>(p.x * density), static_cast<double>(p.y * density)});
        }
        return out;
    }

private:
    [[nodiscard]] double near() const noexcept { return static_cast<double>(projector_.camera().frame.w); }
    /// A tile's point as its GPU words hold it: from the tile's origin, f32.
    [[nodiscard]] static hlsl::float3 local(const passes::DrawnTile& t, const view::Vec3& p) noexcept {
        const hlsl::float3 at = {static_cast<float>(p.x - t.ground->origin.x), static_cast<float>(p.y),
                                 static_cast<float>(p.z - t.ground->origin.z)};
        return at;
    }
    [[nodiscard]] view::Vec3 camera_of(const passes::DrawnTile& t, const view::Vec3& p) const noexcept {
        const hlsl::float3 k = projector_.camera_of(t.place, local(t, p));
        return {static_cast<double>(k.x), static_cast<double>(k.y), static_cast<double>(k.z)};
    }
    [[nodiscard]] std::vector<view::Point> css(std::span<const view::Vec3> cut) const {
        std::vector<view::Point> out;
        out.reserve(cut.size());
        for (const view::Vec3& k : cut) {
            const hlsl::float3 at = {static_cast<float>(k.x), static_cast<float>(k.y), static_cast<float>(k.z)};
            out.push_back(projector_.css(at));
        }
        return out;
    }

    view::Projector projector_;
};

} // namespace atlas::test
