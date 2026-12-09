#include "app/controls.hpp"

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
    SDL_Scancode plus, minus;
    int axis;
};

constexpr Move k_moves[] = {
    {SDL_SCANCODE_D, SDL_SCANCODE_A, 0},
    {SDL_SCANCODE_SPACE, SDL_SCANCODE_C, 1},
    {SDL_SCANCODE_W, SDL_SCANCODE_S, 2},
    {SDL_SCANCODE_E, SDL_SCANCODE_Q, 3},
};

double tan_half_fov(const ViewState& state) {
    return std::tan(0.5 * state.raymarch.fov * std::numbers::pi / 180.0);
}

// Replace the axes, pivoting about the eye in 3D and about the view centre in 2D.
void turn_to(ViewState& state, const Mat4& axes) {
    Frame& frame = state.frame;
    const double eye_distance = state.slice_dim == 3 ? frame.scale / tan_half_fov(state) : 0.0;
    const Vec4 eye = frame.origin + (-eye_distance) * frame.axes[2];
    frame.axes = axes;
    frame.origin = eye + eye_distance * axes[2];
}

Frame home(const ViewState& state) {
    if (state.slice_dim != 3) return Frame{};
    // Jan's startup camera: at (0, 0, -3, 0) looking along +z at the origin.
    return {.origin = {}, .axes = identity4(), .scale = 3.0 * tan_half_fov(state)};
}

} // namespace

void apply_held_keys(ViewState& state, const Controls& controls, const bool* keys, double dt) {
    Frame& frame = state.frame;
    // Scancodes, not key codes: the same physical keys on QWERTZ/AZERTY layouts.
    const double step = 2.0 * frame.scale * controls.move_speed * dt;
    for (const Move& move : k_moves) {
        const double direction = (keys[move.plus] ? 1.0 : 0.0) - (keys[move.minus] ? 1.0 : 0.0);
        if (direction != 0.0)
            frame.origin = frame.origin + (direction * step) * frame.axes[move.axis];
    }
    const double turn = k_turn_speed * dt;
    if (keys[SDL_SCANCODE_LEFT]) turn_to(state, rotate_local(frame.axes, 0, 2, turn));
    if (keys[SDL_SCANCODE_RIGHT]) turn_to(state, rotate_local(frame.axes, 0, 2, -turn));
    if (keys[SDL_SCANCODE_UP]) turn_to(state, rotate_local(frame.axes, 1, 2, turn));
    if (keys[SDL_SCANCODE_DOWN]) turn_to(state, rotate_local(frame.axes, 1, 2, -turn));
}

bool handle_navigation_key(ViewState& state, Controls& controls, SDL_Keycode key, SDL_Keymod mod,
                           const bool* keys) {
    if (mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI)) return false;

    if (key >= SDLK_1 && key <= SDLK_6) {
        static constexpr int planes[6][2] = {{0, 1}, {0, 2}, {0, 3}, {1, 2}, {1, 3}, {2, 3}};
        const auto& plane = planes[key - SDLK_1];
        const double angle = (mod & SDL_KMOD_SHIFT) ? -k_rotation_step : k_rotation_step;
        turn_to(state, rotate_local(state.frame.axes, plane[0], plane[1], angle));
        return true;
    }
    if (key >= SDLK_F1 && key <= SDLK_F4) {
        // Chords: every F1-F4 key held right now contributes its axis.
        Vec4 direction{};
        for (int axis = 0; axis < 4; ++axis)
            if (keys[SDL_SCANCODE_F1 + axis]) direction[axis] = 1.0;
        direction[key - SDLK_F1] = 1.0;
        turn_to(state, looking_toward(direction));
        return true;
    }
    switch (key) {
    case SDLK_PLUS:
    case SDLK_EQUALS:
    case SDLK_KP_PLUS:
        controls.move_speed = std::min(controls.move_speed * k_speed_factor, k_max_speed);
        return true;
    case SDLK_MINUS:
    case SDLK_KP_MINUS:
        controls.move_speed = std::max(controls.move_speed / k_speed_factor, k_min_speed);
        return true;
    case SDLK_R:
    case SDLK_HOME:
        state.frame = home(state);
        return true;
    default:
        return false;
    }
}

void orbit(Frame& frame, double right, double down) {
    // Grab-the-object feel: dragging right turns the view direction towards -axis 0 seen from
    // the object, so the eye swings left; the focus point stays put.
    frame.axes = rotate_local(rotate_local(frame.axes, 0, 2, -right), 1, 2, down);
}

} // namespace mj
