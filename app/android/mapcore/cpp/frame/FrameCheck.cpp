// The frame's check (frame/FrameCheck.hpp).
#include "frame/FrameCheck.hpp"

#include "base/pymath/PyMath.hpp"
#include "frame/FrameBuilder.hpp"
#include "frame/MapFrame.hpp"
#include "frame/PassRegistry.hpp"
#include "frame/Ranks.hpp"
#include "frame/Selectors.hpp"
#include "scene/Cover.hpp"
#include "scene/Heaps.hpp"
#include "scene/ItemTable.hpp"
#include "scene/Residency.hpp"
#include "scene/World.hpp"
#include "sun/BitTiles.hpp"
#include "sun/Buckets.hpp"
#include "tiles/Checksums.hpp"
#include "tiles/Error.hpp"
#include "twin/building/BuildingTile.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <format>
#include <memory>
#include <span>
#include <unordered_map>
#include <utility>

namespace atlas::frame {

namespace {

/// The frames the world may take to settle (host_frame::draw's), and the time between two, seconds.
constexpr int max_settle_frames = 300;
constexpr double settle_step = 0.02;
/// When the two frames after those are decided, the second the one hashed: at times that do not follow how many settled
/// the world, over a second after the last of them and so past every fade (a tile's, its sun bits').
constexpr std::array<double, 2> check_times{7.02, 7.04};
static_assert(check_times[0] > (settle_step * max_settle_frames) + 1.0);

/// SHA-256 of a part, fed in pieces, each after its length, so that bytes cannot pass from one piece to the next.
class Pieces {
public:
    void add(std::span<const std::byte> piece) noexcept {
        const std::array<std::uint64_t, 1> length{piece.size()};
        sha_.update(std::as_bytes(std::span(length)));
        sha_.update(piece);
    }
    [[nodiscard]] tiles::Sha256Digest finish() noexcept { return sha_.finish(); }

private:
    tiles::Sha256 sha_;
};

/// A digest's first 8 bytes, big-endian.
[[nodiscard]] std::uint64_t first8(const tiles::Sha256Digest& digest) noexcept {
    std::uint64_t h = 0;
    for (std::size_t k = 0; k < 8; ++k) h = (h << 8U) | static_cast<std::uint64_t>(digest[k]);
    return h;
}

/// The check's parts as they come, and the digest over them all.
struct Parts {
    FrameCheck& out;
    tiles::Sha256 all;

