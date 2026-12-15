// A polyline of the ground's lines in the runs that draw it (passes/LinePieces.hpp, passes/Lines.cpp's write_lines): a
// segment's instance word holds 14 bits of its run's segment, so within 16,384 segments one run holds the whole line,
// its words as before; past them, pieces end to end, each later one from a point back. Every segment is drawn once,
// by a run's segment its word holds, and each segment's joins are the whole line's: the line stage joins a run's
// segment to the one before it where the segment is over 0, and to the next where segment + 2 is under the run's count.
// A park's edge's dashes lie on the ground (G2, passes::ground_dash): metres at the zoom's step, near their px at the
// camera's target at every zoom, each step's period twice the one before's; about a step's threshold the two patterns
// dissolve one into the other (passes::dash_twice), a pure function of the zoom.
#include "base/pymath/PyMath.hpp"
#include "passes/Ground.hpp"
#include "passes/LinePieces.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <vector>

using atlas::passes::line_pieces;
using atlas::passes::LinePiece;
using atlas::passes::next_line_piece;
using atlas::passes::run_segments_most;
namespace pm = atlas::pymath;

TEST_CASE("lines: a polyline within a run's segments is one run, the whole line's") {
    CHECK(line_pieces(0).empty());
    CHECK(line_pieces(1) == std::vector<LinePiece>{{.from = 0, .points = 2, .first = 0, .segments = 1}});
    CHECK(line_pieces(1000) == std::vector<LinePiece>{{.from = 0, .points = 1001, .first = 0, .segments = 1000}});
    CHECK(line_pieces(16'384) == std::vector<LinePiece>{{.from = 0, .points = 16'385, .first = 0, .segments = 16'384}});
}

TEST_CASE("lines: a polyline past a run's segments is drawn in pieces, each after the first from a point back") {
    // one segment more: the first piece takes the point after its last segment's end, the second the point before
    // its one segment's start
    CHECK(line_pieces(16'385) == std::vector<LinePiece>{{.from = 0, .points = 16'386, .first = 0, .segments = 16'384},
                                                        {.from = 16'383, .points = 3, .first = 1, .segments = 1}});
    // a park's edge of 20,001 points
    CHECK(line_pieces(20'000) ==
          std::vector<LinePiece>{{.from = 0, .points = 16'386, .first = 0, .segments = 16'384},
                                 {.from = 16'383, .points = 3618, .first = 1, .segments = 3616}});
    // a later piece holds a segment fewer, its run's segment 0 the join's point alone
    CHECK(line_pieces(32'767).size() == 2);
    CHECK(line_pieces(32'767).back() == LinePiece{.from = 16'383, .points = 16'385, .first = 1, .segments = 16'383});
    CHECK(line_pieces(32'768).size() == 3);
    CHECK(line_pieces(32'768).back() == LinePiece{.from = 32'766, .points = 3, .first = 1, .segments = 1});
    // runs of 97, as a test cuts a line: ten cuts in 1,000 segments
    CHECK(line_pieces(1000, 97).size() == 11);
    CHECK(next_line_piece(line_pieces(1000, 97).back(), 1000, 97) == LinePiece{});
}

TEST_CASE("lines: every segment of a polyline in pieces is drawn once, within its word, with the whole line's joins") {
    for (const std::uint32_t most : {2U, 3U, 7U, 97U, 1000U, run_segments_most}) {
        for (const std::uint32_t n :
             {1U,   2U,   3U,   4U,    5U,    6U,      7U,      8U,      13U,     96U,     97U,     98U,
              193U, 194U, 999U, 1000U, 1001U, 16'383U, 16'384U, 16'385U, 20'000U, 32'767U, 32'768U, 50'000U}) {
            CAPTURE(most);
            CAPTURE(n);
            const std::vector<LinePiece> pieces = line_pieces(n, most);
            REQUIRE(!pieces.empty());
            CHECK(pieces.size() == (n <= most ? 1 : 1 + (((n - most) + (most - 2)) / (most - 1))));
            std::uint32_t next = 0; // the polyline's segment the next piece starts at
            bool in_order = true;
            bool in_word = true;
            bool joins = true;
            for (const LinePiece& p : pieces) {
                // end to end, each later one from a point back; its own segments within the most a run draws (and an
                // instance word's 14 bits), its points within the polyline's
                in_order = in_order && p.segments > 0 && p.from + p.first == next && p.first == (next == 0 ? 0U : 1U);
                in_word = in_word && p.first + p.segments <= most && p.first + p.segments - 1 <= 0x3FFFU &&
                          p.from + p.points <= n + 1;
                for (std::uint32_t k = p.first; k < p.first + p.segments; ++k) {
                    const std::uint32_t s = p.from + k; // the polyline's segment its run's k is
                    // its points in the run, and its neighbours where the whole line has them
                    joins = joins && k + 1 < p.points && (k > 0) == (s > 0) && (k + 2 < p.points) == (s + 2 < n + 1);
                }
                next += p.segments;
            }
            CHECK(in_order);
            CHECK(in_word);
            CHECK(joins);
            CHECK(next == n);
        }
    }
}

TEST_CASE("lines: a park's edge's dashes on the ground keep near their px at the target, stepped by powers of two") {
    const std::array<double, 2> park{7.0, 5.0}; // the style's park_edges: 7 CSS px on, 5 off
    std::array<double, 2> before{};
    // the metres a CSS px takes at the target from 2 cm (a camera some 20 m off) to 160 m (the world's reach), 1.05
    // times the one before
    double m = 0.02;
    while (m < 160.0) {
        const std::array<double, 2> d = atlas::passes::ground_dash(m, park);
        INFO(std::format("{:.4f} m a px: a dash of {:.4f} m, a period of {:.4f} m", m, d[0], d[1]));
        // the dash between 2^(-7/12) and 2^(5/12) of its 7 px there (1/√2 and √2, but within a twelfth of an octave of
        // a step's threshold the finer step, the doubled pattern dissolving in), the gap 5 of the same px
        CHECK(d[0] / m >= (7.0 * pm::pow(2.0, -7.0 / 12.0)) - 1e-9);
        CHECK(d[0] / m <= (7.0 * pm::pow(2.0, 5.0 / 12.0)) + 1e-9);
        CHECK(d[1] == d[0] * 12.0 / 7.0);
        // the step a power of two, from the step before or twice it
        int e = 0;
        CHECK(std::frexp(d[0] / 7.0, &e) == 0.5);
        if (before[0] > 0) CHECK((d[1] == before[1] || d[1] == 2.0 * before[1]));
        before = d;
        m *= 1.05;
    }
    // at a power of two the step is it: 7 and 12 of them
    CHECK(atlas::passes::ground_dash(0.25, park) == std::array<double, 2>{1.75, 3.0});
    CHECK(atlas::passes::ground_dash(4.0, park) == std::array<double, 2>{28.0, 48.0});
}

TEST_CASE("lines: about a step's threshold the doubled dashes come in from 0 to 1 without a jump, alone past a band") {
    const std::array<double, 2> park{7.0, 5.0};
    // about the threshold between the steps 0.25 and 0.5 (a CSS px 2^-1.5 m, 0.354 m), a 240th of an octave at a time
    // from a fifth of an octave below it to a fifth above: the share drawn of the pattern of 0.5 (dashes of 3.5 m in
    // 6), ground_dash's own where it takes that step, else dash_twice's beside the pattern of 0.25. It ran from 0 to 1
    // at the threshold alone, every dash flipping at once where the zoom rested or trembled there
    double before = 0;
    for (int i = -48; i <= 48; ++i) {
        const double u = static_cast<double>(i) / 240.0; // octaves from the threshold
        const double m = pm::pow(2.0, -1.5 + u);
        const std::array<double, 2> d = atlas::passes::ground_dash(m, park);
        const double twice = atlas::passes::dash_twice(m);
        INFO(std::format("{:.5f} m a px ({:+.4f} octave): a dash of {} m in {}, the doubled pattern's share {:.4f}", m,
                         u, d[0], d[1], twice));
        REQUIRE((d == std::array<double, 2>{1.75, 3.0} || d == std::array<double, 2>{3.5, 6.0}));
        CHECK(twice >= 0.0);
        CHECK(twice < 1.0);
        if (d[1] == 6.0) CHECK(twice == 0.0);
        const double share = d[1] == 6.0 ? 1.0 : twice;
        if (i < -20) CHECK(share == 0.0);
        if (i > 20) CHECK(share == 1.0);
        if (i > -20 && i < 20) {
            CHECK(share > 0.0);
            CHECK(share < 1.0);
        }
        if (i == 0) CHECK(share == doctest::Approx(0.5));
        // no jump, and never back
        if (i > -48) {
            CHECK(share - before <= (6.0 / 240.0) + 1e-9);
            CHECK(share >= before - 1e-12);
        }
        before = share;
    }
}
