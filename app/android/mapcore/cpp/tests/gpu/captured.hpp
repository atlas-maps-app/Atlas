// The captured values: a frame held to the value kept of it, the whole picture's hash, born in a run where the test's
// other reference passed on the same frame. They hold what that reference no longer says once it is gone: what a
// compute stage decided on the GPU, which a raster of the stage's own records cannot see, a fault there moving the
// records and the pixels alike.
//
// tests/gpu/captured.tsv keeps them, a line a value by its platform and the frame's name, for Mesa's lavapipe alone:
// another driver rounds its own way. A frame that differs from its value, or has none where its platform has any, fails
// its test, says both and leaves its picture in captured_folder(). A change that means to move them is looked at in
// those pictures, then `tools/ctest/captured.py --run <Core run>` takes the run's values into the file. A platform the
// file has no value for is not compared: its frames' values are printed, and the test says so.
#pragma once

#include "gpu/Device.hpp"
#include "gpu/Facts.hpp"
#include "gpu/Offscreen.hpp"
#include "tests/base/require.hpp"
#include "tiles/Checksums.hpp"

#include <doctest/doctest.h>

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace atlas::test {

/// A frame's value: the first eight bytes of the SHA-256 over its width and height (32 bits each, the low byte first)
/// and its pixels' bytes (R, G, B, A, the top row first).
[[nodiscard]] inline std::uint64_t frame_value(const gpu::Pixels& pixels) {
    std::array<std::byte, 8> size{};
    for (std::size_t i = 0; i < 4; ++i) {
        size[i] = static_cast<std::byte>((pixels.width >> (8 * i)) & 0xFFU);
        size[i + 4] = static_cast<std::byte>((pixels.height >> (8 * i)) & 0xFFU);
    }
    tiles::Sha256 sha;
    sha.update(size);
    sha.update(std::as_bytes(std::span(pixels.rgba)));
    const tiles::Sha256Digest digest = sha.finish();
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < 8; ++i) value = (value << 8U) | std::to_integer<std::uint64_t>(digest[i]);
    return value;
}

/// The platform that stands for both of CI's, lavapipe-x86_64 and lavapipe-arm64, where they draw a frame alike.
inline constexpr std::string_view captured_shared = "lavapipe";

/// The platform a device's frames are kept under, named as the engine's references name theirs (:mapcorecheck's
/// Likeness.platform): lavapipe's by the machine it draws on; none ("") for another driver.
[[nodiscard]] inline std::string_view captured_platform(const gpu::Facts& facts) {
    if (!facts.driver_properties || facts.driver_id != vk::DriverId::eMesaLlvmpipe) return {};
#if defined(__APPLE__)
    return "lavapipe-macos";
#elif defined(__aarch64__)
    return "lavapipe-arm64";
#else
    return "lavapipe-x86_64";
#endif
}

/// The values kept (tests/gpu/captured.tsv): `<platform><TAB><name><TAB><16 hex digits>` a line; a line that starts
/// with # says something, an empty one nothing.
class CapturedValues {
public:
    /// The values in `text`, or its first line that is not one and why.
    [[nodiscard]] static std::expected<CapturedValues, std::string> parse(std::string_view text) {
        CapturedValues kept;
        std::size_t number = 0;
        while (!text.empty()) {
            ++number;
            const std::size_t end = text.find('\n');
            const std::string_view line = text.substr(0, end);
            text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
            if (line.empty() || line.front() == '#') continue;
            const std::size_t first = line.find('\t');
            const std::size_t second = first == std::string_view::npos ? first : line.find('\t', first + 1);
            if (second == std::string_view::npos) {
                return std::unexpected(std::format("line {}: no platform, name and value", number));
            }
            const std::string_view platform = line.substr(0, first);
            const std::string_view name = line.substr(first + 1, second - first - 1);
            const std::string_view digits = line.substr(second + 1);
            std::uint64_t value = 0;
            const auto read = std::from_chars(digits.data(), digits.data() + digits.size(), value, 16);
            if (digits.size() != 16 || read.ec != std::errc{} || read.ptr != digits.data() + digits.size()) {
                return std::unexpected(std::format("line {}: \"{}\" is not 16 hex digits", number, digits));
            }
            if (platform.empty() || name.empty()) {
                return std::unexpected(std::format("line {}: no platform or no name", number));
            }
            if (!kept.values_.emplace(std::pair(std::string(platform), std::string(name)), value).second) {
                return std::unexpected(std::format("line {}: {} has \"{}\" twice", number, platform, name));
            }
        }
        return kept;
    }

