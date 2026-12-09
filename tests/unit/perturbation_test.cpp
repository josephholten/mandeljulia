#include "core/perturbation.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace mj;

namespace {

Decimal dec(std::string_view text) {
    auto d = Decimal::parse(text);
    REQUIRE_MESSAGE(d, text);
    return *d;
}

// The 2D views the tests zoom into; all deep, all with Z0 != 0 except the c-plane ones.
ViewState seahorse(double scale) { // c-plane, near a point famous from deep zoom videos
    ViewState s;
    s.frame.origin = {dec("0"), dec("0"), dec("-0.743643887037158704752191506114774"),
                      dec("0.131825904205311970493132056385139")};
    s.frame.scale = scale;
    s.max_iterations = 20000;
    return s;
}

ViewState misiurewicz_i(double scale) { // c-plane at c = i, preperiodic: 0, i, -1+i, -i, -1+i
    ViewState s;
    s.frame.origin = {dec("0"), dec("0"), dec("1e-60"), dec("1")};
    s.frame.scale = scale;
    s.max_iterations = 2000;
    return s;
}

ViewState rabbit_alpha(double scale) { // Julia plane of the rabbit at its alpha fixed point
    ViewState s;
    s.frame.origin = {dec("-0.2765819494559259200108923723127381391741040544095296183861895"),
                      dec("0.4796660548973277933130797237168852779589319918917902843232389"),
                      dec("-0.123"), dec("0.745")};
    s.frame.axes = identity4();
    s.frame.scale = scale;
    s.max_iterations = 2000;
    return s;
}

ViewState tilted_i(double scale) { // through (z0, c) = (i, i), 30 degrees off the c-plane
    ViewState s = misiurewicz_i(scale);
    s.frame.origin[0] = dec("3e-61");
    s.frame.origin[1] = dec("1");
    s.frame.axes = rotate_local(rotate_local(s.frame.axes, 0, 2, 0.5236), 1, 3, 0.5236);
    return s;
}

struct Agreement {
    int pixels = 0, escaped = 0, status_differs = 0, steps_differ = 0;
    double worst_smooth = 0.0;
};

// Perturbation against direct iteration in high precision, on a grid over the view.
Agreement compare_with_exact(const ViewState& s, int columns, int rows) {
    const ReferenceOrbit ref = compute_reference(s);
    REQUIRE_FALSE(ref.cancelled);
    Agreement a;
    for (int y = 0; y < rows; ++y)
        for (int x = 0; x < columns; ++x) {
            const double u = (2.0 * (x + 0.5) - columns) / rows,
                         v = (rows - 2.0 * (y + 0.5)) / rows;
            const Vec4 d =
                (s.frame.scale * u) * s.frame.axes[0] + (s.frame.scale * v) * s.frame.axes[1];
            const Escape perturbed = escape_perturbed(ref, d, s.max_iterations, s.bailout);
            const Escape exact =
                escape_exact(add(s.frame.origin, d, origin_places(s.frame.scale) + 10),
                             reference_bits(s.frame.scale) + 16, s.max_iterations, s.bailout);
            ++a.pixels;
            a.escaped += exact.escaped;
            if (perturbed.escaped != exact.escaped)
                ++a.status_differs;
            else if (perturbed.iterations != exact.iterations)
                ++a.steps_differ;
            else if (exact.escaped)
                a.worst_smooth =
                    std::max(a.worst_smooth, std::abs(perturbed.smooth() - exact.smooth()));
        }
    MESSAGE(ref.arithmetic << ", orbit " << ref.primary_length << " + " << ref.critical_length
                           << ": " << a.escaped << "/" << a.pixels << " escaped, status differs "
                           << a.status_differs << ", steps differ " << a.steps_differ
                           << ", worst smooth difference " << a.worst_smooth);
    return a;
}

void check_agreement(const Agreement& a) {
    CHECK(a.escaped > 0);
    CHECK(a.status_differs == 0);
    CHECK(a.steps_differ <= a.pixels / 50);
    CHECK(a.worst_smooth < 1e-3); // ~1e-4 after 10^4 chaotic steps with double deltas
}

} // namespace

