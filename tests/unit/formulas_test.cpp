#include "core/formulas.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <random>

using namespace mj;

namespace {

Vec4 point(double z_re, double z_im, double c_re, double c_im) {
    return {z_re, z_im, c_re, c_im};
}

} // namespace

TEST_CASE("known orbits") {
    CHECK_FALSE(escape_complex_pair(point(0, 0, 0, 0), 1000, 256).escaped);
    // c = -2: 0, -2, 2, 2, ... stays on the boundary of M.
    CHECK_FALSE(escape_complex_pair(point(0, 0, -2, 0), 1000, 256).escaped);
    // c = 1: 0, 1, 2, 5, 26, 677; 677 > 256 after 5 steps.
    const Escape one = escape_complex_pair(point(0, 0, 1, 0), 1000, 256);
    CHECK(one.escaped);
    CHECK(one.iterations == 5);
    CHECK(one.r2 == 677.0 * 677.0);
    // Starting outside the bailout: no steps.
    CHECK(escape_complex_pair(point(300, 0, 0, 0), 1000, 256).iterations == 0);
    CHECK(escape_complex_pair(point(0, 0, 0.2, 0), 50, 256).iterations == 50); // inside M
}

TEST_CASE("symmetries of the (z0, c) set hold exactly") {
    std::mt19937_64 rng(7);
    std::uniform_real_distribution<double> d(-2.0, 2.0);
    for (int i = 0; i < 2000; ++i) {
        const double a = d(rng), b = d(rng), cr = d(rng), ci = d(rng);
        const Escape e = escape_complex_pair(point(a, b, cr, ci), 200, 256);
        // z0 and -z0 have the same orbit after one step.
        const Escape negated = escape_complex_pair(point(-a, -b, cr, ci), 200, 256);
        CHECK(negated.iterations == e.iterations);
        // Complex conjugation commutes with z^2 + c.
        const Escape conjugated = escape_complex_pair(point(a, -b, cr, -ci), 200, 256);
        CHECK(conjugated.iterations == e.iterations);
        CHECK(conjugated.r2 == e.r2);
    }
}

TEST_CASE("the diagonal z0 = c is the Mandelbrot set one step later") {
    // M's orbit is 0, c, c^2 + c, ...; on the diagonal it starts at c.
    std::mt19937_64 rng(11);
    std::uniform_real_distribution<double> d(-2.0, 1.0);
    for (int i = 0; i < 2000; ++i) {
        const double cr = d(rng), ci = d(rng) + 0.5;
        const Escape m = escape_complex_pair(point(0, 0, cr, ci), 300, 256);
        const Escape diagonal = escape_complex_pair(point(cr, ci, cr, ci), 300, 256);
        CHECK(diagonal.escaped == m.escaped);
        if (m.escaped && m.iterations > 0) {
            CHECK(diagonal.iterations == m.iterations - 1);
            CHECK(diagonal.r2 == m.r2);
        }
    }
}

TEST_CASE("smooth escape count is nearly continuous across iteration bands") {
    // On the real axis from c = 2 to c = 0.5 the integer count jumps several times; with a
    // large bailout the smooth value should not. (Nearer to 1/4 the count grows like
    // pi / sqrt(c - 1/4), so steps there measure slope, not continuity.)
    double previous = 0.0;
    double largest_jump = 0.0;
    int bands = 0, last_iterations = -1;
    for (int i = 0; i <= 2000; ++i) {
        const double c = 2.0 - 1.5 * i / 2000.0;
        const Escape e = escape_complex_pair(point(0, 0, c, 0.0), 1000, 1e6);
        REQUIRE(e.escaped);
        if (e.iterations != last_iterations) ++bands, last_iterations = e.iterations;
        if (i > 0) largest_jump = std::max(largest_jump, std::abs(e.smooth() - previous));
        previous = e.smooth();
    }
    CHECK(bands >= 3);
    CHECK(largest_jump < 0.02);
}

TEST_CASE("pixel centres map like the shader") {
    Frame frame;
    frame.origin = {0, 0, 0, 0};
    frame.axes = identity4();
    frame.scale = 1.0;
    // 4x2 image: pixel (0, 0) is top left; v = 1 at the top edge, u spans [-2, 2].
    const Vec4 top_left = pixel_point(frame, 4, 2, 0, 0);
    CHECK(top_left[0] == doctest::Approx(-1.5));
    CHECK(top_left[1] == doctest::Approx(0.5));
    const Vec4 bottom_right = pixel_point(frame, 4, 2, 3, 1);
    CHECK(bottom_right[0] == doctest::Approx(1.5));
    CHECK(bottom_right[1] == doctest::Approx(-0.5));
}
