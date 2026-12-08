// What the app has chosen, as the core takes it (frame/Chosen.hpp).
#include "frame/Chosen.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <utility>

namespace atlas::frame {

namespace {

constexpr std::size_t building_bytes = 20;
constexpr std::size_t shape_head_bytes = 24;
constexpr std::size_t point_bytes = 16;

/// Whether (`lat`, `lon`) is a place: both finite, the latitude within the poles, the longitude within the date line.
[[nodiscard]] bool is_place(double lat, double lon) noexcept {
    return std::isfinite(lat) && std::isfinite(lon) && lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0;
}

/// The points of `ring` it draws with: those of a ring closed by its first point but that last one.
[[nodiscard]] std::size_t own_points(const std::vector<std::array<double, 2>>& ring) noexcept {
    std::size_t n = ring.size();
    if (n >= 2 && ring.front() == ring.back()) --n;
    return n;
}

} // namespace

std::expected<ChosenRead, std::string> read_chosen_block(std::span<const std::byte> block) {
    std::size_t at = 0;
    const auto left = [&] { return block.size() - at; };
    const auto take = [&](void* out, std::size_t bytes) {
        if (left() < bytes) return false;
        if (bytes > 0) std::memcpy(out, block.data() + at, bytes);
        at += bytes;
        return true;
    };
    std::uint32_t magic = 0;
    std::uint32_t buildings = 0;
    std::uint32_t shapes = 0;
    if (!take(&magic, 4) || magic != chosen_block_magic) return std::unexpected("not a block of chosen shapes");
    if (!take(&buildings, 4) || !take(&shapes, 4)) return std::unexpected("the block ends before its counts");
    // counts the block cannot hold are refused before anything is made of them
    if (buildings > left() / building_bytes) {
        return std::unexpected(std::format("{} buildings are more than the block holds", buildings));
    }
    ChosenRead out;
    std::size_t past_bound = 0;
    out.chosen.buildings.reserve(std::min<std::size_t>(buildings, Chosen::max_buildings));
    for (std::uint32_t i = 0; i < buildings; ++i) {
        ChosenBuilding b;
        std::uint8_t relation = 0;
        std::uint8_t listed = 0;
        std::uint16_t zero = 0;
        if (!take(&b.key, 4) || !take(&relation, 1) || !take(&listed, 1) || !take(&zero, 2) || !take(&b.id, 8) ||
            !take(&b.rgb, 4)) {
            return std::unexpected(std::format("the block ends in building {}", i));
        }
        if (relation > 1 || listed > 1 || zero != 0)
            return std::unexpected(std::format("building {}'s flags are none", i));
        b.relation = relation != 0;
        b.listed = listed != 0;
        b.rgb &= 0xFF'FFFFU;
        if (b.id <= 0) {
            out.left_out.push_back(std::format("building {} (key {}) has no id: left out", i, b.key));
            continue;
        }
        if (out.chosen.buildings.size() >= Chosen::max_buildings) {
            ++past_bound;
            continue;
        }
        out.chosen.buildings.push_back(b);
    }
    if (past_bound > 0) {
        out.left_out.push_back(std::format("{} buildings past the bound of {}: left out", past_bound,
                                           Chosen::max_buildings));
    }
    if (shapes > left() / shape_head_bytes)
        return std::unexpected(std::format("{} shapes are more than the block holds", shapes));
    std::size_t points = 0;
    for (std::uint32_t i = 0; i < shapes; ++i) {
        GroundShape g;
        std::uint8_t line = 0;
        std::uint8_t zero8 = 0;
        std::uint16_t zero16 = 0;
        std::uint32_t rings = 0;
        if (!take(&g.key, 4) || !take(&line, 1) || !take(&zero8, 1) || !take(&zero16, 2) || !take(&g.fill, 4) ||
            !take(&g.stroke, 4) || !take(&g.width_dp, 4) || !take(&rings, 4)) {
            return std::unexpected(std::format("the block ends in shape {}", i));
        }
        if (line > 1 || zero8 != 0 || zero16 != 0) return std::unexpected(std::format("shape {}'s flags are none", i));
        g.line = line != 0;
        if (rings > left() / 4) {
            return std::unexpected(std::format("shape {}'s {} rings are more than the block holds", i, rings));
        }
        // its rings read whole, each point looked at only while the shape is still to be kept
        std::string why;
        std::size_t own = 0;
        g.rings.reserve(std::min<std::size_t>(rings, 64));
        for (std::uint32_t r = 0; r < rings; ++r) {
            std::uint32_t n = 0;
            if (!take(&n, 4)) return std::unexpected(std::format("the block ends in shape {}'s ring {}", i, r));
            if (n > left() / point_bytes) {
                return std::unexpected(std::format("shape {}'s ring {} of {} points is more than the block holds", i,
                                                   r, n));
            }
            if (!why.empty() || points + own + n > Chosen::max_points) {
                if (why.empty()) {
                    why = std::format("past the bound of {} points ({} kept before it)", Chosen::max_points, points);
                }
                at += std::size_t{n} * point_bytes;
                continue;
            }
            std::vector<std::array<double, 2>> ring(n);
            for (std::uint32_t k = 0; k < n; ++k) {
                (void)take(ring[k].data(), point_bytes);
                if (why.empty() && !is_place(ring[k][0], ring[k][1])) {
                    why = std::format("its point {} is not a place", k);
                }
            }
            if (!why.empty()) continue;
            const std::size_t drawn = own_points(ring);
            if (g.line ? ring.size() < 2 : drawn < 3) {
                // a polygon's hole too small is left out alone; its outer ring, or a line's run, with the shape
                if (!g.line && r > 0 && !g.rings.empty()) {
                    out.left_out.push_back(std::format("shape {} (key {}): its ring {} of {} points left out", i,
                                                       g.key, r, n));
                    continue;
                }
                why = std::format("its ring {} has {} points", r, n);
                continue;
            }
            own += ring.size();
            g.rings.push_back(std::move(ring));
        }
        if (why.empty() && g.rings.empty()) why = "it has no points";
        if (why.empty() && (!std::isfinite(g.width_dp) || g.width_dp <= 0.0F || g.width_dp > Chosen::max_width_dp)) {
            why = std::format("its width of {} dp is none", g.width_dp);
        }
        if (!why.empty()) {
            out.left_out.push_back(std::format("shape {} (key {}) {}: left out", i, g.key, why));
            continue;
        }
        points += own;
        out.chosen.shapes.push_back(std::move(g));
    }
    if (at != block.size()) return std::unexpected("the block runs on past its shapes");
    return out;
}

bool pin_gives_way(std::span<const ShownShape> shown, std::uint32_t key, double bound_px) noexcept {
    if (key == 0) return false;
    return std::ranges::any_of(
        shown, [&](const ShownShape& s) { return s.key == key && static_cast<double>(s.span_px) >= bound_px; });
}

} // namespace atlas::frame
