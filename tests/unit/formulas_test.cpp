#include "core/formulas.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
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

namespace {

double orbit_modulus(const Vec4& p, int steps) {
    double x = p[0], y = p[1];
    for (int i = 0; i < steps; ++i) {
        const double next_x = x * x - y * y + p[2];
        y = 2.0 * x * y + p[3];
        x = next_x;
    }
    return std::hypot(x, y);
}

// The startup view of Jan's app: eye (0, 0, -3, 0) looking along +z (Re c), right x, up y.
ViewState jan_startup_view() {
    ViewState state;
    state.slice_dim = 3;
    state.frame.origin = {0, 0, 0, 0};
    state.frame.axes = identity4();
    state.frame.scale = 3.0 * std::tan(std::numbers::pi / 6.0);
    return state;
}

} // namespace

TEST_CASE("gradient of |z_n| matches finite differences") {
    std::mt19937_64 rng(3);
    std::uniform_real_distribution<double> d(-0.6, 0.6);
    for (int i = 0; i < 200; ++i) {
        const Vec4 p{d(rng), d(rng), d(rng) - 0.3, d(rng)};
        const int steps = 6;
        const Orbit orbit = orbit_with_derivatives(p, steps, 1e300);
        REQUIRE(orbit.escape < 0);
        const Vec4 analytic = orbit.gradient_direction();
        Vec4 numeric{};
        const double h = 1e-6;
        for (int k = 0; k < 4; ++k) {
            Vec4 plus = p, minus = p;
            plus[k] += h;
            minus[k] -= h;
            numeric[k] = (orbit_modulus(plus, steps) - orbit_modulus(minus, steps)) / (2 * h);
        }
        const double length = std::sqrt(dot(numeric, numeric));
        if (length < 1e-6) continue;
        for (int k = 0; k < 4; ++k)
            CHECK(analytic[k] == doctest::Approx(numeric[k] / length).epsilon(1e-4));
    }
}

TEST_CASE("distance estimate behaves like a distance") {
    // Outside M on the real c axis (z0 = 0): M ends at c = 1/4.
    double previous = 1e9;
    for (double c = 2.0; c > 0.26; c -= 0.05) {
        const Orbit orbit = orbit_with_derivatives({0, 0, c, 0}, 10000, 1e10);
        REQUIRE(orbit.escape >= 0);
        const double estimate = orbit.distance();
        CHECK(estimate > 0.0);
        CHECK(estimate < 2.0 * (c - 0.25)); // (0, 0, 1/4, 0) lies in the set
        CHECK(estimate < previous);         // shrinks towards the set
        previous = estimate;
    }
    CHECK(orbit_with_derivatives({0, 0, 0, 0}, 100, 4.0).distance() == 0.0); // inside
}

TEST_CASE("Jan's startup view: the central ray hits the set, every march flag agrees") {
    ViewState state = jan_startup_view();
    const Ray centre = camera_ray(state, 101, 101, 50, 50);
    CHECK(centre.origin[2] == doctest::Approx(-3.0));
    CHECK(centre.direction[2] == doctest::Approx(1.0));

    const RayHit jan = march(state, centre);
    REQUIRE(jan.hit);
    CHECK(jan.t > 0.5);
    CHECK(jan.t < 3.0);
    CHECK(escape_step(jan.point, state.max_iterations, 4.0) < 0); // Jan's hit is inside
    CHECK(std::sqrt(dot(jan.normal, jan.normal)) == doctest::Approx(1.0));

    state.raymarch.refine = HitRefine::bisect;
    const RayHit bisected = march(state, centre);
    REQUIRE(bisected.hit);
    CHECK(bisected.t <= jan.t);
    CHECK(bisected.t > jan.t - 1.0 / 75.0); // within the last escape-count step

    state.raymarch.refine = HitRefine::none;
    state.raymarch.march = MarchStep::distance;
    const RayHit distance = march(state, centre);
    REQUIRE(distance.hit);
    CHECK(distance.t == doctest::Approx(jan.t).epsilon(0.02));
    CHECK(distance.steps < jan.steps);
}

TEST_CASE("rays that miss the bounding sphere miss") {
    ViewState state = jan_startup_view();
    state.frame.origin = {5, 5, 0, 0};
    CHECK_FALSE(march(state, camera_ray(state, 11, 11, 5, 5)).hit);
}

