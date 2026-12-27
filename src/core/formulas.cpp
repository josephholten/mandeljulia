#include "core/formulas.hpp"

#include "core/navigation.hpp"

#include <algorithm>
#include <cmath>

namespace mj {

double Escape::smooth() const {
    if (degree == 2.0) return iterations + 1.0 - std::log2(0.5 * std::log(r2));
    return iterations + 1.0 - std::log(0.5 * std::log(r2)) / std::log(degree);
}

Escape escape_complex_pair(const Vec4& p, int max_iterations, double bailout) {
    const double bailout2 = bailout * bailout;
    double x = p[0], y = p[1];
    const double cx = p[2], cy = p[3];
    Escape e;
    e.r2 = x * x + y * y;
    for (; e.iterations < max_iterations && e.r2 <= bailout2; ++e.iterations) {
        const double next_x = x * x - y * y + cx;
        y = 2.0 * x * y + cy;
        x = next_x;
        e.r2 = x * x + y * y;
    }
    e.escaped = e.r2 > bailout2;
    return e;
}

Vec4 pixel_point(const Frame& frame, int width, int height, int x, int y) {
    const double u = (2.0 * (x + 0.5) - width) / height;
    const double v = (height - 2.0 * (y + 0.5)) / height;
    return to_vec4(frame.origin) + (frame.scale * u) * frame.axes[0] +
           (frame.scale * v) * frame.axes[1];
}

} // namespace mj

