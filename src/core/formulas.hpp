#pragma once

// CPU reference ("oracle") for the shaders, in double precision. It mirrors the shader
// arithmetic step for step, so GPU results can be checked against it, and it states the
// mathematics in one readable place.

#include "core/so4.hpp"
#include "core/state.hpp"

#include <optional>

namespace mj {

struct Escape {
    int iterations = 0; // steps taken
    double r2 = 0.0;    // |z|^2 after the last step
    bool escaped = false;

    double degree = 2.0; // of the map, z^degree + c

    // Continuous escape count n + 1 - log2(ln|z_n|) (shader: slice2d.frag), with log_degree
    // for z^degree + c. Only if escaped.
    double smooth() const;
};

// Orbit of z0 under z -> z^2 + c, for the world point p = (Re z0, Im z0, Re c, Im c).
// Stops once |z| > bailout or after max_iterations steps.
Escape escape_complex_pair(const Vec4& p, int max_iterations, double bailout);

// The world point at the centre of pixel (x, y) of a width x height image, x right and y down
// from the top row, as in a PNG. Matches the fragment shader's gl_FragCoord mapping.
Vec4 pixel_point(const Frame& frame, int width, int height, int x, int y);

// --- 3D: raymarching the hyperplane spanned by frame axes 0-2 (shader: raymarch3d.frag) ---

struct Ray {
    Vec4 origin;              // the eye
    Vec4 direction;           // unit length
    double pixel_angle = 0.0; // a pixel's size per unit distance along the ray (0: unknown)
};

// Jan's perspective camera through the centre of pixel (x, y), y down from the top row. The
// eye sits at frame.origin - d * axes[2], d = scale / tan(fov / 2) (see Frame).
Ray camera_ray(const ViewState& state, int width, int height, int x, int y);

// Jan's escape test for the 3D march: returns the step at which |z| first exceeds the
// bailout, counting from 0, or -1 if it stays bounded for `limit` steps. Unlike
// escape_complex_pair, |z0| itself is not tested.
int escape_step(const Vec4& p, int limit, double bailout2);

// The escape test together with the derivatives dz/dz0 and dz/dc (complex), from which the
// distance estimate and the gradient of |z_n| follow. `steps` limits the derivatives too.
struct Orbit {
    int escape = -1;      // as escape_step
    double z[2] = {0, 0}; // z at escape or after `steps`
    double dz0[2] = {1, 0};
    double dc[2] = {0, 0};

    // Distance estimate 0.5 |z| ln|z| / |grad z|; 0 if not escaped. For (z0, c) the real
    // Jacobian [M(dz0) M(dc)] has both singular values sqrt(|dz0|^2 + |dc|^2), so this is
    // the usual Douady-Hubbard estimate.
    double distance() const;
    // Unit gradient of |z| with respect to (Re z0, Im z0, Re c, Im c): the outward normal.
    // Nothing (all zero) if degenerate.
    Vec4 gradient_direction() const;
};
Orbit orbit_with_derivatives(const Vec4& p, int steps, double bailout2);

// --- The other orbit maps z <- f(z) + c (Algebra) ------------------------------------------
// R^4 algebras (Jan's quaternions, bicomplex numbers; also the Bristorbrot's 3D map): z in R^4,
// f(z) = z^2 with the algebra's product; the world point p is c with z0 = fixed.z0 (*_mandelbrot),
// or z0 with c = fixed.c
// (*_julia). Complex pair variants (z^n, Burning Ship, Tricorn): z in C, stored as (x, y, 0, 0),
// on the world point (z0, c) as the complex pair. Only f and its derivative depend on the
// algebra. Shaders: orbit4.glsl with algebra_<name>.glsl.

// Quaternions q = (x, y, z, w) = w + x i + y j + z k, w the real part: q^2 = (2 w v, w^2 - |v|^2)
// for q = (v, w), as v x v = 0, and its derivative along d, q d + d q.
Vec4 quaternion_square(const Vec4& q);
Vec4 quaternion_square_derivative(const Vec4& q, const Vec4& d);

// Bicomplex numbers in the same coordinates, k = i j = j i: (z1 + z2 j)(u1 + u2 j) =
// (z1 u1 - z2 u2) + (z1 u2 + z2 u1) j with z1 = w + x i, z2 = y + z i. Commutative, so the
// derivative of z^2 along d is 2 z d.
Vec4 bicomplex_multiply(const Vec4& a, const Vec4& b);

// The Bristorbrot (Bristorbrot / Doug Bristor, bristorbrot.org) on (x, y, z), the 3D original
// as widely quoted: (x^2 - y^2 - z^2, y (2x - z), z (2x + y)); w maps to 0, so the orbit's w is
// c's. Not checked against bristorbrot.org, which refuses automated fetches.
Vec4 bristorbrot(const Vec4& v);
Vec4 bristorbrot_derivative(const Vec4& v, const Vec4& d);

struct Formula4 {
    Algebra algebra = Algebra::quaternion;
    bool julia = false; // R^4 algebras
    Vec4 fixed{};       // R^4 algebras: z0 (Mandelbrot) or c (Julia)
    int power = 2;      // complex pair variants