TEST_CASE("autofocus: the depth of what the centre of the view shows") {
    ViewState state = jan_startup_view();
    // An odd height has a centre pixel, and its ray is the centre ray.
    const Ray centre_ray = camera_ray(state, 101, 101, 50, 50);
    const RayHit centre = march(state, centre_ray);
    REQUIRE(centre.hit);
    CHECK(focus_distance_at(state, 101, 101, {}) == centre.t);

    // Isometric: the centre ray looks at frame.origin along (1, 1, 1, 1) / 2 in view axes;
    // the focus is the depth along the view axis.
    ViewState iso = state;
    iso.lens.projection = Projection::isometric;
    const Vec4 forward{0.5, 0.5, 0.5, 0.5};
    const double eye_distance = 3.0;
    const RayHit iso_hit =
        march(iso, Ray{(-eye_distance) * forward, forward, centre_ray.pixel_angle});
    REQUIRE(iso_hit.hit);
    CHECK(focus_distance_at(iso, 101, 101, {}) == doctest::Approx(0.5 * iso_hit.t));

    // Section mode through frame.origin, which lies in the set: the cut face is in focus.
    ViewState section = state;
    section.divider.enabled = section.divider.follow_camera = true;
    place_section(section);
    REQUIRE(centre.t < eye_distance - 0.1);
    CHECK(focus_distance_at(section, 101, 101, {}) == doctest::Approx(eye_distance).epsilon(1e-3));

    // Looking down -y from y = 3 at the disk |z0| <= 1 of c = 0: the floor where it lies
    // above the set.
    ViewState down = state;
    down.frame.axes = {Vec4{1, 0, 0, 0}, Vec4{0, 0, 1, 0}, Vec4{0, -1, 0, 0}, Vec4{0, 0, 0, 1}};
    down.floor.enabled = true;
    down.floor.height = -1.5;
    const auto set = focus_distance_at(down, 101, 101, {});
    REQUIRE(set);
    CHECK(*set == doctest::Approx(2.0).epsilon(0.01));
    down.floor.height = 1.5;
    CHECK(focus_distance_at(down, 101, 101, {}) == doctest::Approx(1.5));

    // Nothing at the centre, and 2D views.
    ViewState away = state;
    away.frame.origin = {5, 5, 0, 0};
    CHECK_FALSE(focus_distance_at(away, 101, 101, {}));
    state.slice_dim = 2;
    CHECK_FALSE(focus_distance_at(state, 101, 101, {}));
}

TEST_CASE("autofocus: off-centre points are the march of their pixel") {
    ViewState state = jan_startup_view();
    state.frame.axes = rotate_local(rotate_local(state.frame.axes, 0, 2, 0.4), 1, 2, -0.3);
    constexpr int width = 151, height = 101; // the aspect ratio scales x
    int hits = 0;
    for (int y = 4; y < height; y += 12)
        for (int x = 4; x < width; x += 12) {
            CAPTURE(x);
            CAPTURE(y);
            const Ray ray = camera_ray(state, width, height, x, y);
            const RayHit hit = march(state, ray);
            const ScreenPoint point{(x + 0.5) / width, 1.0 - (y + 0.5) / height}; // y up
            const auto focus = focus_distance_at(state, width, height, point);
            REQUIRE(focus.has_value() == hit.hit);
            if (!hit.hit) continue;
            CHECK(*focus ==
                  doctest::Approx(hit.t * dot(ray.direction, state.frame.axes[2])).epsilon(1e-9));
            ++hits;
        }
    CHECK(hits > 10);

    // Orthographic, with pincushion distortion: the ray starts in the image plane at the
    // distorted screen point and runs along the view axis.
    ViewState ortho = jan_startup_view();
    ortho.lens.projection = Projection::orthographic;
    ortho.lens.distortion = -0.5;
    const ScreenPoint point{0.4, 0.62};
    const double sx = (2.0 * point.x - 1.0) * 2.0, sy = 2.0 * point.y - 1.0; // 2:1
    const double k = 1.0 - 0.5 * (sx * sx + sy * sy) * 0.18;
    const Ray ray{Vec4{ortho.frame.scale * k * sx, ortho.frame.scale * k * sy, -3.0, 0.0},
                  Vec4{0, 0, 1, 0}, camera_ray(ortho, 202, 101, 0, 0).pixel_angle};
    const RayHit hit = march(ortho, ray);
    REQUIRE(hit.hit);
    CHECK(focus_distance_at(ortho, 202, 101, point) == doctest::Approx(hit.t));
}

