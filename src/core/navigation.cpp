#include "core/navigation.hpp"

#include "core/formulas.hpp"

#include <algorithm>
#include <cmath>

namespace mj {
namespace {

// Below this, world up counts as perpendicular to a plane of axes.
constexpr double k_degenerate = 1e-9;
// cut_across: the eye stays if the plane is at least this share of the eye's distance to the centre
// before it.
constexpr double k_least_before_cut = 0.1;

double length(const Vec4& v) {
    return std::sqrt(dot(v, v));
}

// After level_roll: world up, turned to the side axis 1 is on, has the parts v1 and v2 along
// axes 1 and 2 (v1 >= 0), and rho = hypot(v1, v2).
struct Level {
    Mat4 axes;
    double v1, v2, rho;
};

Level level(const Mat4& axes) {
    Level l{level_roll(axes), 0.0, 0.0, 0.0};
    const double u1 = dot(l.axes[1], k_world_up), side = u1 < 0.0 ? -1.0 : 1.0;
    l.v1 = side * u1;
    l.v2 = side * dot(l.axes[2], k_world_up);
    l.rho = std::hypot(l.v1, l.v2);
    return l;
}

} // namespace

double eye_distance(const ViewState& state) {
    return state.frame.scale / std::tan(0.5 * state.raymarch.fov * std::numbers::pi / 180.0);
}

void set_axes(ViewState& state, const Mat4& axes, Pivot pivot) {
    Frame& frame = state.frame;
    if (state.slice_dim == 3 && pivot == Pivot::eye)
        frame.move(eye_distance(state) * (axes[2] - frame.axes[2]));
    frame.axes = axes;
}

bool turn_view(ViewState& state, const Turn& turn, const Steering& steering) {
    const bool upright = steering.upright && state.slice_dim == 3;
    Mat4 axes = state.frame.axes;
    const auto rotate = [&](int i, int j, double angle) {
        if (angle != 0.0) axes = rotate_local(axes, i, j, -angle);
    };
    if (upright) {
        if (turn.yaw != 0.0 || turn.pitch != 0.0) axes = turn_upright(axes, -turn.yaw, -turn.pitch);
    } else {
        rotate(0, 2, turn.yaw);
        rotate(1, 2, turn.pitch);
        rotate(0, 1, turn.roll);
    }
    if (turn.yaw4 != 0.0 || turn.pitch4 != 0.0 || turn.roll4 != 0.0) {
        rotate(0, 3, turn.yaw4);
        rotate(1, 3, turn.pitch4);
        rotate(2, 3, turn.roll4);
        if (upright) axes = level_roll(axes);
    }
    set_axes(state, axes, steering.pivot);
    return !(upright && turn.roll != 0.0);
}

void set_eye_distance(ViewState& state, double distance) {
    const double ratio = distance / eye_distance(state);
    state.frame.scale *= ratio;
    Divider& d = state.divider;
    if (d.follow_camera) d.depth = std::min(d.depth / ratio, 1e3);
}

Mat4 turned_toward(const Mat4& axes, const Vec4& target) {
    const Vec4 forward = axes[2];
    const double c = dot(forward, target);
    if (c < -1.0 + 1e-12) return rotate_local(axes, 0, 2, std::numbers::pi); // about face
    Mat4 turned = axes;
    const Vec4 sum = forward + target;
    for (Vec4& v : turned)
        v = v + (-dot(v, sum) / (1.0 + c)) * sum + (2.0 * dot(v, forward)) * target;
    return orthonormality_error(turned) > 1e-12 ? orthonormalize(turned) : turned;
}

bool centre_on_surface(ViewState& state) {
    const Projection projection = state.lens.projection;
    if (projection != Projection::perspective && projection != Projection::curvilinear)
        return false;
    const auto hit = probe_set(state, eye_position(state), state.frame.axes[2]);
    const double before = eye_distance(state);
    if (!hit || *hit < k_least_view * before) return false;
    const double least = before * k_min_3d_scale / state.frame.scale;
    set_eye_distance(state, std::max(*hit, least));
    state.frame.move((eye_distance(state) - before) * state.frame.axes[2]);
    return true;
}

Vec4 eye_position(const ViewState& state) {
    return to_vec4(state.frame.origin) + (-eye_distance(state)) * state.frame.axes[2];
}

double approach_travel(double travel, double hit, double step) {
    const double clearance = std::max(2.0 * step, 0.001 * hit);
    return std::min(travel, std::max(0.0, hit - clearance));
}

std::optional<double> probe_set(const ViewState& state, const Vec4& from, const Vec4& direction) {
    if (state.slice_dim != 3 || state.formula == Formula::surface) return std::nullopt;
    ViewState view = state;
    place_section(view);
    view.raymarch.refine = HitRefine::bisect;
    // pixel_angle 0: the bisection runs all its steps, to about a thousandth of a march step.
    const RayHit hit = march(view, Ray{from, direction, 0.0});
    if (!hit.hit || hit.t <= 0.0 || hit.t >= 0.999 * view.raymarch.max_distance)
        return std::nullopt;
    return hit.t;
}

double approach_share(const ViewState& state, const Vec4& offset) {
    const double travel = length(offset);
    if (travel <= 0.0) return 1.0;
    const auto hit = probe_set(state, eye_position(state), (1.0 / travel) * offset);
    if (!hit) return 1.0;
    return approach_travel(travel, *hit, state.raymarch.step) / travel;
}

double approach_zoom(const ViewState& state, double factor, double u, double v) {
    const Frame& f = state.frame;
    const Vec4 way =
        (f.scale * u) * f.axes[0] + (f.scale * v) * f.axes[1] + eye_distance(state) * f.axes[2];
    return 1.0 - approach_share(state, (1.0 - factor) * way) * (1.0 - factor);
}

Mat4 level_roll(const Mat4& axes, bool force_up) {
    const double u0 = dot(axes[0], k_world_up), u1 = dot(axes[1], k_world_up);
    const double n = std::hypot(u0, u1);
    if (n < k_degenerate) return axes;
    const double side = force_up || u1 >= 0.0 ? 1.0 : -1.0;
    const double c = side * u1 / n, s = side * u0 / n;
    Mat4 result = axes;
    result[0] = c * axes[0] - s * axes[1];
    result[1] = s * axes[0] + c * axes[1];
    return result;
}

std::optional<Mat4> level_frame(const Mat4& axes) {
    const Level l = level(axes);
    if (l.rho < k_degenerate) return std::nullopt;
    return rotate_local(l.axes, 1, 2, std::atan2(l.v2, l.v1));
}

double elevation(const Mat4& axes) {
    const Level l = level(axes);
    return l.rho < k_degenerate ? 0.0 : std::atan2(l.v2, l.v1);
}

Mat4 turn_upright(const Mat4& axes, double yaw, double pitch) {
    const Level l = level(axes);
    if (l.rho < k_degenerate)
        return level_roll(rotate_local(rotate_local(axes, 0, 2, yaw), 1, 2, pitch));
    // axes = level * G12(-elevation). Yaw turns the level frame in the plane of its axes 0
    // and 2, which keeps its axis 1, world up within the slice; pitch then tilts it back.
    const double up = std::atan2(l.v2, l.v1);
    const Mat4 level_axes = rotate_local(l.axes, 1, 2, up);
    const double tilt = -up;
    const double limited =
        std::clamp(tilt + pitch, std::min(-k_max_elevation, tilt), std::max(k_max_elevation, tilt));
    return rotate_local(rotate_local(level_axes, 0, 2, yaw), 1, 2, limited);
}

Vec4 kept_direction(const Divider& divider) {
    const double n = length(divider.normal);
    const double sign = divider.keep_positive ? 1.0 : -1.0;
    return n > 1e-5 ? (sign / n) * divider.normal : Vec4{0.0, sign, 0.0, 0.0};
}

double slice_part(const Frame& frame, const Vec4& direction) {
    const double out = dot(direction, frame.axes[3]);
    return std::sqrt(std::max(0.0, dot(direction, direction) - out * out));
}

void show_julia(ViewState& state, const Point4& point, double scale) {
    state.slice_dim = 2;
    state.frame.origin = {Decimal(0.0), Decimal(0.0), point[2], point[3]};
    state.frame.axes = identity4();
    state.frame.scale = scale;
}

void show_mandelbrot(ViewState& state, const Point4& point, double scale) {
    state.slice_dim = 2;
    state.frame.origin = {Decimal(0.0), Decimal(0.0), point[2], point[3]};
    state.frame.axes = Frame{}.axes;
    state.frame.scale = scale;
}

void show_mandelbrot_cut(ViewState& state) {
    show_mandelbrot(state, {Decimal(0.0), Decimal(0.0), Decimal(-0.5), Decimal(0.0)}, 1.4);
    state.slice_dim = 3;
    Divider& d = state.divider;
    d.enabled = true;
    d.follow_camera = false;
    d.keep_positive = true;
    d.point = {0.0, 0.0, 0.0, 0.0};
    d.normal = {1.0, 0.0, 0.0, 0.0};
    d.face = CutFace::flat;
}

Divider parameter_plane_cut(const ViewState& state) {
    const Frame& frame = state.frame;
    const Vec4 origin = to_vec4(frame.origin);
    Divider d = state.divider;
    d.enabled = true;
    d.follow_camera = false;
    d.keep_positive = true;
    d.face = CutFace::flat;
    d.point = {0.0, 0.0, origin[2], origin[3]};
    // In the z0 plane and perpendicular to axes[3].
    Vec4 normal{frame.axes[3][1], -frame.axes[3][0], 0.0, 0.0};
    if (length(normal) < k_degenerate) normal = {frame.axes[2][0], frame.axes[2][1], 0.0, 0.0};
    if (length(normal) < k_degenerate) normal = {1.0, 0.0, 0.0, 0.0};
    const double side = dot(normal, frame.axes[2]) < 0.0 ? -1.0 : 1.0;
    d.normal = (side / length(normal)) * normal;
    return d;
}

std::optional<Frame> facing_cut(const ViewState& state) {
    const Divider& d = state.divider;
    Frame frame = state.frame;
    const Vec4 kept = kept_direction(d);
    const double part = slice_part(frame, kept);
    if (state.slice_dim != 3 || part < k_min_slice_part) return std::nullopt;
    const Vec4 target = (1.0 / part) * (kept + (-dot(kept, frame.axes[3])) * frame.axes[3]);
    const Vec4 out = frame.axes[3];
    frame.axes = turned_toward(frame.axes, target);
    frame.axes[3] = out; // perpendicular to both: the slice stays, bit for bit
    // Onto the plane, along the view: dot(target, kept) = part.
    const double side = dot(to_vec4(frame.origin) - d.point, kept);
    frame.move((-side / part) * target);
    return frame;
}

bool cut_across(ViewState& state, int axis, double position, const Steering& steering) {
    const size_t k = static_cast<size_t>(axis);
    ViewState next = state;
    Divider& d = next.divider;
    d.enabled = true;
    d.follow_camera = false;
    d.point = d.normal = {0.0, 0.0, 0.0, 0.0};
    d.point[k] = position;
    d.normal[k] = 1.0;
    const double reach = eye_distance(state);
    double beyond = position - eye_position(state)[k];
    if (std::abs(beyond) < k_degenerate * reach) beyond = 0.0; // the eye is on the plane
    const double ahead = state.frame.axes[2][k];
    d.keep_positive = beyond != 0.0 ? beyond > 0.0 : ahead > -k_degenerate;
    const auto facing = facing_cut(next);
    if (!facing) return false;
    const double part = slice_part(state.frame, d.normal);
    if (steering.pivot == Pivot::eye && std::abs(beyond) / part >= k_least_before_cut * reach)
        set_axes(next, facing->axes, Pivot::eye);
    else
        next.frame = *facing;
    if (steering.upright) next.frame.axes = level_roll(next.frame.axes, true);
    state = std::move(next);
    return true;
}

std::optional<double> cut_position(const Divider& divider, int axis) {
    const size_t k = static_cast<size_t>(axis);
    if (!divider.enabled || divider.follow_camera) return std::nullopt;
    // kept_direction has the renderer's normal, a degenerate one too.
    if (std::abs(kept_direction(divider)[k]) < 1.0 - 1e-12) return std::nullopt;
    return divider.point[k];
}

} // namespace mj
