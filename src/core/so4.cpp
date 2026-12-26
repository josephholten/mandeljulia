#include "core/so4.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace mj {

Mat4 identity4() {
    Mat4 m{};
    for (int i = 0; i < 4; ++i) m[i][i] = 1.0;
    return m;
}

Mat4 givens(int i, int j, double angle) {
    Mat4 m = identity4();
    const double c = std::cos(angle);
    const double s = std::sin(angle);
    m[i][i] = c;
    m[j][j] = c;
    m[i][j] = s; // column i gains +s along axis j
    m[j][i] = -s;
    return m;
}

Mat4 operator*(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int col = 0; col < 4; ++col) r[col] = a * b[col];
    return r;
}

Vec4 operator*(const Mat4& m, const Vec4& v) {
    Vec4 r{};
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row) r[row] += m[col][row] * v[col];
    return r;
}

Vec4 operator+(const Vec4& a, const Vec4& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2], a[3] + b[3]};
}

Vec4 operator-(const Vec4& a, const Vec4& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2], a[3] - b[3]};
}

Vec4 operator*(double s, const Vec4& v) {
    return {s * v[0], s * v[1], s * v[2], s * v[3]};
}

double dot(const Vec4& a, const Vec4& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
}

double orthonormality_error(const Mat4& m) {
    double error = 0.0;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            error = std::max(error, std::abs(dot(m[i], m[j]) - (i == j ? 1.0 : 0.0)));
    return error;
}

Mat4 orthonormalize(const Mat4& m) {
    Mat4 q = m;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < i; ++j) q[i] = q[i] + (-dot(q[i], q[j])) * q[j];
        q[i] = (1.0 / std::sqrt(dot(q[i], q[i]))) * q[i];
    }
    return q;
}

double determinant(const Mat4& m) {
    // Gaussian elimination with partial pivoting on a copy (columns as rows: det(M^T) = det(M)).
    Mat4 a = m;
    double det = 1.0;
    for (int k = 0; k < 4; ++k) {
        int pivot = k;
        for (int i = k + 1; i < 4; ++i)
            if (std::abs(a[i][k]) > std::abs(a[pivot][k])) pivot = i;
        if (a[pivot][k] == 0.0) return 0.0;
        if (pivot != k) {
            std::swap(a[pivot], a[k]);
            det = -det;
        }
        det *= a[k][k];
        for (int i = k + 1; i < 4; ++i) {
            const double factor = a[i][k] / a[k][k];
            for (int j = k; j < 4; ++j) a[i][j] -= factor * a[k][j];
        }
    }
    return det;
}

Mat4 looking_toward(const Vec4& direction) {
    Mat4 m{};
    m[2] = (1.0 / std::sqrt(dot(direction, direction))) * direction;
    const Mat4 e = identity4();
    bool filled[4] = {false, false, true, false};
    // Complete columns 0, 1, 3 from e_x, e_y, e_w; fall back to e_z if one is degenerate.
    for (int column : {0, 1, 3}) {
        for (int candidate : {column, 2, 0, 1, 3}) {
            Vec4 v = e[candidate];
            for (int other = 0; other < 4; ++other)
                if (filled[other]) v = v + (-dot(v, m[other])) * m[other];
            const double norm = std::sqrt(dot(v, v));
            if (norm > 1e-8) {
                m[column] = (1.0 / norm) * v;
                filled[column] = true;
                break;
            }
        }
    }
    if (determinant(m) < 0.0) m[3] = -1.0 * m[3];
    return m;
}

std::optional<Mat4> looking_toward(const Vec4& direction, const std::optional<Vec4>& up,
                                   const std::optional<Vec4>& hidden) {
    // Unit vectors stay bit for bit, so that axes written out come back as they were.
    const auto unit = [](const Vec4& v) {
        const double n2 = dot(v, v);
        return std::abs(n2 - 1.0) < 1e-15 ? v : (1.0 / std::sqrt(n2)) * v;
    };
    if (!(dot(direction, direction) > 0.0)) return std::nullopt;
    if (!up && !hidden) return looking_toward(direction);
    Mat4 m{};
    m[2] = unit(direction);
    bool filled[4] = {false, false, true, false};
    // `v` without its parts along the columns so far; those of rounding size are left.
    const auto rest = [&](Vec4 v) {
        for (int other = 0; other < 4; ++other)
            if (filled[other])
                if (const double part = dot(v, m[other]); std::abs(part) > 1e-15)
                    v = v + (-part) * m[other];
        return v;
    };
    for (const auto& [column, given] : {std::pair{1, &up}, std::pair{3, &hidden}}) {
        if (!*given) continue;
        const Vec4& wanted = **given;
        if (!(dot(wanted, wanted) > 0.0)) return std::nullopt;
        const Vec4 v = rest(unit(wanted));
        if (dot(v, v) < 1e-16) return std::nullopt;
        m[column] = unit(v);
        filled[column] = true;
    }
    const Mat4 e = identity4();
    for (const int column : {1, 0, 3}) {
        if (filled[column]) continue;
        for (const int candidate : {column, 2, 0, 1, 3}) {
            const Vec4 v = rest(e[candidate]);
            if (dot(v, v) < 1e-16) continue;
            m[column] = unit(rest(unit(v)));
            filled[column] = true;
            break;
        }
    }
    const int free = hidden ? 0 : 3;
    if (determinant(m) < 0.0) m[free] = -1.0 * m[free];
    return m;
}