namespace mj {
namespace {

constexpr int k_bisection_steps = 10;
constexpr double k_march_resolution = 1e-7; // fp32 relative to the sample; as raymarch3d.frag

double degrees_to_radians(double degrees) {
    return degrees * 3.14159265358979323846 / 180.0;
}

Vec4 normalized(const Vec4& v) {
    const double length = std::sqrt(dot(v, v));
    return length > 0.0 ? (1.0 / length) * v : v;
}

// Ray-sphere intersection with the sphere |p| = radius about the world origin (Jan's clip
// sphere). Returns false if the ray misses or the segment is empty.
bool clip_to_sphere(const Ray& ray, double radius, double max_distance, double& t_start,
                    double& t_end) {
    const double b = dot(ray.origin, ray.direction);
    const double discriminant = b * b - (dot(ray.origin, ray.origin) - radius * radius);
    if (discriminant < 0.0) return false;
    const double root = std::sqrt(discriminant);
    const double t_far = -b + root;
    t_start = std::max(-b - root, 0.0);
    t_end = std::min(t_far, max_distance);
    return t_start <= t_end && t_far >= 0.0;
}

// Jan's divider as Renderer::draw passes it: kept where dot(p, normal) >= offset, with
// `normal` a unit vector towards the kept side (a degenerate one means +y).
struct KeptSide {
    Vec4 normal;
    double offset;
};

KeptSide kept_side(const Divider& d) {
    const double length = std::sqrt(dot(d.normal, d.normal));
    const double sign = d.keep_positive ? 1.0 : -1.0;
    const Vec4 normal = length > 1e-5 ? (sign / length) * d.normal : Vec4{0.0, sign, 0.0, 0.0};
    return {normal, dot(normal, d.point)};
}

bool kept(const Divider& d, const Vec4& p) {
    if (!d.enabled) return true;
    const KeptSide side = kept_side(d);
    return dot(p, side.normal) - side.offset >= -1e-5;
}

// Cut [t_start, t_end] to the divider's kept side, nudged off the plane; false if nothing is
// left (raymarch3d.frag).
bool clip_to_divider(const Divider& d, const Ray& ray, double& t_start, double& t_end) {
    if (!d.enabled) return t_start <= t_end;
    const KeptSide kept = kept_side(d);
    const double side = dot(ray.origin, kept.normal) - kept.offset;
    const double slope = dot(ray.direction, kept.normal);
    if (std::abs(slope) < 1e-8) return side >= 0.0 && t_start <= t_end;
    const double crossing = -side / slope;
    constexpr double nudge = 0.00025;
    if (slope > 0.0) {
        if (crossing >= t_end) return false;
        if (crossing >= t_start) t_start = crossing + nudge;
    } else {
        if (crossing <= t_start) return false;
        if (crossing <= t_end) t_end = crossing - nudge;
    }
    return t_end >= t_start;
}

// The floor y = height, seen only from above; -1 if missed (optics.glsl).
double intersect_floor(const ViewState& state, const Ray& ray) {
    const double height = state.floor.height;
    if (!state.floor.enabled || ray.origin[1] <= height + 1e-4 || ray.direction[1] >= -1e-7)
        return -1.0;
    const double t = (height - ray.origin[1]) / ray.direction[1];
    return t > 0.0025 && kept(state.divider, ray.origin + t * ray.direction) ? t : -1.0;
}

} // namespace

Ray camera_ray(const ViewState& state, int width, int height, int x, int y) {
    const Frame& f = state.frame;
    const double tan_half_fov = std::tan(degrees_to_radians(0.5 * state.raymarch.fov));
    // Jan: screen in [-1, 1] vertically, x scaled by the aspect ratio.
    const double sx = (2.0 * (x + 0.5) / width - 1.0) * width / height;
    const double sy = 1.0 - 2.0 * (y + 0.5) / height;
    const Vec4 eye = to_vec4(f.origin) + (-f.scale / tan_half_fov) * f.axes[2];
    const Vec4 direction =
        (sx * tan_half_fov) * f.axes[0] + (sy * tan_half_fov) * f.axes[1] + f.axes[2];
    return {eye, normalized(direction), 2.0 * tan_half_fov / height};
}

int escape_step(const Vec4& p, int limit, double bailout2) {
    double x = p[0], y = p[1];
    const double cx = p[2], cy = p[3];
    for (int i = 0; i < limit; ++i) {
        const double next_x = x * x - y * y + cx;
        y = 2.0 * x * y + cy;
        x = next_x;
        if (x * x + y * y > bailout2 || std::isnan(x) || std::isnan(y)) return i;
    }
    return -1;
}

Orbit orbit_with_derivatives(const Vec4& p, int steps, double bailout2) {
    Orbit o;
    double x = p[0], y = p[1];
    const double cx = p[2], cy = p[3];
    for (int i = 0; i < steps; ++i) {
        // d(z^2 + c)/dz0 = 2 z dz0, d/dc = 2 z dc + 1, both with the old z.
        const double a0 = 2.0 * (x * o.dz0[0] - y * o.dz0[1]);
        const double a1 = 2.0 * (x * o.dz0[1] + y * o.dz0[0]);
        const double b0 = 2.0 * (x * o.dc[0] - y * o.dc[1]) + 1.0;
        const double b1 = 2.0 * (x * o.dc[1] + y * o.dc[0]);
        o.dz0[0] = a0, o.dz0[1] = a1, o.dc[0] = b0, o.dc[1] = b1;
        const double next_x = x * x - y * y + cx;
        y = 2.0 * x * y + cy;
        x = next_x;
        if (x * x + y * y > bailout2 || std::isnan(x) || std::isnan(y)) {
            o.escape = i;
            break;
        }
    }
    o.z[0] = x, o.z[1] = y;
    return o;
}

double Orbit::distance() const {
    if (escape < 0) return 0.0;
    const double r = std::sqrt(z[0] * z[0] + z[1] * z[1]);
    const double gradient2 = dz0[0] * dz0[0] + dz0[1] * dz0[1] + dc[0] * dc[0] + dc[1] * dc[1];
    if (!(gradient2 > 1e-20) || !std::isfinite(gradient2) || !(r > 1.00001)) return 0.0;
    const double estimate = 0.5 * r * std::log(r) / std::sqrt(gradient2);
    return std::isfinite(estimate) ? std::max(estimate, 0.0) : 0.0;
}

Vec4 Orbit::gradient_direction() const {
    const double r2 = z[0] * z[0] + z[1] * z[1];
    if (!(r2 > 1e-18) || !std::isfinite(r2)) return {};
    const double inv = 1.0 / std::sqrt(r2);
    const double rx = z[0] * inv, ry = z[1] * inv;
    // d|z|/dx = (z/|z|) . dz/dx; the derivative along Im z0 is i dz0, along Im c is i dc.
    const Vec4 g{rx * dz0[0] + ry * dz0[1], -rx * dz0[1] + ry * dz0[0], rx * dc[0] + ry * dc[1],
                 -rx * dc[1] + ry * dc[0]};
    const double g2 = dot(g, g);
    if (!(g2 > 1e-18) || !std::isfinite(g2)) return {};
    return (1.0 / std::sqrt(g2)) * g;
}

Vec4 quaternion_square(const Vec4& q) {
    return {2.0 * q[3] * q[0], 2.0 * q[3] * q[1], 2.0 * q[3] * q[2],
            q[3] * q[3] - (q[0] * q[0] + q[1] * q[1] + q[2] * q[2])};
}

Vec4 quaternion_square_derivative(const Vec4& q, const Vec4& d) {
    // 2 (w d_v + d_w v, w d_w - v . d_v) for q = (v, w): the cross products cancel.
    return {2.0 * (q[3] * d[0] + d[3] * q[0]), 2.0 * (q[3] * d[1] + d[3] * q[1]),
            2.0 * (q[3] * d[2] + d[3] * q[2]),
            2.0 * (q[3] * d[3] - (q[0] * d[0] + q[1] * d[1] + q[2] * d[2]))};
}

Vec4 bicomplex_multiply(const Vec4& a, const Vec4& b) {
    // z1 = (w, x), z2 = (y, z) as complex numbers.
    const double a1r = a[3], a1i = a[0], a2r = a[1], a2i = a[2];
    const double b1r = b[3], b1i = b[0], b2r = b[1], b2i = b[2];
    const double r1 = a1r * b1r - a1i * b1i - (a2r * b2r - a2i * b2i);
    const double i1 = a1r * b1i + a1i * b1r - (a2r * b2i + a2i * b2r);
    const double r2 = a1r * b2r - a1i * b2i + (a2r * b1r - a2i * b1i);
    const double i2 = a1r * b2i + a1i * b2r + (a2r * b1i + a2i * b1r);
    return {i1, r2, i2, r1};
}

Vec4 bristorbrot(const Vec4& v) {
    const double x = v[0], y = v[1], z = v[2];
    return {x * x - y * y - z * z, y * (2.0 * x - z), z * (2.0 * x + y), 0.0};
}

Vec4 bristorbrot_derivative(const Vec4& v, const Vec4& d) {
    const double x = v[0], y = v[1], z = v[2];
    return {2.0 * (x * d[0] - y * d[1] - z * d[2]),
            2.0 * y * d[0] + (2.0 * x - z) * d[1] - y * d[2],
            2.0 * z * d[0] + z * d[1] + (2.0 * x + y) * d[2], 0.0};
}

namespace {

// The complex pair variants: f(z) = g(z)^n with the fold g (identity, |Re| + |Im| i, conj).
struct Complex2 {
    double x, y;
};

Complex2 mul(Complex2 a, Complex2 b) {
    return {a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x};
}

Complex2 fold(Algebra algebra, Complex2 z) {
    if (algebra == Algebra::burning_ship) return {std::abs(z.x), std::abs(z.y)};
    if (algebra == Algebra::tricorn) return {z.x, -z.y};
    return z;
}

// The fold's derivative along d (a diagonal Jacobian); sign(0) = 0 as in GLSL.
Complex2 fold_derivative(Algebra algebra, Complex2 z, Complex2 d) {
    auto sign = [](double v) { return v > 0.0 ? 1.0 : v < 0.0 ? -1.0 : 0.0; };
    if (algebra == Algebra::burning_ship) return {sign(z.x) * d.x, sign(z.y) * d.y};
    if (algebra == Algebra::tricorn) return {d.x, -d.y};
    return d;
}

Complex2 power_of(Complex2 z, int n) {
    Complex2 r = z;
    for (int i = 1; i < n; ++i) r = mul(r, z);
    return r;
}

} // namespace

Vec4 Formula4::start(const Vec4& p) const {
    if (pair()) return {p[0], p[1], 0.0, 0.0};
    return julia ? p : fixed;
}

Vec4 Formula4::parameter(const Vec4& p) const {
    if (pair()) return {p[2], p[3], 0.0, 0.0};
    return julia ? fixed : p;
}

Vec4 Formula4::f(const Vec4& z) const {
    switch (algebra) {
    case Algebra::quaternion:
        return quaternion_square(z);
    case Algebra::bicomplex:
        return bicomplex_multiply(z, z);
    case Algebra::bristorbrot:
        return bristorbrot(z);
    case Algebra::power:
    case Algebra::burning_ship:
    case Algebra::tricorn: {
        const Complex2 w = power_of(fold(algebra, {z[0], z[1]}), power);
        return {w.x, w.y, 0.0, 0.0};
    }
    case Algebra::none:
        break;
    }
    return {};
}

Vec4 Formula4::df(const Vec4& z, const Vec4& d) const {
    switch (algebra) {
    case Algebra::quaternion:
        return quaternion_square_derivative(z, d);
    case Algebra::bicomplex:
        return 2.0 * bicomplex_multiply(z, d);
    case Algebra::bristorbrot:
        return bristorbrot_derivative(z, d);
    case Algebra::power:
    case Algebra::burning_ship:
    case Algebra::tricorn: {
        // n g(z)^(n-1) g'(z) d
        const Complex2 g = fold(algebra, {z[0], z[1]});
        const Complex2 m = mul(power_of(g, power - 1), Complex2{double(power), 0.0});
        const Complex2 w = mul(m, fold_derivative(algebra, {z[0], z[1]}, {d[0], d[1]}));
        return {w.x, w.y, 0.0, 0.0};
    }
    case Algebra::none:
        break;
    }
    return {};
}

Formula4 formula4(const ViewState& state) {
    const bool julia = is_julia(state.formula);
    return {algebra(state), julia, julia ? state.fixed.c : state.fixed.z0, state.power};
}

Escape escape_4d(const Formula4& formula, const Vec4& p, int max_iterations, double bailout) {
    const double bailout2 = bailout * bailout;
    const Vec4 c = formula.parameter(p);
    Vec4 z = formula.start(p);
    Escape e;
    e.degree = formula.degree();
    e.r2 = dot(z, z);
    for (; e.iterations < max_iterations && e.r2 <= bailout2; ++e.iterations) {
        z = formula.f(z) + c;
        e.r2 = dot(z, z);
    }
    e.escaped = e.r2 > bailout2;
    return e;
}

int escape_step(const Formula4& formula, const Vec4& p, int limit, double bailout2) {
    const Vec4 c = formula.parameter(p);
    Vec4 z = formula.start(p);
    for (int i = 0; i < limit; ++i) {
        z = formula.f(z) + c;
        if (!(dot(z, z) <= bailout2)) return i; // also NaN
    }
    return -1;
}

Orbit4 orbit_with_derivatives(const Formula4& formula, const Vec4& p, int steps, double bailout2) {
    Orbit4 o;
    o.pair = formula.pair();
    const Vec4 c = formula.parameter(p);
    o.z = formula.start(p);
    if (o.pair) {
        o.derivative[0][0] = o.derivative[1][1] = 1.0; // dz0/dp
    } else if (formula.julia) {
        o.derivative = identity4();
    }
    for (int i = 0; i < steps; ++i) {
        // With the old z; Mandelbrot adds dc/dp.
        for (int k = 0; k < 4; ++k) o.derivative[k] = formula.df(o.z, o.derivative[k]);
        if (o.pair) {
            o.derivative[2][0] += 1.0;
            o.derivative[3][1] += 1.0;
        } else if (!formula.julia) {
            for (int k = 0; k < 4; ++k) o.derivative[k][k] += 1.0;
        }
        o.z = formula.f(o.z) + c;
        if (!(dot(o.z, o.z) <= bailout2)) {
            o.escape = i;
            break;
        }
    }
    return o;
}

double Orbit4::distance() const {
    if (escape < 0) return 0.0;
    const double r = std::sqrt(dot(z, z));
    double gradient2 = 0.0;
    if (pair) {
        // The largest eigenvalue of J J^T = [[a, b], [b, d]].
        double a = 0.0, b = 0.0, d = 0.0;
        for (const Vec4& column : derivative) {
            a += column[0] * column[0];
            b += column[0] * column[1];
            d += column[1] * column[1];
        }
        gradient2 = 0.5 * (a + d) + std::sqrt(0.25 * (a - d) * (a - d) + b * b);
    } else {
        for (const Vec4& column : derivative) gradient2 += dot(column, column);
    }
    if (!(gradient2 > 1e-20) || !std::isfinite(gradient2) || !(r > 1.00001)) return 0.0;
    const double estimate = 0.5 * r * std::log(r) / std::sqrt(gradient2);
    return std::isfinite(estimate) ? std::max(estimate, 0.0) : 0.0;
}

Vec4 Orbit4::gradient_direction() const {
    const double r2 = dot(z, z);
    if (!(r2 > 1e-18) || !std::isfinite(r2)) return {};
    const Vec4 u = (1.0 / std::sqrt(r2)) * z;
    const Vec4 g{dot(derivative[0], u), dot(derivative[1], u), dot(derivative[2], u),
                 dot(derivative[3], u)};
    const double g2 = dot(g, g);
    if (!(g2 > 1e-18) || !std::isfinite(g2)) return {};
    return (1.0 / std::sqrt(g2)) * g;
}

namespace {

// The formula as the march sees it, with the squared escape radius of raymarch.escape_radius
// (see raymarch3d.frag and orbit4.glsl).
class Fractal {
public:
    explicit Fractal(const ViewState& state)
        : raymarch_(state.raymarch), r4_(algebra(state) != Algebra::none),
          formula_(r4_ ? formula4(state) : Formula4{}) {}

