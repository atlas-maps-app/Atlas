// A stop of libc++'s hardening inside one of the crash guard's stages (the plant `frames:index`, gpu/Guard.hpp): the
// core ends by a trap, its last line says where, and the next start counts it as the driver's crash in that stage. The
// guard alone, without a device: the file needs no Vulkan.
#include "gpu/Guard.hpp"
#include "tests/base/death.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <utility>

using namespace atlas;

namespace {

[[nodiscard]] bool has(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

} // namespace

TEST_CASE("an index past a span's end in the frames stage stops by a trap, and the next start's guard counts it") {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / std::format("atlas-guard-index-{}", ::getpid());
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir);
    const auto start = [&dir](std::string plant) {
        return atlas::test::run_in_child([&dir, plant = std::move(plant)] {
            gpu::Guard guard(dir, "host-test-system", "build-a", plant);
            (void)guard.check_driver("a driver", "1.0");
            guard.enter(gpu::Stage::frames);
            guard.leave();
        });
    };

    // Without the plant the stage is entered and left: no signal, no marker.
    const auto clean = start("");
    CHECK(clean.signal == 0);
    CHECK_FALSE(std::filesystem::exists(dir / "guard"));

    const auto death = start("frames:index");
    INFO("signal " << death.signal << ", stderr: " << death.stderr_text);
    CHECK(death.trapped());
    CHECK(has(death.stderr_text, "vk guard planted index past a span's end at frames (attempt 1)\n"));
    CHECK_FALSE(has(death.stderr_text, "no hardening"));
    std::ifstream in(dir / "guard");
    const std::string marker{std::istreambuf_iterator<char>(in), {}};
    CHECK(marker.starts_with("stage frames\n"));

    gpu::Guard next(dir, "host-test-system", "build-a", "");
    const gpu::GuardVerdict verdict = next.check_start();
    MESSAGE("the next start: " << verdict.line);
    CHECK(verdict.retry_without_cache);
    CHECK_FALSE(verdict.off);
    CHECK(verdict.line.starts_with("vk guard frames a driver 1.0 attempt 1"));
    CHECK(verdict.line.ends_with(" build build-a"));
    std::filesystem::remove_all(dir, ec);
}
