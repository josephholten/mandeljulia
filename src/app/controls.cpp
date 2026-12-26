#include "app/controls.hpp"

#include "core/navigation.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace mj {
namespace {

// Jan's defaults: ROTATION_SPEED, KEY_ROTATION_ANGLE, SPEED_FACTOR, MIN/MAX_MOVE_SPEED.
constexpr double k_turn_speed = 1.0;     // radians per second
constexpr double k_rotation_step = 0.15; // radians per key press
constexpr double k_speed_factor = 1.25;
constexpr double k_min_speed = 0.01;
constexpr double k_max_speed = 20.0;

struct Move {
    Action plus, minus;
    int axis;
};

constexpr Move k_moves[] = {
    {Action::move_right, Action::move_left, 0},
    {Action::move_up, Action::move_down, 1},
    {Action::move_forward, Action::move_back, 2},
    {Action::move_4d_plus, Action::move_4d_minus, 3},
};

// Rotations by a fixed step, forwards and back, in the planes 01 02 03 12 13 23.
struct Rotation {
    Action forward, back;
    int a, b;
};

constexpr Rotation k_rotations[] = {
    {Action::rotate_xy, Action::rotate_xy_back, 0, 1},
    {Action::rotate_xz, Action::rotate_xz_back, 0, 2},
    {Action::rotate_xw, Action::rotate_xw_back, 0, 3},
    {Action::rotate_yz, Action::rotate_yz_back, 1, 2},
    {Action::rotate_yw, Action::rotate_yw_back, 1, 3},
    {Action::rotate_zw, Action::rotate_zw_back, 2, 3},
};

// The faces: along a world axis, forwards (F1-F4) and backwards (Shift).
constexpr Action k_faces[4][2] = {
    {Action::face_x, Action::face_x_minus},
    {Action::face_y, Action::face_y_minus},
    {Action::face_z, Action::face_z_minus},
    {Action::face_w, Action::face_w_minus},
};

double tan_half_fov(const ViewState& state) {
    return std::tan(0.5 * state.raymarch.fov * std::numbers::pi / 180.0);
}

// Replace the axes, pivoting about the eye in 3D and about the view centre in 2D.
void turn_to(ViewState& state, const Mat4& axes) {
    Frame& frame = state.frame;
    const double eye_distance = state.slice_dim == 3 ? frame.scale / tan_half_fov(state) : 0.0;
    frame.move(eye_distance * (axes[2] - frame.axes[2]));
    frame.axes = axes;
}

// Turn by `yaw` in plane 0-2, then by `pitch` in plane 1-2, pivoting as turn_to does; upright:
// about world up (core/navigation.hpp).
void turn_by(ViewState& state, double yaw, double pitch, bool upright) {
    if (upright) return turn_to(state, turn_upright(state.frame.axes, yaw, pitch));
    Mat4 axes = state.frame.axes;
    if (yaw != 0.0) axes = rotate_local(axes, 0, 2, yaw);
    if (pitch != 0.0) axes = rotate_local(axes, 1, 2, pitch);
    turn_to(state, axes);
}

} // namespace

Movement apply_held_actions(ViewState& state, const Controls& controls, const ActionSet& held,
                            double dt) {
    Frame& frame = state.frame;
    const bool upright = controls.upright && state.slice_dim == 3;
    const double step = 2.0 * frame.scale * controls.move_speed * dt;
    Vec4 directions{}; // along local axes 0-3
    bool moving = false;
    for (const Move& move : k_moves) {
        directions[move.axis] =
            (has(held, move.plus) ? 1.0 : 0.0) - (has(held, move.minus) ? 1.0 : 0.0);
        moving |= directions[move.axis] != 0.0;
    }
    Movement movement = moving ? Movement::free : Movement::none;
    if (moving) {
        Mat4 axes = frame.axes;
        if (upright) { // W/S stay level, Space/C go straight up and down
            frame.axes = level_roll(frame.axes);
            axes = level_frame(frame.axes).value_or(frame.axes);
        }
        Vec4 offset{};
        for (int axis = 0; axis < 4; ++axis)
            if (directions[axis] != 0.0) offset = offset + (directions[axis] * step) * axes[axis];
        if (controls.approach && state.slice_dim == 3) {
            const double share = approach_share(state, offset);
            if (share < 1.0) movement = Movement::stopped;
            offset = share * offset;
        }
        frame.move(offset);
    }
    const double angle = k_turn_speed * dt;
    if (has(held, Action::turn_left)) turn_by(state, angle, 0.0, upright);
    if (has(held, Action::turn_right)) turn_by(state, -angle, 0.0, upright);
    if (has(held, Action::turn_up)) turn_by(state, 0.0, angle, upright);
    if (has(held, Action::turn_down)) turn_by(state, 0.0, -angle, upright);
    return movement;
}