    int escape(const Vec4& p, int limit) const {
        if (r4_) return escape_step(formula_, p, limit, bailout2(formula_.parameter(p)));
        return escape_step(p, limit, bailout2(Vec4{p[2], p[3], 0.0, 0.0}));
    }

    OrbitSample orbit(const Vec4& p, int steps) const {
        if (r4_) {
            const Orbit4 o =
                orbit_with_derivatives(formula_, p, steps, bailout2(formula_.parameter(p)));
            return {o.escape, o.distance(), o.gradient_direction()};
        }
        const Orbit o = orbit_with_derivatives(p, steps, bailout2(Vec4{p[2], p[3], 0.0, 0.0}));
        return {o.escape, o.distance(), o.gradient_direction()};
    }

private:
    // For parameter c: raymarch.bailout, or Jan's sqrt(4|c| + 1) + 1.
    double bailout2(const Vec4& c) const {
        if (raymarch_.escape_radius == EscapeRadius::fixed)
            return raymarch_.bailout * raymarch_.bailout;
        const double radius = std::sqrt(4.0 * std::sqrt(dot(c, c)) + 1.0) + 1.0;
        return radius * radius;
    }

    const Raymarch& raymarch_;
    bool r4_; // through Formula4, else the complex pair
    Formula4 formula_;
};

} // namespace

OrbitSample orbit_sample(const ViewState& state, const Vec4& p, int steps) {
    return Fractal(state).orbit(p, steps);
}

RayHit march(const ViewState& state, const Ray& ray) {
    const Raymarch& r = state.raymarch;
    const Fractal fractal(state);
    const int iterations = state.max_iterations;
    const bool use_distance = r.march == MarchStep::distance;

    RayHit result;
    double t = 0.0, t_end = 0.0;
    if (!clip_to_sphere(ray, r.bound_radius, r.max_distance, t, t_end) ||
        !clip_to_divider(state.divider, ray, t, t_end))
        return result;

    double t_outside = -1.0; // last sample known to escape
    OrbitSample hit_orbit;   // the hit sample's orbit, if it escaped (DE hit)
    bool hit_escaped = false;
    for (int step = 0; step < r.max_steps; ++step) {
        if (t > t_end) break;
        result.steps = step + 1;
        const Vec4 p = ray.origin + t * ray.direction;
        OrbitSample orbit;
        int escape;
        double estimate = 0.0;
        if (use_distance) {
            orbit = fractal.orbit(p, iterations);
            escape = orbit.escape;
            estimate = orbit.distance;
        } else {
            escape = fractal.escape(p, iterations);
        }
        // r.step may be 0. The floor is where the GPU's fp32 no longer resolves the step:
        // below it t + 0.45 estimate rounds to t and the march would stand still.
        const bool distance_hit =
            use_distance && estimate > 0.0 &&
            estimate <= std::max(r.step, k_march_resolution * std::max(t, std::sqrt(dot(p, p))));
        if (escape < 0 || distance_hit) {
            result.hit = true;
            result.t = t;
            hit_escaped = escape >= 0;
            hit_orbit = orbit;
            break;
        }

        double step_size = std::max(r.step, 1.0 / (escape + 75.0));
        if (use_distance && estimate > 0.0)
            step_size =
                std::min(0.45 * estimate,
                         std::max(1e-7, std::min(0.35, std::max(r.step, 0.1 * r.max_distance))));
        if (r.mid_guard && step_size > std::max(0.02, 4.0 * r.step)) {
            const double t_mid = t + 0.5 * step_size;
            if (fractal.escape(ray.origin + t_mid * ray.direction, iterations) < 0) {
                result.hit = true;
                result.t = t_mid;
                t_outside = t;
                break;
            }
        }
        t_outside = t;
        t += step_size;
    }
    if (!result.hit) return result;

    // Bisect the position down to half a pixel. Every inside test runs all iterations, so
    // finer is costly and invisible. The normal (escape mode) stays at the march's last
    // escaping sample: right at the boundary the gradient varies below the pixel scale and
    // would shade as noise.
    if (r.refine == HitRefine::bisect && t_outside >= 0.0 && !hit_escaped) {
        double inside = result.t, outside = t_outside;
        for (int i = 0; i < k_bisection_steps && inside - outside > 0.5 * ray.pixel_angle * inside;
             ++i) {
            const double middle = 0.5 * (inside + outside);
            if (fractal.escape(ray.origin + middle * ray.direction, iterations) < 0)
                inside = middle;
            else
                outside = middle;
        }
        result.t = inside;
    }
    result.point = ray.origin + result.t * ray.direction;

    Vec4 normal{};
    if (hit_escaped) {
        normal = hit_orbit.gradient; // DE hit: the march's own orbit
    } else if (r.normal == SurfaceNormal::escape && t_outside >= 0.0) {
        normal = fractal.orbit(ray.origin + t_outside * ray.direction, iterations).gradient;
    } else {
        const int limit = std::max(1, std::min(iterations, r.shading_iterations));
        normal = fractal.orbit(result.point, limit).gradient;
    }
    // Degenerate gradient: face the camera rather than leave the normal undefined.
    result.normal = dot(normal, normal) > 0.0 ? normal : -1.0 * ray.direction;
    return result;
}

namespace {

double smoothstep(double edge0, double edge1, double x) {
    const double s = std::clamp((x - edge0) / (edge1 - edge0), 0.0, 1.0);
    return s * s * (3.0 - 2.0 * s);
}

// lens.glsl's camera_ray through screen point (sx, sy): [-1, 1] vertically, x scaled by the
// aspect ratio, after the distortion.
Ray lens_ray(const ViewState& state, double sx, double sy) {
    const Frame& f = state.frame;
    const Lens& lens = state.lens;
    const double t = std::tan(degrees_to_radians(0.5 * state.raymarch.fov));
    const double eye_distance = f.scale / t;
    const Vec4 origin = to_vec4(f.origin);
    const double reverse_depth = std::max(2.0, 0.75 * state.raymarch.max_distance);
    Ray ray{origin + (-eye_distance) * f.axes[2], f.axes[2]};
    double local_x = sx * t, local_y = sy * t; // perspective direction, per unit of forward
    double offset_x = 0.0, offset_y = 0.0;     // parallel offset in the image plane
    switch (lens.projection) {
    case Projection::perspective:
        break;
    case Projection::orthographic:
        offset_x = sx * f.scale;
        offset_y = sy * f.scale;
        local_x = local_y = 0.0;
        break;
    case Projection::isometric:
    case Projection::oblique: { // they look at frame.origin along another direction
        const bool iso = lens.projection == Projection::isometric;
        const Vec4 forward = iso ? 0.5 * (f.axes[0] + f.axes[1] + f.axes[2] + f.axes[3])
                                 : normalized(0.5 * f.axes[0] + f.axes[2]);
        const Vec4 right = iso ? 0.70710678 * (f.axes[0] - f.axes[1]) : f.axes[0];
        const Vec4 up =
            iso ? 0.40824829 * (f.axes[0] + f.axes[1]) + (-0.81649658) * f.axes[2] : f.axes[1];
        ray.origin =
            origin + (-eye_distance) * forward + (f.scale * sx) * right + (f.scale * sy) * up;
        ray.direction = forward;
        return ray;
    }
    case Projection::curvilinear: { // equidistant fisheye
        const double radial = std::hypot(sx, sy);
        const double theta = std::min(radial * std::atan(t), 1.553343);
        const double ux = radial > 1e-6 ? sx / radial : 0.0, uy = radial > 1e-6 ? sy / radial : 0.0;
        ray.direction = normalized(std::sin(theta) * (ux * f.axes[0] + uy * f.axes[1]) +
                                   std::cos(theta) * f.axes[2]);
        return ray;
    }
    case Projection::reverse:
        offset_x = sx * f.scale;
        offset_y = sy * f.scale;
        local_x = -offset_x / reverse_depth;
        local_y = -offset_y / reverse_depth;
        break;
    case Projection::morph: {
        const double m = std::clamp(lens.morph, 0.0, 2.0);
        const double parallel = smoothstep(0.0, 1.0, m), reverse = smoothstep(1.0, 2.0, m);
        const double per_screen = t * (1.0 - parallel) - f.scale * reverse / reverse_depth;
        offset_x = sx * f.scale * parallel;
        offset_y = sy * f.scale * parallel;
        local_x = sx * per_screen;
        local_y = sy * per_screen;
        break;
    }
    }
    ray.origin = ray.origin + offset_x * f.axes[0] + offset_y * f.axes[1];
    ray.direction = normalized(local_x * f.axes[0] + local_y * f.axes[1] + f.axes[2]);
    return ray;
}

// The ray of lens.glsl's camera_sample through a point of the image: the screen [-1, 1]
// vertically, x scaled by the aspect ratio, then the radial distortion.
Ray image_ray(const ViewState& state, int width, int height, const ScreenPoint& point) {
    width = std::max(width, 1);
    height = std::max(height, 1);
    const double sx = (2.0 * point.x - 1.0) * width / height, sy = 2.0 * point.y - 1.0;
    const double distortion = 1.0 + state.lens.distortion * (sx * sx + sy * sy) * 0.18;
    Ray ray = lens_ray(state, sx * distortion, sy * distortion);
    ray.pixel_angle = 2.0 * std::tan(degrees_to_radians(0.5 * state.raymarch.fov)) / height;
    return ray;
}

} // namespace

std::optional<Vec4> surface_point_at(const ViewState& state, int width, int height,
                                     const ScreenPoint& point) {
    if (state.slice_dim != 3 || state.formula == Formula::surface) return std::nullopt;
    ViewState view = state;
    view.raymarch.refine = HitRefine::bisect;
    const RayHit hit = march(view, image_ray(view, width, height, point));
    if (!hit.hit ||
        std::sqrt(dot(hit.point - eye_position(state), hit.point - eye_position(state))) <
            k_least_view * eye_distance(state))
        return std::nullopt;
    return hit.point;
}

std::optional<double> focus_distance_at(const ViewState& state, int width, int height,
                                        const ScreenPoint& point) {
    if (state.slice_dim != 3 || state.formula == Formula::surface) return std::nullopt;
    const Ray ray = image_ray(state, width, height, point);
    const Frame& f = state.frame;
    const RayHit hit = march(state, ray);
    double t = hit.hit ? hit.t : -1.0;
    if (const double floor_t = intersect_floor(state, ray);
        floor_t >= 0.0 && (t < 0.0 || floor_t < t))
        t = floor_t;
    if (t < 0.0) return std::nullopt;
    // The lens focuses on the plane focus_distance along the view axis from the ray's start;
    // kept within the field's range.
    return std::min(t * dot(ray.direction, f.axes[2]), 1e3);
}

bool apply_autofocus(ViewState& state, int width, int height) {
    Lens& lens = state.lens;
    if (!lens.autofocus || !lens.depth_of_field) return false;
    const auto focus = focus_distance_at(state, width, height, lens.focus_point);
    // Unchanged, it must stay untouched: a new focus restarts the viewer's accumulation.
    if (!focus || *focus == lens.focus_distance) return false;
    lens.focus_distance = *focus;
    return true;
}

double shadow_visibility(const ViewState& state, const Vec4& point, const Vec4& normal) {
    constexpr double k_shadowed = 0.2;
    const Raymarch& r = state.raymarch;
    const Fractal fractal(state);
    const Vec4 to_light = state.light.position - point;
    const double light_distance = std::sqrt(dot(to_light, to_light));
    if (light_distance < 1e-5) return 1.0;
    const Vec4 direction = (1.0 / light_distance) * to_light;
    const Vec4 origin = point + r.shadow_bias * normal;
    // As Jan: the segment ends one bias short of the light (his divider clipping), and the
    // march stops one more bias short of that.
    const double length = std::max(light_distance - r.shadow_bias, 0.0);
    const int limit = std::min(state.max_iterations, std::min(r.shading_iterations, 96));
    const bool use_distance = r.march == MarchStep::distance;
    const int steps = use_distance ? std::clamp(r.shadow_steps, 64, 192) : r.shadow_steps;
    const double base_step = length / steps;
    double travel = base_step;
    for (int i = 0; i < steps && travel < length - r.shadow_bias; ++i) {
        const Vec4 q = origin + travel * direction;
        if (use_distance) {
            const OrbitSample orbit = fractal.orbit(q, limit);
            const double estimate = orbit.distance;
            if (orbit.escape < 0 || estimate <= std::max(0.001, 0.5 * r.shadow_bias))
                return k_shadowed;
            travel += std::min(std::clamp(0.35 * estimate, 0.00025, 0.25), length - travel);
        } else {
            const int escape = fractal.escape(q, limit);
            if (escape < 0) return k_shadowed;
            travel += std::max(base_step, std::min(0.12, 3.0 / (escape + 75.0)));
        }
    }
    return 1.0;
}

} // namespace mj