    /// Whether any value is kept for `platform`.
    [[nodiscard]] bool has(std::string_view platform) const {
        for (const auto& [key, value] : values_) {
            if (key.first == platform || (key.first == captured_shared && shares(platform))) return true;
        }
        return false;
    }

    /// The value kept of frame `name` on `platform`: its own, else the one CI's two share.
    [[nodiscard]] std::optional<std::uint64_t> find(std::string_view platform, std::string_view name) const {
        const auto own = values_.find(std::pair(std::string(platform), std::string(name)));
        if (own != values_.end()) return own->second;
        if (!shares(platform)) return std::nullopt;
        const auto shared = values_.find(std::pair(std::string(captured_shared), std::string(name)));
        return shared != values_.end() ? std::optional(shared->second) : std::nullopt;
    }

    /// Every value, by platform and name in their order.
    [[nodiscard]] const std::map<std::pair<std::string, std::string>, std::uint64_t>& all() const noexcept {
        return values_;
    }

private:
    /// Whether the shared values are `platform`'s too.
    [[nodiscard]] static bool shares(std::string_view platform) {
        return platform == "lavapipe-x86_64" || platform == "lavapipe-arm64";
    }

    std::map<std::pair<std::string, std::string>, std::uint64_t> values_;
};

/// The file the values are kept in, as the tests read it.
[[nodiscard]] inline std::expected<CapturedValues, std::string> captured_values() {
    const std::filesystem::path path = std::filesystem::path(ATLAS_TESTS_DIR) / "gpu" / "captured.tsv";
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::unexpected(std::format("{} cannot be read", path.string()));
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    auto kept = CapturedValues::parse(text);
    if (!kept) return std::unexpected(std::format("{}: {}", path.string(), kept.error()));
    return kept;
}

/// Where a frame that does not have its value leaves its picture: on a runner of CI's in the folder core.yml keeps as
/// the shard's results (its artifact ctest-<job>-<shard>), else in the tests' scratch folder.
[[nodiscard]] inline std::filesystem::path captured_folder() {
    const auto variable = [](const char* name) {
        const char* v = std::getenv(name); // NOLINT(concurrency-mt-unsafe): no test changes the environment
        return v == nullptr ? std::string() : std::string(v);
    };
    const std::string temp = variable("RUNNER_TEMP");
    const std::string job = variable("JOB");
    const std::string shard = variable("SHARD");
    if (temp.empty() || job.empty() || shard.empty()) {
        return std::filesystem::path(ATLAS_TEST_SCRATCH) / "captured";
    }
    return std::filesystem::path(temp) / "ctest" / job / shard / "captured";
}

/// A frame's name as its picture's file's: letters, digits and a few signs, for an artifact takes no other.
[[nodiscard]] inline std::string captured_file(std::string_view name) {
    std::string file;
    for (const char c : name) {
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' ||
                           c == '.' || c == '_' || c == '-' || c == '(' || c == ')';
        file += plain ? c : '-';
    }
    return file + ".ppm";
}

/// Holds frame `pixels`, drawn on `device`, to the value kept under `name` (the test's group, a colon, the frame: each
/// its own), as this file's head says.
inline void check_frame(const std::string& name, const gpu::Pixels& pixels, const gpu::Device& device) {
    const std::string_view platform = captured_platform(device.facts());
    if (platform.empty()) return;
    static const std::expected<CapturedValues, std::string> kept = captured_values();
    ATLAS_REQUIRE(kept.has_value(), kept.error());
    static std::set<std::string> drawn;
    CHECK_MESSAGE(drawn.insert(name).second, "two frames are named \"" << name << "\"");
    const std::uint64_t value = frame_value(pixels);
    // tools/ctest/captured.py reads this line: whole, though another thread's log line comes between two writes
    (void)std::fflush(stdout);
    MESSAGE(std::format("captured {:016x} {} {}", value, platform, name));
    (void)std::fflush(stdout);
    if (!kept->has(platform)) {
        static bool said = false;
        if (!std::exchange(said, true)) {
            MESSAGE("no captured value is kept for " << std::string(platform)
                                                     << ": its frames' are printed, not compared");
        }
        return;
    }
    const std::optional<std::uint64_t> was = kept->find(platform, name);
    if (was == value) return;
    const std::filesystem::path picture = captured_folder() / captured_file(name);
    std::error_code ignored;
    std::filesystem::create_directories(picture.parent_path(), ignored);
    const bool written = gpu::write_ppm(pixels, picture.string());
    const std::string differs = std::format("{}: {:016x} on {}, where {} is kept; its picture: {}", name, value,
                                            platform, was ? std::format("{:016x}", *was) : std::string("none"),
                                            written ? picture.string() : "not written");
    CHECK_MESSAGE(was == value, differs);
}

} // namespace atlas::test
