// The frame's check (frame/FrameCheck.hpp) on the host's Vulkan: the Westerkerk as the core cuts the app's pack of it
// (tests/load/westerkerk.hpp, the pack VK facts runs the check over) at the engine references' home, settled without
// drawing, packs and decides a whole picture (its tiles drawn, its buildings ranked, the sun's bits in), the same
// twice, and hashes to frame_check_expected, which ci/hashes.env's ATLAS_FRAME_HASH holds the emulator to.
#include "frame/FrameCheck.hpp"
#include "gpu/PipelineCache.hpp"
#include "tests/gpu/gpu_fixture.hpp"
#include "tests/load/westerkerk.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <format>
#include <string>

using namespace atlas;

TEST_CASE("the frame's check: the Westerkerk the core cuts for the app, at the home, packs and decides one frame every "
          "time, the host's") {
    const std::filesystem::path pack = atlas::test::westerkerk_core_pack();
    ATLAS_REQUIRE(!pack.empty(), "the Westerkerk's pack is made");
    auto session = test::open_session();
    if (!session) return;
    auto cache = gpu::PipelineCache::open(session->device->handle(), session->device->facts(), {}, 0, false);
    ATLAS_REQUIRE(cache.has_value(), cache.error().text());
    const tiles::PackRef westerkerk{.id = "amsterdam", .kind = tiles::PackKind::render, .path = pack.string()};
    const auto first = frame::frame_check(*session->device, *cache, westerkerk);
    ATLAS_REQUIRE(first.has_value(), first.error().text());
    MESSAGE(std::format("frame {:016x}: {}; {} tiles drawn of {} bytes, {} items, {} of {} sun samples lit, {} frames",
                        first->hash, frame::parts_of(*first), first->tiles, first->bytes, first->items, first->lit,
                        first->samples, first->frames));
    CHECK(first->tiles > 0);
    CHECK(first->bytes > 1'000'000);
    // the buildings ranked, their sun's bits in
    CHECK(first->items > 1000);
    CHECK(first->lit > 0);
    CHECK(first->lit < first->samples);
    // the workers build the tiles in any order: the frame is the same, part by part
    const auto second = frame::frame_check(*session->device, *cache, westerkerk);
    ATLAS_REQUIRE(second.has_value(), second.error().text());
    CHECK(second->hash == first->hash);
    CHECK(frame::parts_of(*second) == frame::parts_of(*first));
    CHECK(second->bytes == first->bytes);
    if constexpr (frame::frame_check_expected == 0) {
        MESSAGE("frame_check_expected is not named yet");
    } else {
        CHECK_MESSAGE(first->hash == frame::frame_check_expected,
                      std::format("frame_check_expected is {:016x}, the check gives {:016x}",
                                  frame::frame_check_expected, first->hash));
        CHECK(frame::frame_line(*session->device, *cache, westerkerk) == std::format("frame {:016x} ok", first->hash));
    }
    CHECK(session->take_messages().empty());
}
