#pragma once

// Two navigation aids of Jan's MandelJulia.py for the 3D view, as pure functions of the
// state; the viewer switches them on in settings.json ("navigation") and app/controls.cpp
// applies them. Both are off by default, as in Jan's program.
//
// Approach (Jan: Shift held while moving): a movement of the eye stops just before the first
// point of the set along it, so the camera never flies into the set. The probe is the CPU
// march of core/formulas.hpp, at the state's full iterations and steps; the floor and the
// light are no obstacles.
//
// Upright (Jan's WORLD_UP_LOCK): the view keeps world +y (Im z0, Jan's world Y) up. Turning
// yaws about world up and pitches about the view's right axis, short of looking straight up
// or down, and the view never rolls: axis 0 stays horizontal. In 4D the correction is a roll,
// a rotation in the plane of axes 0 and 1 only, so axes 2 and 3 and the slice's hyperplane
// stay as they are: a rotation into the fourth axis is never undone, only the picture turns
// to keep up up (Jan's lock instead projects the camera back into xyz).

#include "core/so4.hpp"
#include "core/state.hpp"

#include <numbers>
#include <optional>

namespace mj {

// --- approach ------------------------------------------------------------------------------

// The eye of a 3D view: frame.origin - d axes[2], d = scale / tan(fov / 2) (see Frame).
Vec4 eye_position(const ViewState& state);

// Jan's clamp: a travel of `travel` towards a hit at distance `hit` stops `clearance` =
// max(2 step, 0.001 hit) before it, and never goes backwards. `step` is raymarch.step.
double approach_travel(double travel, double hit, double step);

// The distance from `from` along the unit vector `direction` to the set as drawn (after
// place_section), or nothing: a miss, a start inside the set (Jan's probe then lets the camera
// move), a hit beyond 0.999 max_distance, a 2D view or a function. The hit is bisected
// whatever raymarch.refine says: an unrefined hit lies up to a march step past the surface,
// more than the clearance.
std::optional<double> probe_set(const ViewState& state, const Vec4& from, const Vec4& direction);

// The share (0 to 1) of a movement of the eye by `offset` that stops before the set.
double approach_share(const ViewState& state, const Vec4& offset);

// A 3D zoom by `factor` about the slice point (u, v) (Frame::zoom; (0, 0): the dolly to
// frame.origin) moves the eye by 1 - factor of its way to that point. Returns the factor that
// stops it before the set.
double approach_zoom(const ViewState& state, double factor, double u, double v);

// --- upright -------------------------------------------------------------------------------

inline constexpr Vec4 k_world_up{0.0, 1.0, 0.0, 0.0};
// Pitch stops this short of world up and down, where yaw would turn into roll.
inline constexpr double k_max_elevation = 89.0 * std::numbers::pi / 180.0;

// Removes the roll: turns axes 0 and 1 in their plane so that axis 0 has no world-up part.
// Axis 1 ends on the side of world up it was on (by the smaller turn), so a rotation into the
// fourth axis that carries world up through the slice never flips the picture; `force_up`
// turns it to +up (straightening a view, as Jan's lock does). Unchanged where world up is
// perpendicular to both (looking straight up or down, or up along axis 3).
Mat4 level_roll(const Mat4& axes, bool force_up = false);

// The level frame of `axes` after level_roll: axes 1 and 2 turned in their plane so that axis
// 1 points (most nearly) up and axis 2 is horizontal; axes 0 and 3 unchanged. What upright
// movement uses: W/S stay level, Space/C go straight up and down. Nothing where world up has
// no part in that plane.
std::optional<Mat4> level_frame(const Mat4& axes);

// The elevation of axis 2 above the horizontal, in the plane of axes 1 and 2 (after
// level_roll): what pitch changes and k_max_elevation limits.
double elevation(const Mat4& axes);

// Turns as rotate_local(rotate_local(axes, 0, 2, yaw), 1, 2, pitch) does, upright: yaw about
// world up, pitch about axis 0, the elevation kept within k_max_elevation (a view beyond it
// may only come back), and the roll removed. Where world up has no part in the plane of axes
// 1 and 2, the plain turn.
Mat4 turn_upright(const Mat4& axes, double yaw, double pitch);

} // namespace mj