TEST_CASE("autofocus lock: focus_distance follows the focus point, a miss keeps it") {
    ViewState state = jan_startup_view();
    state.lens.focus_point = {0.45, 0.55};
    const double manual = state.lens.focus_distance;
    CHECK_FALSE(apply_autofocus(state, 160, 100)); // off
    state.lens.autofocus = true;
    CHECK_FALSE(apply_autofocus(state, 160, 100)); // without depth of field: nothing to focus
    CHECK(state.lens.focus_distance == manual);

    state.lens.depth_of_field = true;
    const auto expected = focus_distance_at(state, 160, 100, state.lens.focus_point);
    REQUIRE(expected);
    REQUIRE(*expected != manual);
    CHECK(apply_autofocus(state, 160, 100));
    CHECK(state.lens.focus_distance == *expected);
    CHECK_FALSE(apply_autofocus(state, 160, 100)); // unchanged: untouched

    state.frame.origin = {5, 5, 0, 0}; // nothing there
    CHECK_FALSE(apply_autofocus(state, 160, 100));
    CHECK(state.lens.focus_distance == *expected);
}

TEST_CASE("shadow rays: blocked by the set, free outside it") {
    for (MarchStep step : {MarchStep::escape_count, MarchStep::distance}) {
        CAPTURE(static_cast<int>(step));
        ViewState state;
        state.raymarch.march = step;
        const Vec4 x_axis{1, 0, 0, 0};
        // c = 0: the slice z0 in the unit disk is inside. A ray across it is shadowed.
        state.light.position = {0.5, 0, 0, 0};
        CHECK(shadow_visibility(state, {-1.5, 0, 0, 0}, x_axis) == 0.2);
        // Beyond |z0| = 2 everything escapes at once.
        state.light.position = {2.5, 0, 0, 0};
        CHECK(shadow_visibility(state, {2.1, 0, 0, 0}, x_axis) == 1.0);
        // A light at the point itself is visible.
        CHECK(shadow_visibility(state, state.light.position, x_axis) == 1.0);
    }
}

// --- Jan's quaternions (Formula4 with Algebra::quaternion) -------------------------------

namespace {

Formula4 quaternion_formula(bool julia, const Vec4& fixed) {
    return {Algebra::quaternion, julia, fixed};
}

Vec4 orbit4_point(const Formula4& f, const Vec4& p, int steps) {
    Vec4 z = f.start(p);
    for (int i = 0; i < steps; ++i) z = f.f(z) + f.parameter(p);
    return z;
}

} // namespace

TEST_CASE("quaternion squares by hand") {
    // (x, y, z, w) = w + x i + y j + z k.
    CHECK(quaternion_square({1, 0, 0, 0}) == Vec4{0, 0, 0, -1}); // i^2 = -1
    CHECK(quaternion_square({0, 0, 1, 0}) == Vec4{0, 0, 0, -1}); // k^2 = -1
    // (4 + i + 2j + 3k)^2 = 16 - 14 + 2 * 4 (i + 2j + 3k).
    CHECK(quaternion_square({1, 2, 3, 4}) == Vec4{8, 16, 24, 2});
    // The derivative is the symmetric product q d + d q: along d = q it is 2 q^2.
    const Vec4 q{0.3, -0.2, 0.5, 0.7};
    const Vec4 along_q = quaternion_square_derivative(q, q);
    const Vec4 square = quaternion_square(q);
    for (int k = 0; k < 4; ++k) CHECK(along_q[k] == doctest::Approx(2.0 * square[k]));
    // i j + j i = 0: at q = i the derivative along j vanishes.
    CHECK(quaternion_square_derivative({1, 0, 0, 0}, {0, 1, 0, 0}) == Vec4{0, 0, 0, 0});
}