    bool pair() const { return is_pair(algebra); }
    Vec4 start(const Vec4& p) const;
    Vec4 parameter(const Vec4& p) const;
    Vec4 f(const Vec4& z) const;
    Vec4 df(const Vec4& z, const Vec4& d) const; // the derivative of f at z along d
    double degree() const { return pair() ? power : 2.0; }
};
// For a state whose formula has an algebra (not Algebra::none).
Formula4 formula4(const ViewState& state);

// As escape_complex_pair (2D): stops once |z| > bailout or after max_iterations steps.
Escape escape_4d(const Formula4& formula, const Vec4& p, int max_iterations, double bailout);

// As escape_step (3D): the step at which |z| first exceeds the bailout, or -1.
int escape_step(const Formula4& formula, const Vec4& p, int limit, double bailout2);

// The orbit with its Jacobian dz/dp, as Jan's testFractalWithDistance for the quaternions:
// for the R^4 algebras dz0/dp is the identity for Julia and 0 for Mandelbrot, which adds
// dc/dp = I every step; for the pair variants dz0/dp and dc/dp are the first and last two
// columns of the 2 x 4 identity.
struct Orbit4 {
    int escape = -1;      // as escape_step
    Vec4 z{};             // at escape or after `steps`
    Mat4 derivative = {}; // dz/dp; column k is the derivative along world axis k
    bool pair = false;    // z in C: only the first two rows count

    // The distance estimate 0.5 |z| ln|z| / |dz/dp|; 0 if not escaped. R^4 algebras: Jan's
    // Frobenius norm of the Jacobian, which overestimates the gradient (DESIGN.md, de_norm).
    // Pair variants: the largest singular value of the 2 x 4 Jacobian, which is the complex
    // pair's sqrt(|dz0|^2 + |dc|^2) where f is holomorphic (z^n).
    double distance() const;
    // Unit gradient of |z| with respect to the world point, (dz/dp)^T z / |z|: the outward
    // normal. Nothing (all zero) if degenerate.
    Vec4 gradient_direction() const;
};
Orbit4 orbit_with_derivatives(const Formula4& formula, const Vec4& p, int steps, double bailout2);

// The 3D march's look at a world point for the state's formula, with raymarch.bailout and
// raymarch.escape_radius: the escape step (-1: bounded for `steps`), the distance estimate
// and the unit outward gradient of |z_n| (both 0 if not escaped or degenerate).
struct OrbitSample {
    int escape = -1;
    double distance = 0.0;
    Vec4 gradient{};
};
OrbitSample orbit_sample(const ViewState& state, const Vec4& p, int steps);

struct RayHit {
    bool hit = false;
    double t = 0.0; // along the ray from the eye
    Vec4 point{};
    Vec4 normal{}; // outward, unit
    int steps = 0; // march steps taken
};

// The march as the shader does it, including the behaviour flags in state.raymarch and the
// divider's clipping (not the flat lighting of its cut face).
RayHit march(const ViewState& state, const Ray& ray);

// Autofocus: the lens.focus_distance that puts what `point` of a 3D view shows in focus, for
// the view as drawn (after place_section) at width x height pixels (the march refines hits
// to half a pixel). That is the depth along the view axis of the first point of the set or
// of the floor on the ray of lens.glsl through `point` (its projection and distortion, not
// the lens disk), as the shaders find it; the light, a small marker, is looked past. Nothing
// if the ray meets neither, and for 2D views and functions.
std::optional<double> focus_distance_at(const ViewState& state, int width, int height,
                                        const ScreenPoint& point);

// The point of the set that `point` of a 3D view shows, on the same ray; the floor is looked
// past. Nothing if the ray misses or the eye is inside the
// set, and for 2D views and functions.
std::optional<Vec4> surface_point_at(const ViewState& state, int width, int height,
                                     const ScreenPoint& point);

// The autofocus lock: with lens.autofocus and depth of field on, focus_distance becomes
// focus_distance_at lens.focus_point. Returns whether it changed; a miss keeps it. The viewer
// calls it when the view changed, mjrender for every image, after place_section.
bool apply_autofocus(ViewState& state, int width, int height);

// Jan's shadow ray from a hit towards state.light: 1 if the light is visible, 0.2 if the ray
// meets the set. It starts shadow_bias off the surface along `normal` and steps with the
// march's heuristics, at most 96 iterations per sample.
double shadow_visibility(const ViewState& state, const Vec4& point, const Vec4& normal);

} // namespace mj
