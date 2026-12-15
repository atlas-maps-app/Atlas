// The captured values' helper (tests/gpu/captured.hpp), without a GPU: a frame's value against SHA-256 as Python's
// hashlib has it, the file's lines and which value a platform takes, and the file kept in the repository.
#if !defined(__ANDROID__)

#include "gpu/Facts.hpp"
#include "gpu/Offscreen.hpp"
#include "tests/base/require.hpp"
#include "tests/gpu/captured.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

using namespace atlas;

TEST_CASE("captured: a frame's value is the first eight bytes of the SHA-256 over its size and its pixels") {
    // hashlib.sha256(struct.pack('<II', width, height) + bytes).hexdigest()[:16]
    const gpu::Pixels wide{.width = 2, .height = 1, .rgba = {1, 2, 3, 255, 4, 5, 6, 255}};
    CHECK(test::frame_value(wide) == 0x4424'E00E'F6F1'F4B6ULL);
    // the same bytes as a picture of another shape, and a level more in one channel
    const gpu::Pixels tall{.width = 1, .height = 2, .rgba = wide.rgba};
    CHECK(test::frame_value(tall) == 0x62AF'60CA'4696'1829ULL);
    const gpu::Pixels other{.width = 2, .height = 1, .rgba = {1, 2, 3, 255, 4, 5, 7, 255}};
    CHECK(test::frame_value(other) == 0x9977'F63B'E199'E0E1ULL);
}

TEST_CASE("captured: a platform takes its own value of a frame, else the one CI's two lavapipes share") {
    const auto kept = test::CapturedValues::parse("# the head\n"
                                                  "\n"
                                                  "lavapipe\ttrees: home\t00000000000000aa\n"
                                                  "lavapipe\ttrees: board\t00000000000000bb\n"
                                                  "lavapipe-arm64\ttrees: home\t00000000000000cc\n"
                                                  "lavapipe-x86_64\titems: quay, at rest\tffffffffffffffff\n");
    ATLAS_REQUIRE(kept.has_value(), kept.error());
    CHECK(kept->find("lavapipe-x86_64", "trees: home") == 0xAAU);
    CHECK(kept->find("lavapipe-arm64", "trees: home") == 0xCCU);
    CHECK(kept->find("lavapipe-arm64", "trees: board") == 0xBBU);
    CHECK(kept->find("lavapipe-x86_64", "items: quay, at rest") == 0xFFFF'FFFF'FFFF'FFFFULL);
    CHECK_FALSE(kept->find("lavapipe-arm64", "items: quay, at rest").has_value());
    CHECK_FALSE(kept->find("lavapipe-macos", "trees: home").has_value());
    CHECK(kept->has("lavapipe-x86_64"));
    CHECK(kept->has("lavapipe-arm64"));
    CHECK_FALSE(kept->has("lavapipe-macos"));
    // none kept at all, as before the first run's values are taken
    const auto none = test::CapturedValues::parse("# the head\n");
    ATLAS_REQUIRE(none.has_value(), none.error());
    CHECK_FALSE(none->has("lavapipe-x86_64"));
}

TEST_CASE("captured: a line that is no value is named, not passed over") {
    struct Wrong {
        std::string_view text;
        std::string_view why;
    };
    const std::array<Wrong, 6> cases{{
        {.text = "# head\nlavapipe trees: home 00000000000000aa\n", .why = "line 2: no platform, name and value"},
        {.text = "lavapipe\ttrees: home\taa\n", .why = "line 1: \"aa\" is not 16 hex digits"},
        {.text = "lavapipe\ttrees: home\t00000000000000ag\n",
         .why = "line 1: \"00000000000000ag\" is not 16 hex digits"},
        {.text = "\ttrees: home\t00000000000000aa\n", .why = "line 1: no platform or no name"},
        {.text = "lavapipe\t\t00000000000000aa\n", .why = "line 1: no platform or no name"},
        {.text = "lavapipe\ta\t00000000000000aa\nlavapipe\ta\t00000000000000ab\n",
         .why = "line 2: lavapipe has \"a\" twice"},
    }};
    for (const Wrong& c : cases) {
        const auto kept = test::CapturedValues::parse(c.text);
        CAPTURE(std::string(c.why));
        ATLAS_REQUIRE(!kept.has_value());
        CHECK(kept.error() == c.why);
    }
}

TEST_CASE("captured: the repository's values are read whole, in order, each for a platform there is") {
    const auto kept = test::captured_values();
    ATLAS_REQUIRE(kept.has_value(), kept.error());
    for (const auto& [key, value] : kept->all()) {
        const auto& [platform, name] = key;
        CAPTURE(name);
        const bool known = platform == test::captured_shared || platform == "lavapipe-x86_64" ||
                           platform == "lavapipe-arm64" || platform == "lavapipe-macos";
        CHECK_MESSAGE(known, "no platform is named " << platform);
        // a frame both of CI's draw has a value on both
        if (platform == "lavapipe-x86_64") CHECK(kept->find("lavapipe-arm64", name).has_value());
        if (platform == "lavapipe-arm64") CHECK(kept->find("lavapipe-x86_64", name).has_value());
    }
    // the file's lines in their order, so a run's values change only their own
    std::ifstream in(std::string(ATLAS_TESTS_DIR) + "/gpu/captured.tsv", std::ios::binary);
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.front() != '#') lines.push_back(line);
    }
    CHECK(lines.size() == kept->all().size());
    CHECK(std::ranges::is_sorted(lines));
}

TEST_CASE("captured: lavapipe's frames alone have a platform, and a picture's file takes the frame's name") {
    gpu::Facts facts;
    CHECK(test::captured_platform(facts).empty());
    facts.driver_id = vk::DriverId::eMesaLlvmpipe;
    CHECK(test::captured_platform(facts).empty()); // the driver's properties not read
    facts.driver_properties = true;
    CHECK(test::captured_platform(facts).starts_with("lavapipe-"));
    facts.driver_id = vk::DriverId::eArmProprietary;
    CHECK(test::captured_platform(facts).empty());
    CHECK(test::captured_file("trees: home 1x/direct at rest (painter's order)") ==
          "trees- home 1x-direct at rest (painter-s order).ppm");
}

#endif