namespace {

Vec4 quaternion_product(const Vec4& a, const Vec4& b) {
    return {a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3],
            a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
            a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1],
            a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0]};
}

// basis()[a][b] is the matrix of x -> e_a x e_b. These 16 matrices are orthogonal with squared
// Frobenius norm 4, so the coefficients of a rotation in this basis, (p_a q_b), are its
// Frobenius products with them divided by 4: the rank-one matrix p q^T.
const std::array<std::array<Mat4, 4>, 4>& basis() {
    static const auto matrices = [] {
        std::array<std::array<Mat4, 4>, 4> m{};
        const Mat4 e = identity4();
        for (int a = 0; a < 4; ++a)
            for (int b = 0; b < 4; ++b)
                for (int k = 0; k < 4; ++k)
                    m[a][b][k] = quaternion_product(quaternion_product(e[a], e[k]), e[b]);
        return m;
    }();
    return matrices;
}

double frobenius(const Mat4& x, const Mat4& y) {
    double sum = 0.0;
    for (int col = 0; col < 4; ++col) sum += dot(x[col], y[col]);
    return sum;
}

Vec4 normalized4(const Vec4& v) {
    return (1.0 / std::sqrt(dot(v, v))) * v;
}

Vec4 slerp(const Vec4& a, const Vec4& b, double s) {
    const double cosine = std::clamp(dot(a, b), -1.0, 1.0);
    const double angle = std::acos(cosine);
    if (angle < 1e-9) return normalized4(a + s * (b - a));
    const double sine = std::sin(angle);
    return (std::sin((1.0 - s) * angle) / sine) * a + (std::sin(s * angle) / sine) * b;
}

} // namespace

QuaternionPair to_quaternion_pair(const Mat4& rotation) {
    double m[4][4]; // m[a][b] = p_a q_b
    for (int a = 0; a < 4; ++a)
        for (int b = 0; b < 4; ++b) m[a][b] = 0.25 * frobenius(rotation, basis()[a][b]);
    // q is the direction of the largest row, then p = m q.
    int best = 0;
    double best_norm = -1.0;
    for (int a = 0; a < 4; ++a) {
        const double norm =
            m[a][0] * m[a][0] + m[a][1] * m[a][1] + m[a][2] * m[a][2] + m[a][3] * m[a][3];
        if (norm > best_norm) best = a, best_norm = norm;
    }
    const Vec4 q = normalized4({m[best][0], m[best][1], m[best][2], m[best][3]});
    Vec4 p{};
    for (int a = 0; a < 4; ++a)
        p[a] = m[a][0] * q[0] + m[a][1] * q[1] + m[a][2] * q[2] + m[a][3] * q[3];
    return {normalized4(p), q};
}

Mat4 from_quaternion_pair(const QuaternionPair& pair) {
    Mat4 r{};
    for (int k = 0; k < 4; ++k) {
        Vec4 e{};
        e[k] = 1.0;
        r[k] = quaternion_product(quaternion_product(pair.p, e), pair.q);
    }
    return r;
}

Mat4 interpolate_rotation(const Mat4& a, const Mat4& b, double s) {
    const QuaternionPair from = to_quaternion_pair(a);
    QuaternionPair to = to_quaternion_pair(b);
    // (p, q) and (-p, -q) are the same rotation: take the one closer to `from` (sum of the
    // squared angles of the two factors, the SO(4) distance).
    auto distance = [&](const QuaternionPair& x) {
        const double alpha = std::acos(std::clamp(dot(from.p, x.p), -1.0, 1.0));
        const double beta = std::acos(std::clamp(dot(from.q, x.q), -1.0, 1.0));
        return alpha * alpha + beta * beta;
    };
    const QuaternionPair flipped{-1.0 * to.p, -1.0 * to.q};
    if (distance(flipped) < distance(to)) to = flipped;
    if (s <= 0.0) return a;
    if (s >= 1.0) return b;
    return orthonormalize(from_quaternion_pair({slerp(from.p, to.p, s), slerp(from.q, to.q, s)}));
}

} // namespace mj