TEST_CASE("quaternion orbits by hand") {
    // Mandelbrot, c = 1 (real): 0, 1, 2, 5, 26, 677 as for complex numbers.
    const Formula4 mandelbrot = quaternion_formula(false, {0, 0, 0, 0});
    const Escape one = escape_4d(mandelbrot, {0, 0, 0, 1}, 1000, 256);
    CHECK(one.escaped);
    CHECK(one.iterations == 5);
    CHECK(one.r2 == 677.0 * 677.0);
    CHECK(escape_step(mandelbrot, {0, 0, 0, 1}, 1000, 4.0) == 2);         // |2| is not > 2; |5| is
    CHECK_FALSE(escape_4d(mandelbrot, {0, 0, 0, -1}, 1000, 256).escaped); // -1: period 2
    // Julia, c = 0.5 i, from j: j^2 + 0.5 i = -1 + 0.5 i, (-1 + 0.5 i)^2 + 0.5 i = 0.75 - 0.5 i.
    const Formula4 julia = quaternion_formula(true, {0.5, 0, 0, 0});
    CHECK(orbit4_point(julia, {0, 1, 0, 0}, 1) == Vec4{0.5, 0, 0, -1});
    CHECK(orbit4_point(julia, {0, 1, 0, 0}, 2) == Vec4{-0.5, 0, 0, 0.75});
    // Jan's z0 is used: from z0 = 2 (real) with c = 0: 2, 4, 16, 256, 65536.
    const Formula4 from_two = quaternion_formula(false, {0, 0, 0, 2});
    CHECK(escape_4d(from_two, {0, 0, 0, 0}, 1000, 256).iterations == 4);
}

TEST_CASE("quaternion Mandelbrot set: M rotated about the real axis") {
    // With z0 = 0 the orbit of c = (v, w) stays in the plane of 1 and v, where it is the
    // complex orbit of w + |v| i.
    std::mt19937_64 rng(5);
    std::uniform_real_distribution<double> d(-1.2, 1.2);
    const Formula4 mandelbrot = quaternion_formula(false, {0, 0, 0, 0});
    int differ = 0;
    for (int i = 0; i < 2000; ++i) {
        const Vec4 c{d(rng), d(rng), d(rng), d(rng) - 0.5};
        const double im = std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
        const Escape q = escape_4d(mandelbrot, c, 300, 256);
        const Escape z = escape_complex_pair({0, 0, c[3], im}, 300, 256);
        differ += q.escaped != z.escaped || q.iterations != z.iterations;
        if (q.escaped && z.escaped && q.iterations == z.iterations)
            CHECK(q.r2 == doctest::Approx(z.r2).epsilon(1e-6));
    }
    CHECK(differ <= 10); // rounding at the boundary
}

TEST_CASE("quaternion Jacobians match finite differences") {
    std::mt19937_64 rng(9);
    std::uniform_real_distribution<double> d(-0.6, 0.6);
    for (const bool julia : {false, true}) {
        const Formula4 f = quaternion_formula(julia, julia ? Vec4{0.36, 0.48, 0.0, -0.2}
                                                           : Vec4{0.1, 0.0, -0.2, 0.05});
        for (int i = 0; i < 100; ++i) {
            const Vec4 p{d(rng), d(rng), d(rng), d(rng) - 0.2};
            const int steps = 5;
            const Orbit4 orbit = orbit_with_derivatives(f, p, steps, 1e300);
            REQUIRE(orbit.escape < 0);
            const double h = 1e-6;
            Vec4 numeric{};
            for (int k = 0; k < 4; ++k) {
                Vec4 plus = p, minus = p;
                plus[k] += h;
                minus[k] -= h;
                const Vec4 zp = orbit4_point(f, plus, steps), zm = orbit4_point(f, minus, steps);
                for (int j = 0; j < 4; ++j)
                    CHECK(orbit.derivative[k][j] ==
                          doctest::Approx((zp[j] - zm[j]) / (2 * h)).epsilon(1e-5).scale(1.0));
                numeric[k] = (std::sqrt(dot(zp, zp)) - std::sqrt(dot(zm, zm))) / (2 * h);
            }
            const Vec4 analytic = orbit.gradient_direction();
            const double length = std::sqrt(dot(numeric, numeric));
            if (length < 1e-6) continue;
            for (int k = 0; k < 4; ++k)
                CHECK(analytic[k] == doctest::Approx(numeric[k] / length).epsilon(1e-4));
        }
    }
}

