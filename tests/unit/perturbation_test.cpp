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

// Perturbation (with BLA if asked) against direct iteration in high precision, on a grid over
// the view.
Agreement compare_with_exact(const ViewState& s, int columns, int rows, bool with_bla = false) {
    const ReferenceOrbit ref = compute_reference(s);
    REQUIRE_FALSE(ref.cancelled);
    const BlaTable bla = build_bla(ref, max_dc(ref, s, columns, rows));
    Agreement a;
    for (int y = 0; y < rows; ++y)
        for (int x = 0; x < columns; ++x) {
            const double u = (2.0 * (x + 0.5) - columns) / rows,
                         v = (rows - 2.0 * (y + 0.5)) / rows;
            const Vec4 d =
                (s.frame.scale * u) * s.frame.axes[0] + (s.frame.scale * v) * s.frame.axes[1];
            const Escape perturbed =
                escape_perturbed(ref, d, s.max_iterations, s.bailout, with_bla ? &bla : nullptr);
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
    MESSAGE(std::string(with_bla ? "BLA, " : "")
            << ref.arithmetic << ", orbit " << ref.primary_length << " + " << ref.critical_length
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

// BLA approximates each step to a relative 2^-24 (the GPU's fp32 rounding, which it is built
// for), not to double's 2^-53: after 10^4 chaotic steps next to a minibrot that moves a few
// iteration bands, as fp32 does on the GPU. The shape must not change.
void check_bla_agreement(const Agreement& a, double smooth_tolerance) {
    CHECK(a.escaped > 0);
    CHECK(a.status_differs == 0);
    CHECK(a.steps_differ <= a.pixels / 6);
    CHECK(a.worst_smooth < smooth_tolerance);
}

} // namespace

TEST_CASE("perturbation: the path of a 2D slice by scale") {
    ViewState s = seahorse(1.0);
    auto path = [&](double scale, bool have_double_float = true) {
        s.frame.scale = scale;
        return slice_path(s, have_double_float);
    };
    // fp32 while a 1080-line pixel spans many fp32 ulps, pairs of floats while it spans as
    // many of theirs (~2^20 times finer), perturbation below.
    CHECK(k_perturbation_scale == 1e-3);
    CHECK(k_double_float_scale == 1e-9);
    CHECK(k_double_float_scale >= k_perturbation_scale * 0x1p-24); // a decade or more of margin
    CHECK(path(1.25) == SlicePath::float32);
    CHECK(path(1e-3) == SlicePath::float32);
    CHECK(path(0.999e-3) == SlicePath::double_float);
    CHECK(path(1e-6) == SlicePath::double_float);
    CHECK(path(1e-9) == SlicePath::double_float);
    CHECK(path(0.999e-9) == SlicePath::perturbation);
    CHECK(path(1e-100) == SlicePath::perturbation);
    // Without pairs of floats (WebGL), perturbation takes over at 1e-3, as before.
    CHECK(path(1e-3, false) == SlicePath::float32);
    CHECK(path(0.999e-3, false) == SlicePath::perturbation);
    CHECK(path(1e-9, false) == SlicePath::perturbation);
    // Only perturbation needs a reference orbit.
    s.frame.scale = 1e-6;
    CHECK(use_perturbation(s) == !k_have_double_float);
    s.frame.scale = 1e-10;
    CHECK(use_perturbation(s));

    // Forced paths.
    s.precision = Precision::float32;
    CHECK(path(1e-20) == SlicePath::float32);
    s.precision = Precision::double_float;
    CHECK(path(1.0) == SlicePath::double_float);
    CHECK(path(1e-20) == SlicePath::double_float);
    CHECK(path(1e-20, false) == SlicePath::perturbation);
    s.precision = Precision::perturbation;
    CHECK(path(1.0) == SlicePath::perturbation);
    // Only the 2D slice of z^2 + c has the deep paths.
    s.precision = Precision::automatic;
    s.slice_dim = 3;
    CHECK(path(1e-6) == SlicePath::float32);
    CHECK(path(1e-20) == SlicePath::float32);
    s.slice_dim = 2;
    s.formula = Formula::surface;
    CHECK(path(1e-6) == SlicePath::float32);
    // The other formulas keep fp32 and its zoom limit, also when a deep path is asked for.
    s.formula = Formula::complex_pair;
    s.power = 3;
    CHECK(path(1e-6) == SlicePath::float32);
    s.power = 2;
    for (const Formula formula : {Formula::burning_ship, Formula::tricorn,
                                  Formula::quaternion_mandelbrot, Formula::bicomplex_julia}) {
        s.formula = formula;
        s.precision = Precision::automatic;
        CHECK(path(1e-6) == SlicePath::float32);
        s.precision = Precision::double_float;
        CHECK(path(1e-6) == SlicePath::float32);
    }
}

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

// BLA skips iterations where the deltas are linear; the result must not change beyond the
// approximation's ~2^-24 per step.
TEST_CASE("perturbation with BLA agrees with exact iteration") {
    check_bla_agreement(compare_with_exact(seahorse(1e-20), 8, 5, true), 0.05); // 2 10^4 steps
    check_bla_agreement(compare_with_exact(misiurewicz_i(1e-20), 24, 15, true), 1e-3);
    check_bla_agreement(compare_with_exact(rabbit_alpha(1e-20), 24, 15, true), 5e-3);
    check_bla_agreement(compare_with_exact(tilted_i(1e-20), 24, 15, true), 1e-3);
    if (!have_mpfr()) return;
    check_bla_agreement(compare_with_exact(misiurewicz_i(1e-50), 24, 15, true), 1e-3);
    check_bla_agreement(compare_with_exact(rabbit_alpha(1e-50), 24, 15, true), 5e-3);
    check_bla_agreement(compare_with_exact(tilted_i(1e-50), 24, 15, true), 5e-3);
}

TEST_CASE("BLA: the table's layout") {
    const ViewState s = seahorse(1e-20);
    const ReferenceOrbit ref = compute_reference(s);
    const BlaTable bla = build_bla(ref, max_dc(ref, s, 16, 10));
    CHECK(bla.steps[0] == ref.primary_length - 2);
    CHECK(bla.steps[1] == bla.steps[0]); // Z0 = 0: one orbit, one tree
    int entries = 0;
    for (int level = k_bla_min_level; (bla.steps[0] >> level) > 0; ++level)
        entries += bla.steps[0] >> level;
    CHECK(bla.entries() == entries);
    // A one-level-up step from m = 1 spans 2^k_bla_min_level iterations and is valid for the
    // view's deltas at this depth.
    CHECK(bla.texels[0] > std::log2(s.frame.scale) + 1.0f);

    const ReferenceOrbit julia = compute_reference(rabbit_alpha(1e-20));
    const BlaTable julia_bla = build_bla(julia, 0.0); // Julia plane: dc = 0
    CHECK(julia_bla.first_entry[1] > 0);
    CHECK(julia_bla.steps[1] == julia.critical_length - 2);
}