bool handle_navigation(ViewState& state, const Frame& home, Controls& controls,
                       const ActionSet& fired, const Bindings& bindings, const bool* keys) {
    bool handled = false;
    const bool upright = controls.upright && state.slice_dim == 3;
    for (const Rotation& r : k_rotations)
        for (const bool back : {false, true})
            if (has(fired, back ? r.back : r.forward)) {
                const double angle = back ? -k_rotation_step : k_rotation_step;
                handled = true;
                if (!upright) {
                    turn_to(state, rotate_local(state.frame.axes, r.a, r.b, angle));
                } else if (r.b == 2) { // planes 02 and 12: yaw and pitch
                    turn_by(state, r.a == 0 ? angle : 0.0, r.a == 1 ? angle : 0.0, true);
                } else if (r.b == 3) { // into the fourth axis, then upright again
                    turn_to(state, rotate_local(state.frame.axes, r.a, r.b, angle));
                    state.frame.axes = level_roll(state.frame.axes);
                } // plane 01 is a roll
            }
    for (int face = 0; face < 4; ++face)
        for (const bool minus : {false, true}) {
            if (!has(fired, k_faces[face][minus])) continue;
            // Chords: every face key held right now contributes its axis, backwards if its
            // backward binding is down (which, with Shift, its forward one is too).
            Vec4 direction{};
            for (int axis = 0; axis < 4; ++axis) {
                if (!keys) break;
                if (bindings.is_down(k_faces[axis][1], keys))
                    direction[axis] = -1.0;
                else if (bindings.is_down(k_faces[axis][0], keys))
                    direction[axis] = 1.0;
            }
            direction[face] = minus ? -1.0 : 1.0;
            turn_to(state, looking_toward(direction));
            if (upright) state.frame.axes = level_roll(state.frame.axes, true);
            handled = true;
        }
    if (has(fired, Action::face_cut)) {
        // Unlike the faces, about the cut and within the slice (core/navigation.hpp).
        if (const auto frame = facing_cut(state); frame && !state.divider.follow_camera) {
            state.frame = *frame;
            if (upright) state.frame.axes = level_roll(state.frame.axes, true);
        }
        handled = true;
    }
    if (has(fired, Action::faster)) {
        controls.move_speed = std::min(controls.move_speed * k_speed_factor, k_max_speed);
        handled = true;
    }
    if (has(fired, Action::slower)) {
        controls.move_speed = std::max(controls.move_speed / k_speed_factor, k_min_speed);
        handled = true;
    }
    if (has(fired, Action::reset)) {
        state.frame = home;
        handled = true;
    }
    return handled;
}

void turn(ViewState& state, double right, double down, bool upright) {
    // Jan's rotate_yaw(-dx * s), rotate_pitch(dy * s): his rotation4 is mj's givens.
    if (upright && state.slice_dim == 3)
        return turn_to(state, turn_upright(state.frame.axes, -right, down));
    turn_to(state, rotate_local(rotate_local(state.frame.axes, 0, 2, -right), 1, 2, down));
}

void rotate_view(ViewState& state, int i, int j, double angle, bool upright) {
    turn_to(state, rotate_local(state.frame.axes, i, j, angle));
    // A roll, which keeps axis 2 and so the eye.
    if (upright && state.slice_dim == 3) state.frame.axes = level_roll(state.frame.axes);
}

void orbit(Frame& frame, double right, double down, bool upright) {
    // Grab-the-object feel: dragging right turns the view direction towards -axis 0 seen from
    // the object, so the eye swings left; the focus point stays put.
    frame.axes = upright ? turn_upright(frame.axes, -right, down)
                         : rotate_local(rotate_local(frame.axes, 0, 2, -right), 1, 2, down);
}

void roll(Frame& frame, double angle) {
    // Axis 0 turning towards axis 1 turns the picture the other way.
    frame.axes = rotate_local(frame.axes, 0, 1, -angle);
}

void set_slice(ViewState& state, int slice_dim) {
    if (slice_dim == 3 && state.slice_dim != 3)
        state.frame.scale = std::max(state.frame.scale, k_min_3d_scale);
    state.slice_dim = slice_dim;
}

Plane classic_plane(const Frame& frame) {
    // Both slice axes inside the plane of world coordinates i and i + 1.
    const auto spans = [&](int i) {
        for (int axis = 0; axis < 2; ++axis) {
            const Vec4& a = frame.axes[axis];
            if (a[i] * a[i] + a[i + 1] * a[i + 1] < 1.0 - 1e-9) return false;
        }
        return true;
    };
    return spans(2) ? Plane::mandelbrot : spans(0) ? Plane::julia : Plane::other;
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

double axis_offset(const Frame& frame, int axis) {
    return dot(to_vec4(frame.origin), frame.axes[axis]);
}

void set_axis_offset(Frame& frame, int axis, double offset) {
    frame.move((offset - axis_offset(frame, axis)) * frame.axes[axis]);
}

} // namespace mj
