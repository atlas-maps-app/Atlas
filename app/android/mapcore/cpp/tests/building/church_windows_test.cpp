// A church's own windows (geometry/ChurchWindows.hpp): render/closeup.py's bays, arches, glass and leading.
#include "base/pymath/PyMath.hpp"
#include "geometry/ChurchWindows.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <limits>

using namespace atlas;
using geometry::V2;
using geometry::V3;

TEST_CASE("church windows: a bay of about six metres each, round-arched, the glass and the leading set into the wall") {
    // a wall 20 m long facing north (out of the building toward -z), 15 m tall
    const auto w = geometry::church_windows(V2(0.0, 0.0), V2(20.0, 0.0), 0.0, 15.0, V2(0.0, -1.0));
    // int(20 / 6.2) = 3 bays of 6.67 m; half a window 1.1 m (a fifth of a bay, at most 1.1); the sill at 3.2 m (22 % of
    // the wall, at most 3.2), the arch's spring at 15 - 2.1 (14 %, at most 2.4) - 1.1
    REQUIRE(w.size() == 3);
    const double uc = 0.5 * (20.0 / 3.0);
    const geometry::ChurchWindow& first = w.front();
    CHECK(first.reveal[0] == V3(uc - 1.1, 3.2, 0.0));
    CHECK(first.reveal[1] == V3(uc + 1.1, 3.2, 0.0));
    CHECK(first.reveal[2] == V3(uc + 1.1, 11.8, 0.0));       // the half circle from the right
    CHECK(first.reveal[10].x == doctest::Approx(uc - 1.1));  // to the left
    CHECK(first.reveal[6].y == doctest::Approx(11.8 + 1.1)); // its top
    // the stone 0.22 m wider all round, below the sill too; the glass 0.38 m into the building (+z here)
    CHECK(first.stone[0] == V3(uc - 1.32, 3.2 - 0.22, 0.0));
    CHECK(first.stone[6].y == doctest::Approx(11.8 + 1.32));
    CHECK(first.glass[0] == V3(uc - 1.1, 3.2, 0.38));
    // the leading 0.37 m in: the mullion from the sill to the arch's top, then a transom every 1.5 m below the spring
    REQUIRE(first.lead.size() == 6);
    CHECK(first.lead[0][0] == V3(uc, 3.2, 0.37));
    CHECK(first.lead[0][1] == V3(uc, 11.8 + 1.1, 0.37));
    for (std::size_t k = 1; k < first.lead.size(); ++k) {
        CHECK(first.lead[k][0].y == doctest::Approx(3.2 + (1.5 * static_cast<double>(k))));
        CHECK(first.lead[k][0].x == doctest::Approx(uc - 1.1));
        CHECK(first.lead[k][1].x == doctest::Approx(uc + 1.1));
    }
    CHECK(w.back().reveal[0].x == doctest::Approx((2.5 * (20.0 / 3.0)) - 1.1));
    // none on a wall under 6 m tall or 3 m long, nor where the sill and the spring stand under 2 m apart
    CHECK(geometry::church_windows(V2(0.0, 0.0), V2(20.0, 0.0), 0.0, 5.9, V2(0.0, -1.0)).empty());
    CHECK(geometry::church_windows(V2(0.0, 0.0), V2(2.9, 0.0), 0.0, 15.0, V2(0.0, -1.0)).empty());
    // a short wall still takes one bay, its window as wide as a fifth of it
    const auto one = geometry::church_windows(V2(0.0, 0.0), V2(4.0, 0.0), 0.0, 12.0, V2(0.0, -1.0));
    REQUIRE(one.size() == 1);
    CHECK(one.front().reveal[1].x - one.front().reveal[0].x == doctest::Approx(2 * 0.8));
}

namespace {
// a window's transoms as the renders step them: y += 1.5 from the sill while under the spring
std::uint32_t stepped(double ys, double ye) {
    std::uint32_t n = 0;
    double y = ys + 1.5;
    while (y < ye) {
        ++n;
        y += 1.5;
    }
    return n;
}
} // namespace

