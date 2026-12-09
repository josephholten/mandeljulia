#include "core/so4.hpp"

#include <algorithm>
#include <cmath>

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

} // namespace mj