TEST_CASE("quaternion distance estimate: Jan's Frobenius norm halves it on the real axis") {
    // For real c the Jacobian acts on each of the four directions as the real derivative
    // dz/dc does, so |J|_F = 2 |dz/dc|: the estimate is 0.25 |z| ln|z| / |dz/dc|.
    const Formula4 mandelbrot = quaternion_formula(false, {0, 0, 0, 0});
    double previous = 1e9;
    for (double c = 2.0; c > 0.26; c -= 0.05) {
        const Orbit4 q = orbit_with_derivatives(mandelbrot, {0, 0, 0, c}, 10000, 1e10);
        REQUIRE(q.escape >= 0);
        double x = 0.0, dc = 0.0;
        for (int i = 0; i <= q.escape; ++i) {
            dc = 2.0 * x * dc + 1.0;
            x = x * x + c;
        }
        CHECK(q.z[3] == doctest::Approx(x));
        const double r = std::sqrt(dot(q.z, q.z));
        CHECK(q.distance() == doctest::Approx(0.25 * r * std::log(r) / std::abs(dc)));
        CHECK(q.distance() > 0.0);
        CHECK(q.distance() < previous);
        previous = q.distance();
    }
    CHECK(orbit_with_derivatives(mandelbrot, {0, 0, 0, 0}, 100, 4.0).distance() == 0.0);
}

TEST_CASE("the march sees the quaternion formulas") {
    // Jan's camera on his quaternion Julia set with c = -0.2 + 0.36 i + 0.48 j.
    ViewState state = jan_startup_view();
    state.formula = Formula::quaternion_julia;
    state.fixed.c = {0.36, 0.48, 0.0, -0.2};
    const Ray centre = camera_ray(state, 101, 101, 50, 50);
    const RayHit jan = march(state, centre);
    REQUIRE(jan.hit);
    CHECK(escape_step(formula4(state), jan.point, state.max_iterations, 4.0) < 0);
    CHECK(std::sqrt(dot(jan.normal, jan.normal)) == doctest::Approx(1.0));
    state.raymarch.march = MarchStep::distance;
    const RayHit distance = march(state, centre);
    REQUIRE(distance.hit);
    CHECK(distance.t == doctest::Approx(jan.t).epsilon(0.02));
    // The complex pair is another set.
    state.formula = Formula::complex_pair;
    CHECK(march(state, centre).t != doctest::Approx(distance.t).epsilon(1e-3));
    // Autofocus finds it.
    state.formula = Formula::quaternion_julia;
    CHECK(focus_distance_at(state, 101, 101, {}).has_value());
}

// --- The other orbit maps: bicomplex numbers and the complex pair variants ----------------

TEST_CASE("bicomplex products by hand") {
    // (x, y, z, w) = w + x i + y j + z k, i^2 = j^2 = -1, k = i j = j i, k^2 = 1.
    const Vec4 one{0, 0, 0, 1}, i{1, 0, 0, 0}, j{0, 1, 0, 0}, k{0, 0, 1, 0};
    CHECK(bicomplex_multiply(i, i) == Vec4{0, 0, 0, -1});
    CHECK(bicomplex_multiply(j, j) == Vec4{0, 0, 0, -1});
    CHECK(bicomplex_multiply(k, k) == one);
    CHECK(bicomplex_multiply(i, j) == k);
    CHECK(bicomplex_multiply(j, i) == k);
    CHECK(bicomplex_multiply(i, k) == Vec4{0, -1, 0, 0}); // i i j = -j
    // Commutative, and on the plane of 1 and i the complex product.
    const Vec4 a{0.3, -1.2, 0.7, 0.25}, b{-0.4, 0.9, 0.1, -1.5};
    CHECK(bicomplex_multiply(a, b) == bicomplex_multiply(b, a));
    CHECK(bicomplex_multiply({2, 0, 0, 1}, {-1, 0, 0, 3}) == Vec4{5, 0, 0, 5}); // (1+2i)(3-i)
}

