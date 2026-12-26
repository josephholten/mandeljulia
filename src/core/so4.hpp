#pragma once

// Rotations of R^4. Matrices are stored as four columns: m[col][row].

#include <array>
#include <optional>

namespace mj {

using Vec4 = std::array<double, 4>;
using Mat4 = std::array<Vec4, 4>;

Mat4 identity4();

// Rotation by `angle` radians in the plane of coordinates i and j (i != j).
// Positive angles turn axis i towards axis j.
Mat4 givens(int i, int j, double angle);

Mat4 operator*(const Mat4& a, const Mat4& b);
Vec4 operator*(const Mat4& m, const Vec4& v);
Vec4 operator+(const Vec4& a, const Vec4& b);
Vec4 operator-(const Vec4& a, const Vec4& b);
Vec4 operator*(double s, const Vec4& v);

double dot(const Vec4& a, const Vec4& b);

// Largest entry of |M^T M - I|.
double orthonormality_error(const Mat4& m);

// Modified Gram-Schmidt on the columns, in order. Undefined for singular input.
Mat4 orthonormalize(const Mat4& m);

double determinant(const Mat4& m);

// A rotation whose forward axis (column 2) points along `direction` (non-zero). The other
// columns are completed from the coordinate axes x, y, w by Gram-Schmidt, as in Jan's
// rotation_looking_toward, and column 3 is flipped if needed so the determinant is +1.
Mat4 looking_toward(const Vec4& direction);

// The same with axis 1 along the part of `up`, and axis 3 along the part of `hidden`,
// perpendicular to the axes before them (in the order direction, up, hidden); what is not given
// is completed from the coordinate axes. looking_toward(direction) with neither. Axis 0, or
// without `hidden` axis 3, takes the sign that makes it a rotation. Nothing if `direction` is 0
// or a given vector lies in the span of those before it.
std::optional<Mat4> looking_toward(const Vec4& direction, const std::optional<Vec4>& up,
                                   const std::optional<Vec4>& hidden);

// The rotation x -> p x q of R^4 = H (coordinates 0-3 = 1, i, j, k) as a pair of unit
// quaternions; every rotation has exactly two such pairs, (p, q) and (-p, -q).
struct QuaternionPair {
    Vec4 p, q;
};
QuaternionPair to_quaternion_pair(const Mat4& rotation);
Mat4 from_quaternion_pair(const QuaternionPair& pair);

// The shortest rotation path from a to b (both rotations), at s in [0, 1]: slerp of both
// quaternion factors, which is the geodesic of SO(4)'s bi-invariant metric. A rotation in a
// single plane comes out as that plane's rotation with the angle growing linearly.
Mat4 interpolate_rotation(const Mat4& a, const Mat4& b, double s);

// Rotate a camera frame in its own (local) i-j plane.
inline Mat4 rotate_local(const Mat4& axes, int i, int j, double angle) {
    return axes * givens(i, j, angle);
}

} // namespace mj
