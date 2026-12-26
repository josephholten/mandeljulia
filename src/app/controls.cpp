#include "app/controls.hpp"

#include "core/settings.hpp"

#include <algorithm>

namespace mj {
namespace {

// Jan's KEY_ROTATION_ANGLE and SPEED_FACTOR.
constexpr double k_rotation_step = 0.15; // radians per key press
constexpr double k_speed_factor = 1.25;

struct Move {
    Action plus, minus;
    int axis;
};

// Along the same axis in 2D and 3D.
constexpr Move k_moves[] = {
    {Action::move_right, Action::move_left, 0},
    {Action::move_up, Action::move_down, 1},
    {Action::move_forward, Action::move_back, 2},
    {Action::move_4d_plus, Action::move_4d_minus, 3},
};

// The left hand's W/S and Space/C: by what the picture shows, and with Shift the 4th dimension.
void add_steering(Vec4& directions, const ActionSet& held, int slice_dim) {
    const auto direction = [&](Action plus, Action minus) {
        return (has(held, plus) ? 1.0 : 0.0) - (has(held, minus) ? 1.0 : 0.0);
    };
    const double forward = direction(Action::go_forward, Action::go_back);
    const double up = direction(Action::go_up, Action::go_down);
    const bool fourth = has(held, Action::fourth);
    if (slice_dim == 3) {
        directions[fourth ? 3 : 2] += forward;
        directions[1] += up;
    } else {
        directions[1] += forward;
        directions[fourth ? 3 : 2] += up;
    }
}

// Rotations by a fixed step, forwards and back, in the planes 01 02 03 12 13 23.
struct Rotation {
    Action forward, back;
    double Turn::* angle;
};

constexpr Rotation k_rotations[] = {
    {Action::rotate_xy, Action::rotate_xy_back, &Turn::roll},
    {Action::rotate_xz, Action::rotate_xz_back, &Turn::yaw},
    {Action::rotate_xw, Action::rotate_xw_back, &Turn::yaw4},
    {Action::rotate_yz, Action::rotate_yz_back, &Turn::pitch},
    {Action::rotate_yw, Action::rotate_yw_back, &Turn::pitch4},
    {Action::rotate_zw, Action::rotate_zw_back, &Turn::roll4},
};

// The faces: along a world axis, forwards (F1-F4) and backwards (Shift).
constexpr Action k_faces[4][2] = {
    {Action::face_x, Action::face_x_minus},
    {Action::face_y, Action::face_y_minus},
    {Action::face_z, Action::face_z_minus},
    {Action::face_w, Action::face_w_minus},
};

} // namespace

Speeds Controls::speeds() const {
    return {std::clamp(speed.move * speed_factor, k_move_speeds.min, k_move_speeds.max),
            std::clamp(speed.turn * speed_factor, k_turn_speeds.min, k_turn_speeds.max)};
}

Movement apply_held_actions(ViewState& state, const Controls& controls, const ActionSet& held,
                            double dt) {
    Frame& frame = state.frame;
    const bool upright = controls.upright && state.slice_dim == 3;
    const Speeds speeds = controls.speeds();
    const double step = 2.0 * frame.scale * speeds.move * dt;
    Vec4 directions{}; // along local axes 0-3
    for (const Move& move : k_moves)
        directions[move.axis] =
            (has(held, move.plus) ? 1.0 : 0.0) - (has(held, move.minus) ? 1.0 : 0.0);
    add_steering(directions, held, state.slice_dim);
    bool moving = false;
    for (double& direction : directions) { // two keys for one axis are not twice as fast
        direction = std::clamp(direction, -1.0, 1.0);
        moving |= direction != 0.0;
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
    const double angle = speeds.turn * dt;
    const auto turned = [&](Action plus, Action minus) {
        return angle * ((has(held, plus) ? 1.0 : 0.0) - (has(held, minus) ? 1.0 : 0.0));
    };
    const double yaw = turned(Action::turn_right, Action::turn_left);
    const double pitch = turned(Action::turn_up, Action::turn_down);
    const double roll = turned(Action::roll_right, Action::roll_left);
    if (yaw != 0.0 || pitch != 0.0 || roll != 0.0) {
        Turn turn{yaw, pitch, roll};
        if (has(held, Action::fourth)) turn = {0.0, 0.0, 0.0, yaw, pitch, roll};
        turn_view(state, turn, controls.steering());
    }
    return movement;
}

bool handle_navigation(ViewState& state, const Frame& home, Controls& controls,
                       const ActionSet& fired, const Bindings& bindings, const bool* keys) {
    bool handled = false;
    const Steering steering = controls.steering();
    const bool upright = steering.upright && state.slice_dim == 3;
    for (const Rotation& r : k_rotations)
        for (const bool back : {false, true})
            if (has(fired, back ? r.back : r.forward)) {
                // A Turn goes the other way round its plane: Jan's keys turn axis a towards b.
                Turn turn;
                turn.*r.angle = back ? k_rotation_step : -k_rotation_step;
                turn_view(state, turn, steering);
                handled = true;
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
            const Mat4 axes = looking_toward(direction);
            set_axes(state, upright ? level_roll(axes, true) : axes, steering.pivot);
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
    if (has(fired, Action::faster) || has(fired, Action::slower)) {
        // Within what movement can do; turning stops at its own ends and comes back in step.
        const double wanted = controls.speed_factor *
                              (has(fired, Action::faster) ? k_speed_factor : 1.0 / k_speed_factor);
        controls.speed_factor = std::clamp(wanted, k_move_speeds.min / controls.speed.move,
                                           k_move_speeds.max / controls.speed.move);
        handled = true;
    }
    if (has(fired, Action::reset)) {
        state.frame = home;
        handled = true;
    }
    return handled;
}

void turn_by_mouse(ViewState& state, double right, double down, bool fourth,
                   const Steering& steering) {
    Turn turn{right, -down};
    if (fourth) turn = {0.0, 0.0, 0.0, right, -down};
    turn_view(state, turn, steering);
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