TEST_CASE("the complex pair variants by hand") {
    const auto variant = [](Algebra a, int power) { return Formula4{a, false, {}, power}; };
    // z^3 + c from z0 = 1 + i, c = 0: (1 + i)^3 = -2 + 2i.
    const Formula4 cube = variant(Algebra::power, 3);
    CHECK(cube.start({1, 1, 0.5, -0.25}) == Vec4{1, 1, 0, 0});
    CHECK(cube.parameter({1, 1, 0.5, -0.25}) == Vec4{0.5, -0.25, 0, 0});
    CHECK(cube.f({1, 1, 0, 0}) == Vec4{-2, 2, 0, 0});
    // The derivative 3 z^2 d at z = i along 1: -3.
    CHECK(cube.df({0, 1, 0, 0}, {1, 0, 0, 0}) == Vec4{-3, 0, 0, 0});
    // Burning Ship: (|x| + |y| i)^2; at z = -1 - 2i that is (1 + 2i)^2 = -3 + 4i.
    const Formula4 ship = variant(Algebra::burning_ship, 2);
    CHECK(ship.f({-1, -2, 0, 0}) == Vec4{-3, 4, 0, 0});
    // Its derivative along 1 at -1 - 2i: 2 (1 + 2i) (-1) = -2 - 4i.
    CHECK(ship.df({-1, -2, 0, 0}, {1, 0, 0, 0}) == Vec4{-2, -4, 0, 0});
    // Tricorn: conj(z)^2; at 1 + 2i that is (1 - 2i)^2 = -3 - 4i.
    const Formula4 tricorn = variant(Algebra::tricorn, 2);
    CHECK(tricorn.f({1, 2, 0, 0}) == Vec4{-3, -4, 0, 0});
    // On the real axis all three are z^2 + c (power 2): -2 stays, -2.1 escapes, as in M.
    for (const Formula4& f : {ship, tricorn, variant(Algebra::power, 2)}) {
        CHECK_FALSE(escape_4d(f, {0, 0, -2, 0}, 500, 2).escaped);
        CHECK(escape_4d(f, {0, 0, -2.1, 0}, 500, 2).escaped);
    }
    // Smooth counts in the degree: n + 1 - log_3(ln|z_n|) for z^3.
    const Escape e = escape_4d(cube, {0, 0, 1, 0}, 100, 1000);
    REQUIRE(e.escaped);
    CHECK(e.degree == 3.0);
    CHECK(e.smooth() ==
          doctest::Approx(e.iterations + 1.0 - std::log(0.5 * std::log(e.r2)) / std::log(3.0)));
}

TEST_CASE("power 2 through Formula4 is the complex pair") {
    // The generic path's DE (largest singular value) and gradient equal the complex pair's.
    std::mt19937_64 rng(17);
    std::uniform_real_distribution<double> d(-1.5, 1.5);
    const Formula4 square{Algebra::power, false, {}, 2};
    int compared = 0;
    for (int i = 0; i < 2000; ++i) {
        const Vec4 p{d(rng), d(rng), d(rng) - 0.5, d(rng)};
        CHECK(escape_step(square, p, 200, 16.0) == escape_step(p, 200, 16.0));
        const Orbit4 generic = orbit_with_derivatives(square, p, 200, 16.0);
        const Orbit pair = orbit_with_derivatives(p, 200, 16.0);
        REQUIRE(generic.escape == pair.escape);
        if (pair.escape < 0 || pair.distance() == 0.0) continue;
        ++compared;
        CHECK(generic.distance() == doctest::Approx(pair.distance()).epsilon(1e-9));
        const Vec4 g = generic.gradient_direction(), h = pair.gradient_direction();
        for (int k = 0; k < 4; ++k) CHECK(g[k] == doctest::Approx(h[k]).epsilon(1e-9).scale(1));
    }
    CHECK(compared > 500);
}