TEST_CASE("church windows: a wall longer or taller than the frame draws makes what it draws, counted in full") {
    const V2 north(0.0, -1.0);
    // a wall 2 km tall: the sill at 3.2, the spring at 2000 - 2.4 - 1.1; the renders step 1,328 transoms, the frame
    // draws 255 of them (its jobs' byte), and the record keeps them all
    const auto tall = geometry::church_windows(V2(0.0, 0.0), V2(20.0, 0.0), 0.0, 2000.0, north);
    REQUIRE(tall.size() == 3);
    CHECK(tall.front().lead.size() == 1 + geometry::most_drawn_church_count);
    CHECK(tall.back().lead.back()[0].y == doctest::Approx(3.2 + (1.5 * geometry::most_drawn_church_count)));
    const geometry::ChurchWindowCounts counted =
        geometry::church_window_counts(V2(0.0, 0.0), V2(20.0, 0.0), 0.0, 2000.0);
    CHECK(counted.bays == 3);
    CHECK(counted.transoms == stepped(3.2, 2000.0 - 2.4 - 1.1));
    CHECK(counted.transoms == 1328);
    // a wall 20 km long: int(20000 / 6.2) = 3,225 bays; the frame lays the 255 it draws along the whole wall, and so
    // does church_windows
    const auto lng = geometry::church_windows(V2(0.0, 0.0), V2(20000.0, 0.0), 0.0, 15.0, north);
    REQUIRE(lng.size() == geometry::most_drawn_church_count);
    const double bw = 20000.0 / geometry::most_drawn_church_count;
    CHECK(lng[1].reveal[0].x == doctest::Approx((1.5 * bw) - 1.1));
    CHECK(lng.back().reveal[1].x == doctest::Approx(20000.0 - (0.5 * bw) + 1.1));
    CHECK(geometry::church_window_counts(V2(0.0, 0.0), V2(20000.0, 0.0), 0.0, 15.0).bays == 3225);
    // a million metres tall: the counts stop at what the record holds
    const geometry::ChurchWindowCounts high = geometry::church_window_counts(V2(0.0, 0.0), V2(20.0, 0.0), 0.0, 1e6);
    CHECK(high.bays == 3);
    CHECK(high.transoms == geometry::most_church_count);
    // within both bounds, the counts are church_windows' own
    for (const double top : {6.0, 9.7, 15.0, 40.0, 120.0, 380.0}) {
        for (const double len : {3.0, 6.2, 12.5, 100.0, 1500.0}) {
            const auto w = geometry::church_windows(V2(0.0, 0.0), V2(len, 0.0), 0.0, top, north);
            const auto c = geometry::church_window_counts(V2(0.0, 0.0), V2(len, 0.0), 0.0, top);
            CHECK(c.bays == w.size());
            CHECK(c.transoms == (w.empty() ? 0 : w.front().lead.size() - 1));
        }
    }
}

TEST_CASE("church windows: a wall no tile holds makes none, or the most its record keeps, at once") {
    const V2 north(0.0, -1.0);
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    // a top, a foot or a corner that is not finite: none (the renders' step would never reach an infinite spring)
    for (const double top : {inf, nan}) {
        CHECK(geometry::church_windows(V2(0.0, 0.0), V2(20.0, 0.0), 0.0, top, north).empty());
        CHECK(geometry::church_window_counts(V2(0.0, 0.0), V2(20.0, 0.0), 0.0, top) == geometry::ChurchWindowCounts{});
    }
    CHECK(geometry::church_window_counts(V2(0.0, 0.0), V2(20.0, 0.0), -inf, 15.0) == geometry::ChurchWindowCounts{});
    CHECK(geometry::church_window_counts(V2(0.0, 0.0), V2(inf, 0.0), 0.0, 15.0) == geometry::ChurchWindowCounts{});
    // a wall a billion kilometres long and as tall: the record's most of each, without a bay or a transom made
    const geometry::ChurchWindowCounts huge = geometry::church_window_counts(V2(0.0, 0.0), V2(1e12, 0.0), 0.0, 1e12);
    CHECK(huge.bays == geometry::most_church_count);
    CHECK(huge.transoms == geometry::most_church_count);
    const auto drawn = geometry::church_windows(V2(0.0, 0.0), V2(1e12, 0.0), 0.0, 1e12, north);
    CHECK(drawn.size() == geometry::most_drawn_church_count);
    CHECK(drawn.front().lead.size() == 1 + geometry::most_drawn_church_count);
    // a foot so high that a step of 1.5 m no longer moves it: the count stops at the record's most
    CHECK(geometry::church_window_counts(V2(0.0, 0.0), V2(20.0, 0.0), 1e17, 1e17 + 1000.0).transoms <=
          geometry::most_church_count);
}
