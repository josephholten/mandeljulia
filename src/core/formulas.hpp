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

    // Continuous escape count n + 1 - log2(ln|z_n|) (shader: slice2d.frag). Only if escaped.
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

// The autofocus lock: with lens.autofocus and depth of field on, focus_distance becomes
// focus_distance_at lens.focus_point. Returns whether it changed; a miss keeps it. The viewer
// calls it when the view changed, mjrender for every image, after place_section.
bool apply_autofocus(ViewState& state, int width, int height);

// Jan's shadow ray from a hit towards state.light: 1 if the light is visible, 0.2 if the ray
// meets the set. It starts shadow_bias off the surface along `normal` and steps with the
// march's heuristics, at most 96 iterations per sample.
double shadow_visibility(const ViewState& state, const Vec4& point, const Vec4& normal);

} // namespace mj
