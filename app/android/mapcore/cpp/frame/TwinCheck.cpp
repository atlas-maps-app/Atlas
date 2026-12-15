// The twin's check (frame/TwinCheck.hpp).
#include "frame/TwinCheck.hpp"

#include "frame/FrameBuilder.hpp"
#include "frame/FrameCheck.hpp"
#include "frame/MapFrame.hpp"
#include "frame/PassRegistry.hpp"
#include "passes/Walls.hpp"
#include "scene/World.hpp"
#include "sun/Buckets.hpp"
#include "tiles/Checksums.hpp"
#include "tiles/Error.hpp"
#include "twin/Twin.hpp"

#include <atomic>
#include <format>
#include <memory>
#include <utility>

namespace atlas::frame {

namespace {

/// The frames of stage F the world may take to settle (host_frame::draw's).
constexpr int max_settle_frames = 300;

} // namespace

gpu::Result<TwinCheck> twin_check(const gpu::Device& device, const gpu::PipelineCache& cache,
                                  tiles::PackRef westerkerk) {
    ATLAS_GPU_LET(builder, FrameBuilder::create(device, cache, make_passes(twin_check_passes)));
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
    twin::Stream stream;
    std::uint64_t number = 0;
    // Stage F at `t` seconds, emitted, the drawn pack's profile on the theme (as MapFrame::next lights the map).
    const auto emit_at = [&](double t) {
        now.store(t);
        inputs.seconds = t;
        (void)world->ladder(camera);
        const tiles::StorePack* pack = world->active();
        inputs.theme = pack != nullptr ? with_pack(theme, *pack) : theme;
        builder->set_inputs(inputs);
        builder->emit(stream, ++number);
    };
    // Frames until the world settles (host_frame::draw's rule): the cover's tiles built and drawn, the sun's bits in;
    // or nothing under way, what is missing waiting for room in the heaps and every resident tile drawn, a few frames
    // running.
    int frames = 0;
    int waiting = 0;
    for (; frames < max_settle_frames; ++frames) {
        emit_at(0.02 * frames);
        world->residency().wait_idle();
        if (world->sun() != nullptr) world->sun()->wait_idle();
        world->pack_stage().wait_idle();
        const scene::ResidencyStats residency = world->residency().stats();
        if (frames >= 2 && residency.pending == 0 && world->cover()->missing() == 0) break;
        const bool stuck =
            residency.pending == 0 && residency.waiting > 0 && residency.resident <= world->cover()->tiles().size();
        waiting = stuck ? waiting + 1 : 0;
        if (waiting >= 3) break;
    }
    // Then a second on, past every fade, twice (the frames' two slots); the last frame's stream is the check's.
    const double settled = (0.02 * frames) + 1.0;
    emit_at(settled);
    emit_at(settled + 0.02);
    if (stream.bytes().empty()) return gpu::fail("the frame emitted nothing");
    TwinCheck out;
    const tiles::Sha256Digest d = tiles::Sha256::of(stream.bytes());
    for (std::size_t k = 0; k < 8; ++k) out.hash = (out.hash << 8U) | static_cast<std::uint64_t>(d[k]);
    out.bytes = stream.bytes().size();
    out.frames = static_cast<std::uint32_t>(frames) + 3;
    out.tiles = world->cover()->tiles().size();
    for (const std::unique_ptr<Pass>& p : builder->passes()) {
        if (p->name() != "buildings") continue;
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): "buildings" is passes::Buildings
        const passes::Buildings::Emitted emitted = static_cast<const passes::Buildings&>(*p).emitted();
        out.elements = emitted.elements;
        out.sunlit = emitted.sunlit;
    }
    return out;
}

std::string twin_line(const gpu::Device& device, const gpu::PipelineCache& cache, tiles::PackRef westerkerk) {
    const auto check = twin_check(device, cache, std::move(westerkerk));
    if (!check) return "twin unavailable: " + check.error().text();
    if (check->hash == twin_check_expected) return std::format("twin {:016x} ok", check->hash);
    return std::format("twin {:016x} FAIL expected {:016x}", check->hash, twin_check_expected);
}

} // namespace atlas::frame