    void add(std::string_view name, Pieces& pieces) {
        const tiles::Sha256Digest d = pieces.finish();
        all.update(d);
        out.parts.push_back({.name = std::string(name), .hash = first8(d)});
    }
};

/// What stage T packed for the tiles the frame draws, a part a pass.
void add_stage_t(const FrameBuilder& builder, Parts& parts) {
    const FrameState& state = builder.state();
    std::vector<const scene::ResidentTile*> drawn;
    for (const scene::CoverTile& t : state.cover->tiles()) {
        if (t.drawn != nullptr) drawn.push_back(t.drawn);
    }
    // by what they are: the order the frame draws them in is stage F's
    std::ranges::sort(
        drawn, {}, [](const scene::ResidentTile* t) { return std::pair(std::string_view(t->pack), t->key.packed()); });
    const auto repeated = std::ranges::unique(drawn);
    drawn.erase(repeated.begin(), repeated.end());
    parts.out.tiles = drawn.size();
    for (const std::unique_ptr<Pass>& p : builder.passes()) {
        Pieces pieces;
        for (const scene::ResidentTile* t : drawn) {
            const std::array<std::uint64_t, 2> tile{t->key.packed(), t->level};
            pieces.add(std::as_bytes(std::span(t->pack)));
            pieces.add(std::as_bytes(std::span(tile)));
            const scene::PassTile& mine = t->passes.at(p->index());
            for (const scene::HeapRange& range : mine.ranges) {
                if (!range) {
                    pieces.add({});
                    continue;
                }
                const scene::Heaps::Writer held = state.heaps->writer(range);
                const std::span<const std::byte> bytes = held.bytes();
                parts.out.bytes += bytes.size();
                // the rows the buildings' items took in the item table, which their update writes into their words:
                // the order the workers finished the tiles in
                const auto* b = p->name() == "buildings" ? mine.cpu_as<passes::BuildingTile>() : nullptr;
                if (b == nullptr) {
                    pieces.add(bytes);
                    continue;
                }
                const std::size_t rows = std::size_t{b->rows_at} * 16;
                pieces.add(bytes.first(rows));
                pieces.add(bytes.subspan(rows + (std::size_t{(b->items + 3) / 4} * 16)));
            }
            pieces.add(std::as_bytes(std::span(mine.cell_first)));
            pieces.add(std::as_bytes(std::span(mine.values)));
            pieces.add(std::as_bytes(std::span(&mine.triangles, 1)));
        }
        parts.add(p->name(), pieces);
    }
}

/// What stage F decided for the frame.
void add_stage_f(const FrameBuilder& builder, Parts& parts) {
    const FrameState& state = builder.state();
    FrameCheck& out = parts.out;
    Pieces block;
    shaders::FrameBlock b = state.block;
    b.camera.flags.y = 0; // the frame's number
    b.info.z = 0;         // the item table's rows, free ones among them
    block.add(std::as_bytes(std::span(&b, 1)));
    parts.add("block", block);

    // the tiles in the frame's order; a tile's first place there stands for it below, since its handle follows the
    // order the workers finished in
    Pieces cover;
    std::unordered_map<std::uint32_t, std::uint64_t> place_of;
    std::vector<std::uint32_t> texels;
    for (const scene::CoverTile& t : state.cover->upright()) {
        if (t.drawn == nullptr) continue;
        place_of.try_emplace(t.drawn->handle, place_of.size());
        const std::array<std::uint64_t, 8> tile{t.key.packed(),
                                                t.drawn->key.packed(),
                                                t.drawn->level,
                                                t.cells,
                                                std::bit_cast<std::uint32_t>(t.fade),
                                                std::bit_cast<std::uint32_t>(t.sun_weight),
                                                t.under ? 1U : 0U,
                                                t.topped};
        cover.add(std::as_bytes(std::span(t.drawn->pack)));
        cover.add(std::as_bytes(std::span(tile)));
        cover.add(std::as_bytes(std::span(&t.place, 1)));
        texels.clear();
        if (t.sun) {
            sun::texels_of(*t.sun, texels);
            out.samples += t.sun->now->count;
            for (const std::uint64_t w : t.sun->now->words) out.lit += static_cast<std::size_t>(std::popcount(w));
        }
        cover.add(std::as_bytes(std::span(texels)));
    }
    parts.add("tiles", cover);

    const Ranks& ranks = *state.ranks;
    const scene::ItemTable& items = *state.items;
    out.items = ranks.order().size();
    std::vector<std::uint64_t> words;
    words.reserve(out.items * 9);
    for (const std::uint32_t row : ranks.order()) {
        const auto place = place_of.find(items.tile()[row]);
        words.push_back(place != place_of.end() ? place->second : ~std::uint64_t{0});
        words.push_back(items.kind()[row]);
        words.push_back(items.order()[row]);
        words.push_back(items.owner()[row]);
        words.push_back(items.building()[row]);
        words.push_back(ranks.first_slot()[row]);
        words.push_back(ranks.table()[row]);
        words.push_back(ranks.band()[row]);
        words.push_back(std::bit_cast<std::uint64_t>(ranks.depth()[row]));
    }
    Pieces order;
    order.add(std::as_bytes(std::span(words)));
    parts.add("order", order);

    Pieces slots;
    slots.add(std::as_bytes(state.selectors->table()));
    words.assign({state.ground_slots, ranks.slots()});
    for (const std::unique_ptr<Pass>& p : builder.passes()) {
        words.push_back(p->first_ground_slot());
        words.push_back(p->first_tail_slot());
    }
    slots.add(std::as_bytes(std::span(words)));
    parts.add("slots", slots);
}

} // namespace

style::CameraState frame_check_camera() noexcept {
    constexpr std::uint32_t width = 1080;
    constexpr std::uint32_t height = 2400;
    constexpr double density = 1080.0 / 412.0;
    style::CameraState c{};
    c.version = style::camera_state_version;
    c.flags = style::camera_flag::rest;
    // 10 m west and 30 m north of the Westerkerk, yaw 52°, 38° down, 430 m
    const double kx = 111320 * pymath::cos(pymath::radians(52.3746));
    c.latitude = 52.3746 + (30.0 / 110540.0);
    c.longitude = 4.8840 - (10.0 / kx);
    c.bearing = 52.0;
    c.pitch = 52.0;
    c.distance = 430.0;
    c.density = density;
    c.width_px = width;
    c.height_px = height;
    c.width_dp = static_cast<std::uint32_t>(std::lround(width / density));
    c.height_dp = static_cast<std::uint32_t>(std::lround(height / density));
    c.principal_x = c.width_dp / 2.0;
    c.principal_y = c.height_dp * 0.48;
    return c;
}

style::ThemeBlock frame_check_theme() noexcept {
    namespace flag = style::theme_flag;
    style::ThemeBlock b{};
    b.version = 1;
    b.flags = flag::weather | flag::shadow_blur | flag::cloud_shadows | flag::water_gradient | flag::wet_set;
    b.year = 2026;
    b.month = 10;
    b.day = 1;
    b.hour = 16;
    b.minute = 0;
    b.moment = style::MomentName::sunny;
    b.weather_code = 2;
    b.sky_top = {.r = 0x7F, .g = 0xA6, .b = 0xDA, .a = 255};
    b.sky_horizon = {.r = 0xDC, .g = 0xE7, .b = 0xF2, .a = 255};
    b.haze = {.r = 0xDF, .g = 0xE6, .b = 0xEE, .a = 255};
    b.sun = {.r = 0xFF, .g = 0xEB, .b = 0xCB, .a = 255};
    b.ambient = {.r = 0x93, .g = 0xA6, .b = 0xCC, .a = 255};
    b.ground = {.r = 0xD6, .g = 0xCF, .b = 0xC2, .a = 255};
    b.road = {.r = 0xC9, .g = 0xC1, .b = 0xB4, .a = 255};
    b.water = {.r = 0x4F, .g = 0x75, .b = 0x90, .a = 255};
    b.water_top = {.r = 0xA6, .g = 0xBF, .b = 0xD4, .a = 255};
    b.water_bottom = {.r = 0x2D, .g = 0x50, .b = 0x6C, .a = 255};
    b.shadow = {.r = 0x27, .g = 0x30, .b = 0x5A, .a = 255};
    b.haze_max = 0.22 * 0.85;
    b.sun_k = 1.0;
    b.amb_k = 0.6;
    b.sky_k = 1.0;
    b.shadow_opacity = 0.32;
    b.shadow_blur = 0.6;
    b.cloud_shadows = 0.42;
    b.sun_vector = {sun::bundled_sun.x, sun::bundled_sun.y, sun::bundled_sun.z};
    b.sun_azimuth = 213.5;
    b.sun_elevation = 16.1;
    b.cloud = 0.42;
    b.cloud_low = 0.1;
    b.wind = 14.0;
    b.gust = 27.0;
    b.wind_direction = 225.0;
    b.temperature = 14.2;
    b.pressure = 1012.5;
    b.visibility = 24000.0;
    b.humidity = 72.0;
    return b;
}

gpu::Result<FrameCheck> frame_check(const gpu::Device& device, const gpu::PipelineCache& cache,
                                    tiles::PackRef westerkerk) {
    ATLAS_GPU_LET(builder, FrameBuilder::create(device, cache, make_passes(frame_check_passes), {.grounded = true}));
    // The world's clock is the frames' time: its workers stamp each tile's publication with it, the cover fades by it.
    std::atomic<double> now{0.0};
    ATLAS_GPU_LET(
        world, scene::World::create(device, builder->passes(), {.workers = 2, .clock = [&now] { return now.load(); }}));
    world->set_coarser_enclosing(true);
    if (auto added = world->store().add(westerkerk); !added) {
        return gpu::fail(std::format("the pack {}: {}", westerkerk.id, tiles::describe(added.error())));
    }
    const style::CameraState camera = frame_check_camera();
    const style::ThemeBlock theme = frame_check_theme();
    FrameInputs inputs{.camera = camera, .theme = theme, .seconds = 0, .mode = Mode::full, .scene = world.get()};
    FrameCheck out;
    // The frame at `t` seconds, the drawn pack's profile on the theme (as MapFrame::next lights the map), then what it
    // asked the workers for.
    const auto decide_at = [&](double t) {
        now.store(t);
        inputs.seconds = t;
        (void)world->ladder(camera);
        const tiles::StorePack* pack = world->active();
        inputs.theme = pack != nullptr ? with_pack(theme, *pack) : theme;
        builder->set_inputs(inputs);
        const bool decided = builder->decide(++out.frames);
        world->residency().wait_idle();
        if (world->sun() != nullptr) world->sun()->wait_idle();
        world->pack_stage().wait_idle();
        return decided;
    };
    // Frames until the world settles: every tile the cover asks for built and drawn, two frames running, so that the
    // second has taken the sun bits the first asked for.
    int settled = 0;
    for (int f = 0; f < max_settle_frames && settled < 2; ++f) {
        if (!decide_at(settle_step * f)) return gpu::fail("the camera names no frame size");
        const bool whole = !world->cover()->tiles().empty() && world->cover()->missing() == 0 &&
                           world->residency().stats().pending == 0;
        settled = whole ? settled + 1 : 0;
    }
    if (settled < 2) {
        return gpu::fail(std::format("the world did not settle in {} frames: {} tiles missing", max_settle_frames,
                                     world->cover()->missing()));
    }
    for (const double t : check_times) (void)decide_at(t);
    const FrameState& state = builder->state();
    if (state.cover == nullptr || state.items == nullptr || state.heaps == nullptr || state.ranks == nullptr ||
        state.selectors == nullptr) {
        return gpu::fail("the frame drew no scene");
    }
    Parts parts{.out = out, .all = {}};
    add_stage_t(*builder, parts);
    add_stage_f(*builder, parts);
    out.hash = first8(parts.all.finish());
    return out;
}

std::string parts_of(const FrameCheck& check) {
    std::string s;
    for (const FrameCheck::Part& p : check.parts) {
        s += std::format("{}{} {:016x}", s.empty() ? "" : ", ", p.name, p.hash);
    }
    return s;
}

std::string frame_line(const gpu::Device& device, const gpu::PipelineCache& cache, tiles::PackRef westerkerk) {
    const auto check = frame_check(device, cache, std::move(westerkerk));
    if (!check) return "frame unavailable: " + check.error().text();
    if (check->hash == frame_check_expected) return std::format("frame {:016x} ok", check->hash);
    return std::format("frame {:016x} FAIL expected {:016x}: {}", check->hash, frame_check_expected, parts_of(*check));
}

} // namespace atlas::frame
