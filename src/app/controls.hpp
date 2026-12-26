#pragma once

// Keyboard and mouse navigation, modelled on Jan's MandelJulia bindings so the same keys keep
// their meaning between the 2D slice and the 3D view. All motion is in the frame's own axes:
// 0 right, 1 up, 2 forward, 3 the fourth direction. Turning pivots about the view centre in 2D
// and about the eye in 3D (Jan's camera turns in place). The keys are bindings of the actions
// in core/actions.hpp (app/bindings.hpp, settings.json); by default:
//
//   A/D, Space/C, W/S, E/Q   move along local axes 0, 1, 2, 3 (held; speed scales with zoom)
//   +/-                      movement speed
//   arrows                   turn: left/right in plane 0-2, up/down in plane 1-2 (held)
//   1-6 (Shift reverses)     rotate in local plane 01 02 03 12 13 23 by a fixed step
//   F1-F4 (Shift reverses)   face +x, +y, +z, +w (-x, ...); held together: the diagonal
//   (no key)                 face the fixed cut straight on, within the slice (3D)
//   R                        back to the view in the state file
//   mouse drag / wheel       2D: pan / zoom about the cursor; 3D: orbit / dolly about the
//                            focus point frame.origin (Jan's wheel rotates instead)
//   right/middle/Shift drag  pan (3D: in the focus plane)
//   L (held, 3D)             carry the light 1.5 in front of the eye (main.cpp; Jan: right
//                            mouse button)
//   M (3D)                   mouse look: the mouse turns the view about the eye (main.cpp)
//   G, U (3D)                approach and upright on/off (main.cpp; core/navigation.hpp)
//
// Approach: in 3D, moving stops just before the set (Jan's Shift+movement). Upright: in 3D,
// world +y stays up (Jan's WORLD_UP_LOCK): the arrows, mouse look, orbiting and the keys 2 and
// 4 yaw about world up and pitch short of the poles, W/S stay level and Space/C go straight
// up and down, the key 1 and the roll manipulator do nothing, and every other rotation is
// followed by a roll that puts world up back up.

#include "app/bindings.hpp"
#include "core/state.hpp"

namespace mj {

struct Controls {
    double move_speed = 0.5; // view heights per second
    bool approach = false;   // settings.json "navigation"
    bool upright = false;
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

// Turn the view by the given angles (radians; right, down): about the eye in 3D, about the
// view centre in 2D, as the arrow keys do. Mouse look, as Jan's: yaw -dx, pitch dy.
void turn(ViewState& state, double right, double down, bool upright = false);

// Rotate the view in its plane of axes i and j (as the keys 1-6), pivoting as turn() does.
// The wheel's rotations into the fourth dimension (Jan's: planes 1-3 and 0-3). Upright (3D):
// then the roll that keeps world up up, which leaves axes 2 and 3 as the rotation put them.
void rotate_view(ViewState& state, int i, int j, double angle, bool upright = false);

// 3D mouse drag: orbit about the focus point by the given angles (radians; right, down).
void orbit(Frame& frame, double right, double down, bool upright = false);

// Roll by `angle` (radians, the picture turning counter-clockwise): a rotation in the plane of
// axes 0 and 1, about the view axis in 3D and the view centre in 2D.
void roll(Frame& frame, double angle);

// The overlay's view switches (no keys of their own).

// 2D or 3D slice through frame.origin: 2D shows the plane of axes 0 and 1 there, 3D looks at
// it along axis 2, showing the same region. A 2D scale too deep for the 3D view's floats is
// raised to k_min_3d_scale.
inline constexpr double k_min_3d_scale = 1e-3;
void set_slice(ViewState& state, int slice_dim);

// What a 2D view shows: the c plane (z0 fixed), the z0 plane (c fixed) or another plane.
enum class Plane { mandelbrot, julia, other };
Plane classic_plane(const Frame& frame);

// The filled Julia set of the c of `point` (its last two coordinates): the z0 plane centred
// on z0 = 0, with axes 2 and 3 along c, so W/S and E/Q morph it.
void show_julia(ViewState& state, const Point4& point, double scale = 1.5);
// The Mandelbrot set (c plane, z0 = 0) centred on the c of `point`.
void show_mandelbrot(ViewState& state, const Point4& point, double scale = 1.25);

// Position of frame.origin along axis `axis` (what W/S and E/Q change for axes 2 and 3).
double axis_offset(const Frame& frame, int axis);
void set_axis_offset(Frame& frame, int axis, double offset);

} // namespace mj
