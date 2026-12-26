#pragma once

// Keyboard and mouse navigation. All motion is in the frame's own axes: 0 right, 1 up, 2 forward,
// 3 the fourth direction. The keys are bindings of the actions in core/actions.hpp
// (app/bindings.hpp, settings.json). Four rules hold for the defaults:
//
//   1. The left hand moves, the arrows turn.
//   2. Shift means the 4th dimension, and nothing else.
//   3. Ctrl with the mouse is 10x finer; +/- set the speed of the keys.
//   4. A console command is NAME=VALUE; a name alone gives the wheel to it (core/dial.hpp).
//
//   W/S, A/D, Space/C        3D: forward (axis 2; Shift: 3), sideways (0), up (1)
//                            2D: up (1) and sideways (0) in the picture, out of it (2; Shift: 3)
//   Left/Right, Up/Down      turn in plane 02 (Shift: 03), 12 (13)
//   Q/E                      roll, plane 01 (23)
//   +/-                      speed of moving and turning
//   left, right, middle drag 2D: pan, turn the slice, pan; 3D: turn, pan, pan
//   wheel                    zoom (2D: about the cursor; 3D: dolly), or the active dial
//   M (3D)                   fly: the mouse turns the view about the eye, without a button
//
// Orbiting, every turn leaves the centre frame.origin in place; flying, the eye
// (core/navigation.hpp, Pivot). The preset "classic" and those built on it bind Jan's keys
// (E/Q along axis 3, 1-6 rotate by a step, F1-F4 face the axes) to actions that have no
// default keys.
//
// Approach: in 3D, moving stops just before the set (Jan's Shift+movement). Upright: in 3D,
// world +y stays up (Jan's WORLD_UP_LOCK): turns in the planes 02 and 12 yaw about world up and
// pitch short of the poles, W/S stay level and Space/C go straight up and down, rolls (plane
// 01) do nothing, and every other rotation is followed by a roll that puts world up back up.

#include "app/bindings.hpp"
#include "core/dial.hpp"
#include "core/navigation.hpp"
#include "core/state.hpp"

namespace mj {

struct Controls {
    Speeds speed;            // settings.json "move_speed", "turn_speed"
    double speed_factor = 1; // what +/- made of them
    bool approach = false;   // settings.json "navigation"
    bool upright = false;
    bool fly = false; // the mouse is captured and turns the view (main.cpp)

    // The speeds in effect, within their ranges.
    Speeds speeds() const;
    Steering steering() const { return {fly ? Pivot::eye : Pivot::centre, upright}; }
};

// Continuous motion from the held actions (moving and turning). Returns whether the view
// moved, and whether approach stopped it short of where it would have gone.
enum class Movement { none, free, stopped };
Movement apply_held_actions(ViewState& state, const Controls& controls, const ActionSet& held,
                            double dt);

// One-shot actions. Returns true if one was handled. Reset restores `home`, the frame in the
// state file. A face takes the other face keys held as a diagonal (`keys` is
// SDL_GetKeyboardState(); nullptr: none).
bool handle_navigation(ViewState& state, const Frame& home, Controls& controls,
                       const ActionSet& fired, const Bindings& bindings, const bool* keys);

// A turning drag or the flying mouse, by angles in radians (right, down), in the planes 02 and
// 12, or with `fourth` 03 and 13. Orbiting grabs the set: dragging right looks right about the
// centre, so the near side follows the pointer.
void turn_by_mouse(ViewState& state, double right, double down, bool fourth,
                   const Steering& steering);

// The overlay's view switches (no keys of their own).

// 2D or 3D slice through frame.origin: 2D shows the plane of axes 0 and 1 there, 3D looks at
// it along axis 2, showing the same region. A 2D scale too deep for the 3D view's floats is
// raised to k_min_3d_scale.
void set_slice(ViewState& state, int slice_dim);

// What a 2D view shows: the c plane (z0 fixed), the z0 plane (c fixed) or another plane.
enum class Plane { mandelbrot, julia, other };
Plane classic_plane(const Frame& frame);

// The filled Julia set of the c of `point` (its last two coordinates): the z0 plane centred
// on z0 = 0, with axes 2 and 3 along c, so Space/C and Shift+Space/C morph it.
void show_julia(ViewState& state, const Point4& point, double scale = 1.5);
// The Mandelbrot set (c plane, z0 = 0) centred on the c of `point`.
void show_mandelbrot(ViewState& state, const Point4& point, double scale = 1.25);

// Position of frame.origin along axis `axis` (what moving out of the slice changes).
double axis_offset(const Frame& frame, int axis);
void set_axis_offset(Frame& frame, int axis, double offset);

} // namespace mj