TEST_CASE("every orbit map's Jacobian matches finite differences") {
    struct Case {
        const char* name;
        Formula4 formula;
    };
    const Case cases[] = {
        {"quaternion mandelbrot", {Algebra::quaternion, false, {0.1, 0.0, -0.2, 0.05}}},
        {"quaternion julia", {Algebra::quaternion, true, {0.36, 0.48, 0.0, -0.2}}},
        {"bicomplex mandelbrot", {Algebra::bicomplex, false, {0.1, 0.0, -0.2, 0.05}}},
        {"bicomplex julia", {Algebra::bicomplex, true, {0.375, -0.375, 0.44, -0.56}}},
        {"power 3", {Algebra::power, false, {}, 3}},
        {"power 5", {Algebra::power, false, {}, 5}},
        {"burning ship", {Algebra::burning_ship, false, {}, 2}},
        {"burning ship 3", {Algebra::burning_ship, false, {}, 3}},
        {"tricorn", {Algebra::tricorn, false, {}, 2}},
        {"tricorn 4", {Algebra::tricorn, false, {}, 4}},
        {"bristorbrot mandelbrot", {Algebra::bristorbrot, false, {0.1, -0.2, 0.05, 0.0}}},
        {"bristorbrot julia", {Algebra::bristorbrot, true, {-0.4, 0.3, 0.2, 0.1}}},
    };
    std::mt19937_64 rng(23);
    std::uniform_real_distribution<double> d(-0.6, 0.6);
    for (const Case& test : cases) {
        CAPTURE(test.name);
        const Formula4& f = test.formula;
        int points = 0, off = 0;
        while (points < 100) {
            const Vec4 p{d(rng), d(rng), d(rng) - 0.2, d(rng)};
            const int steps = 4;
            const Orbit4 orbit = orbit_with_derivatives(f, p, steps, 1e300);
            if (orbit.escape >= 0 || !(dot(orbit.z, orbit.z) < 1e6)) continue;
            ++points;
            const double h = 1e-6;
            bool agrees = true;
            for (int k = 0; k < 4; ++k) {
                Vec4 plus = p, minus = p;
                plus[k] += h;
                minus[k] -= h;
                const Vec4 zp = orbit4_point(f, plus, steps), zm = orbit4_point(f, minus, steps);
                for (int j = 0; j < 4; ++j) {
                    const double numeric = (zp[j] - zm[j]) / (2 * h);
                    agrees &= std::abs(orbit.derivative[k][j] - numeric) <=
                              1e-5 * (1.0 + std::abs(numeric));
                }
            }
            off += !agrees;
        }
        // The folds' kinks (Burning Ship: an axis crossed within h) may cost a point.
        CHECK(off <= 2);
    }
}

TEST_CASE("the march sees the variants") {
    for (const Formula formula : {Formula::complex_pair, Formula::burning_ship, Formula::tricorn,
                                  Formula::bicomplex_mandelbrot, Formula::bristorbrot_mandelbrot}) {
        CAPTURE(static_cast<int>(formula));
        ViewState state = jan_startup_view();
        state.formula = formula;
        state.power = formula == Formula::complex_pair ? 3 : 2;
        state.fixed.z0 = {};
        const Ray centre = camera_ray(state, 101, 101, 50, 50);
        const RayHit escape = march(state, centre);
        REQUIRE(escape.hit);
        CHECK(escape_step(formula4(state), escape.point, state.max_iterations, 4.0) < 0);
        state.raymarch.march = MarchStep::distance;
        const RayHit distance = march(state, centre);
        REQUIRE(distance.hit);
        // Not beyond the surface. The bicomplex DE (Frobenius norm, the larger of two complex
        // multipliers' share) stops short of it by a few percent; the Bristorbrot's, of a map
        // far from conformal, by more (its views march by escape count).
        CHECK(distance.t <= escape.t * 1.02);
        CHECK(distance.t >= escape.t * (formula == Formula::bristorbrot_mandelbrot ? 0.8 : 0.95));
        CHECK(focus_distance_at(state, 101, 101, {}).has_value());
    }
}

TEST_CASE("the Bristorbrot by hand") {
    // (x^2 - y^2 - z^2, y (2x - z), z (2x + y)), w to 0: at (1, 2, 3, 5) that is
    // (1 - 4 - 9, 2 (2 - 3), 3 (2 + 2), 0).
    CHECK(bristorbrot({1, 2, 3, 5}) == Vec4{-12, -2, 12, 0});
    // On the x axis it is x^2: c = 0.25 is M's cusp (bounded), 0.26 escapes.
    const Formula4 mandelbrot{Algebra::bristorbrot, false, {}};
    CHECK_FALSE(escape_4d(mandelbrot, {0.25, 0, 0, 0}, 2000, 2).escaped);
    CHECK(escape_4d(mandelbrot, {0.26, 0, 0, 0}, 2000, 2).escaped);
    // The orbit's w is c's after the first step.
    const Formula4 julia{Algebra::bristorbrot, true, {0, 0, 0, 0.5}};
    CHECK(orbit4_point(julia, {0.1, 0.2, 0.3, 7}, 3)[3] == 0.5);
    // The Jacobian at (1, 2, 3) along y: (-4, 2 - 3, 3, 0).
    CHECK(bristorbrot_derivative({1, 2, 3, 0}, {0, 1, 0, 0}) == Vec4{-4, -1, 3, 0});
}
