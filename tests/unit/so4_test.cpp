#include <doctest/doctest.h>

#include <numbers>

#include "core/so4.hpp"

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
    for (int k = 0; k < 1000; ++k) m = rotate_local(m, planes[k % 6][0], planes[k % 6][1], 0.01 * k);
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
