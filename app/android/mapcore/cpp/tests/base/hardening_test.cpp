// libc++'s hardening (cmake/Toolchains.cmake, base/std_check.hpp): an index past a range's end stops the core in every
// build kind, the ones that ship among them, instead of reading what lies there.
#include "tests/base/death.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

// Each range ends inside memory that is its own array's or its own allocation's, so nothing but the hardening has a
// reason to stop the read: no page ends there, and AddressSanitizer reports by an exit or an abort, not a trap. The
// index and the value go through volatiles: the compiler neither knows the index nor drops the read.

TEST_CASE("an index one past a span's end stops by libc++'s trap, and the last one reads") {
    const std::array<int, 4> four{1, 2, 3, 4};
    const std::span<const int> three(four.data(), 3);
    const auto read = [&three](std::size_t at) {
        return atlas::test::run_in_child([&three, at] {
            const volatile std::size_t index = at;
            [[maybe_unused]] const volatile int value = three[index];
        });
    };
    const auto past = read(3);
    INFO("signal " << past.signal << ", stderr: " << past.stderr_text);
    CHECK(past.trapped());
    CHECK(read(2).signal == 0);
}

TEST_CASE("an index one past a vector's end, inside its capacity, stops by libc++'s trap, and the last one reads") {
    std::vector<int> three{1, 2, 3};
    three.reserve(8);
    const auto read = [&three](std::size_t at) {
        return atlas::test::run_in_child([&three, at] {
            const volatile std::size_t index = at;
            [[maybe_unused]] const volatile int value = three[index];
        });
    };
    const auto past = read(3);
    INFO("signal " << past.signal << ", stderr: " << past.stderr_text);
    CHECK(past.trapped());
    CHECK(read(2).signal == 0);
}

TEST_CASE("an index one past a string view's end stops by libc++'s trap, and the last one reads") {
    const std::string_view three = std::string_view("abcd").substr(0, 3);
    const auto read = [&three](std::size_t at) {
        return atlas::test::run_in_child([&three, at] {
            const volatile std::size_t index = at;
            [[maybe_unused]] const volatile char value = three[index];
        });
    };
    const auto past = read(3);
    INFO("signal " << past.signal << ", stderr: " << past.stderr_text);
    CHECK(past.trapped());
    CHECK(read(2).signal == 0);
}
