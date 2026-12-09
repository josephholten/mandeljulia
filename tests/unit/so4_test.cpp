#include "core/so4.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <numbers>
#include <random>

using namespace mj;

TEST_CASE("givens rotations are orthonormal and turn axis i towards axis j") {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            if (i == j) continue;
            const Mat4 r = givens(i, j, 0.3);
            CHECK(orthonormality_error(r) < 1e-15);
            Vec4 e_i{};
            e_i[i] = 1.0;
            const Vec4 turned = givens(i, j, std::numbers::pi / 2) * e_i;
            CHECK(turned[j] == doctest::Approx(1.0));
        }
}

TEST_CASE("composed rotations stay orthonormal") {
    Mat4 m = identity4();
    static constexpr int planes[6][2] = {{0, 1}, {0, 2}, {0, 3}, {1, 2}, {1, 3}, {2, 3}};
    for (int k = 0; k < 1000; ++k)
        m = rotate_local(m, planes[k % 6][0], planes[k % 6][1], 0.01 * k);
    CHECK(orthonormality_error(m) < 1e-12);
}

TEST_CASE("orthonormalize repairs a slightly perturbed rotation") {
    Mat4 m = givens(0, 2, 0.7) * givens(1, 3, -0.2);
    m[0][1] += 1e-4;
    m[3][0] -= 2e-4;
    CHECK(orthonormality_error(m) > 1e-5);
    const Mat4 q = orthonormalize(m);
    CHECK(orthonormality_error(q) < 1e-14);
}

TEST_CASE("determinant of rotations and reflections") {
    CHECK(determinant(givens(0, 3, 0.4) * givens(1, 2, -1.1)) == doctest::Approx(1.0));
    Mat4 reflection = identity4();
    reflection[2][2] = -1.0;
    CHECK(determinant(reflection) == doctest::Approx(-1.0));
    Mat4 scaled = identity4();
    scaled[1][1] = 3.0;
    CHECK(determinant(scaled) == doctest::Approx(3.0));
}

TEST_CASE("looking_toward gives a proper rotation facing the direction") {
    const Vec4 directions[] = {
        {1, 0, 0, 0}, {0, 0, 0, 1}, {0, 0, 1, 0}, {1, 1, 0, 1}, {-0.3, 2, 0.1, -1}};
    for (const Vec4& d : directions) {
        CAPTURE(d);
        const Mat4 m = looking_toward(d);
        CHECK(orthonormality_error(m) < 1e-12);
        CHECK(determinant(m) == doctest::Approx(1.0));
        const double length = std::sqrt(dot(d, d));
        for (int i = 0; i < 4; ++i) CHECK(m[2][i] == doctest::Approx(d[i] / length));
    }
}

TEST_CASE("quaternion pairs represent rotations exactly") {
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> angle(-3.0, 3.0);
    for (int trial = 0; trial < 200; ++trial) {
        Mat4 r = identity4();
        static constexpr int planes[6][2] = {{0, 1}, {0, 2}, {0, 3}, {1, 2}, {1, 3}, {2, 3}};
        for (const auto& plane : planes) r = r * givens(plane[0], plane[1], angle(rng));
        const Mat4 back = from_quaternion_pair(to_quaternion_pair(r));
        for (int c = 0; c < 4; ++c)
            for (int i = 0; i < 4; ++i)
                CHECK(back[c][i] == doctest::Approx(r[c][i]).epsilon(1e-12));
    }
}

TEST_CASE("rotation interpolation: endpoints, single planes, orthonormality") {
    const Mat4 a = givens(0, 2, 0.3) * givens(1, 3, -0.7);
    const Mat4 b = a * givens(0, 3, 2.0); // a further rotation by 2 rad in the local plane 0-3
    for (double s : {0.0, 0.25, 0.5, 0.9, 1.0}) {
        const Mat4 r = interpolate_rotation(a, b, s);
        CHECK(orthonormality_error(r) < 1e-12);
        CHECK(determinant(r) == doctest::Approx(1.0));
        const Mat4 expected = a * givens(0, 3, 2.0 * s); // the plane rotation, angle linear in s
        for (int c = 0; c < 4; ++c)
            for (int i = 0; i < 4; ++i)
                CHECK(r[c][i] == doctest::Approx(expected[c][i]).epsilon(1e-9));
    }
    // A double rotation (two planes at different speeds) is interpolated as one too.
    const Mat4 d = a * givens(0, 1, 1.0) * givens(2, 3, 0.4);
    const Mat4 half = interpolate_rotation(a, d, 0.5);
    const Mat4 expected = a * givens(0, 1, 0.5) * givens(2, 3, 0.2);
    for (int c = 0; c < 4; ++c)
        for (int i = 0; i < 4; ++i)
            CHECK(half[c][i] == doctest::Approx(expected[c][i]).epsilon(1e-9));
}