TEST_CASE("perturbation: the reference orbit and when it is used") {
    ViewState s = rabbit_alpha(1e-20);
    CHECK(use_perturbation(s));
    s.precision = Precision::float32;
    CHECK_FALSE(use_perturbation(s));
    s.precision = Precision::automatic;
    s.frame.scale = 0.01;
    CHECK_FALSE(use_perturbation(s));
    s.precision = Precision::perturbation;
    CHECK(use_perturbation(s));
    s.slice_dim = 3;
    CHECK_FALSE(use_perturbation(s));

    const ReferenceOrbit julia = compute_reference(rabbit_alpha(1e-20));
    CHECK(julia.arithmetic == "double-double");
    CHECK(julia.critical_offset == julia.primary_length); // Z0 != 0: W is separate
    CHECK(julia.orbit[2 * julia.critical_offset] == 0.0);
    CHECK(julia.orbit[2 * julia.critical_offset + 2] == -0.123); // W_1 = C
    const ReferenceOrbit mandelbrot = compute_reference(seahorse(1e-20));
    CHECK(mandelbrot.critical_offset == 0); // Z0 = 0: one orbit
    CHECK(mandelbrot.critical_length == mandelbrot.primary_length);
}

TEST_CASE("perturbation: how well a reference fits a view") {
    ViewState s = seahorse(1e-15);
    const ReferenceOrbit ref = compute_reference(s);
    CHECK(reference_fit(ref, s) == ReferenceFit::exact);
    s.frame.move((3.0 * s.frame.scale) * s.frame.axes[0]);
    CHECK(reference_fit(ref, s) == ReferenceFit::exact);
    s.frame.move((30.0 * s.frame.scale) * s.frame.axes[0]);
    CHECK(reference_fit(ref, s) == ReferenceFit::usable);
    s.frame.move((3000.0 * s.frame.scale) * s.frame.axes[0]);
    CHECK(reference_fit(ref, s) == ReferenceFit::none);
    s = seahorse(1e-15);
    s.max_iterations *= 2;
    CHECK(reference_fit(ref, s) == ReferenceFit::usable); // correct, only slower

    if (have_mpfr()) {
        s = seahorse(1e-40);
        const ReferenceOrbit deep = compute_reference(s);
        CHECK(deep.arithmetic.starts_with("MPFR"));
        s.frame.scale *= 1.0 / 65536; // within the headroom
        CHECK(reference_fit(deep, s) == ReferenceFit::exact);
        s.frame.scale *= 1.0 / 64;
        CHECK(reference_fit(deep, s) == ReferenceFit::usable);
        s.frame.scale *= 1.0 / 1024;
        CHECK(reference_fit(deep, s) == ReferenceFit::none);
    } else {
        CHECK(too_deep_for_build(seahorse(1e-40)));
        CHECK_FALSE(too_deep_for_build(seahorse(1e-20)));
    }
}

TEST_CASE("perturbation agrees with the double oracle at shallow zoom") {
    ViewState s;
    s.frame.origin = {dec("0"), dec("0"), dec("-0.7463"), dec("0.1102")};
    s.frame.scale = 0.005;
    s.max_iterations = 2000;
    const ReferenceOrbit ref = compute_reference(s);
    // The direct double iteration is the less precise of the two here (absolute coordinates),
    // so they agree up to chaos near the boundary.
    int differ = 0, smooth_differs = 0, pixels = 0;
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 32; ++x, ++pixels) {
            const Vec4 p = pixel_point(s.frame, 32, 20, x, y);
            const Escape direct = escape_complex_pair(p, s.max_iterations, s.bailout);
            const Escape perturbed = escape_perturbed(ref, difference(to_point4(p), s.frame.origin),
                                                      s.max_iterations, s.bailout);
            differ += direct.iterations != perturbed.iterations;
            if (direct.iterations == perturbed.iterations && direct.escaped)
                smooth_differs += std::abs(perturbed.smooth() - direct.smooth()) > 1e-3;
        }
    CHECK(differ <= pixels / 100);
    CHECK(smooth_differs <= pixels / 50);
}

// The c-plane is Zhuoran's case; the Julia and tilted planes need the critical orbit W.
TEST_CASE("perturbation agrees with exact iteration at 1e-20") {
    check_agreement(compare_with_exact(seahorse(1e-20), 8, 5));
    check_agreement(compare_with_exact(misiurewicz_i(1e-20), 24, 15));
    check_agreement(compare_with_exact(rabbit_alpha(1e-20), 24, 15));
    check_agreement(compare_with_exact(tilted_i(1e-20), 24, 15));
}

TEST_CASE("perturbation agrees with exact iteration at 1e-50 (MPFR)") {
    if (!have_mpfr()) {
        MESSAGE("built without MPFR: skipped");
        return;
    }
    check_agreement(compare_with_exact(misiurewicz_i(1e-50), 24, 15));
    check_agreement(compare_with_exact(rabbit_alpha(1e-50), 24, 15));
    check_agreement(compare_with_exact(tilted_i(1e-50), 24, 15));
}
