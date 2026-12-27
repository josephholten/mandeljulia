#pragma once

// Two navigation aids of Jan's MandelJulia.py for the 3D view, as pure functions of the
// state; the viewer switches them on in settings.json ("navigation") and app/controls.cpp
// applies them. Both are off by default, as in Jan's program. Below them, the fixed cut: the
// cut along the Mandelbrot set and the view straight at a cut's face; and first, turning, which
// every key, drag and command goes through.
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

// --- turning -------------------------------------------------------------------------------

// What a turn of a 3D view leaves in place: the centre, frame.origin (orbit), or the eye (fly).
// A 2D view turns about its centre.
enum class Pivot { centre, eye };

// How turns behave now.
struct Steering {
    Pivot pivot = Pivot::centre;
    bool upright = false; // see "upright" below; 3D only
};

// Angles in radians, each turning the second axis of its plane towards the first, which is
// right, up and (the E key) clockwise as seen by the viewer, so that the picture turns the
// other way. The last three are the first three with the hidden axis 3 in the place of one of
// the view's.
struct Turn {
    double yaw = 0.0;    // plane 02: look right
    double pitch = 0.0;  // plane 12: look up
    double roll = 0.0;   // plane 01
    double yaw4 = 0.0;   // plane 03
    double pitch4 = 0.0; // plane 13
    double roll4 = 0.0;  // plane 23
};

// Replaces the axes, keeping the pivot in place.
void set_axes(ViewState& state, const Mat4& axes, Pivot pivot);

// Turns by the angles in their order above. Upright: yaw and pitch about world up, no roll,
// and after a turn into the 4th dimension the roll that puts up back up. Returns false if a
// roll was dropped for that.
bool turn_view(ViewState& state, const Turn& turn, const Steering& steering);

// The distance from the eye to frame.origin in 3D: scale / tan(fov / 2) (see Frame).
double eye_distance(const ViewState& state);

// Moves the centre's distance from the eye by changing scale alone (so the eye moves, unless the
// caller places the centre); the depth of a cut that follows the camera, a multiple of that
// distance, is adjusted to stay where it is.
void set_eye_distance(ViewState& state, double distance);

// `axes` after the smallest turn that takes axis 2 to the unit vector `target`: what is
// perpendicular to both stays, so the slice does too if the target lies in it.
Mat4 turned_toward(const Mat4& axes, const Vec4& target);

// 3D views closer than this to the point looked at are too deep for the raymarcher's floats.
inline constexpr double k_min_3d_scale = 1e-3;

// An eye closer to the set than this times its distance to the centre is inside it, where every
// ray ends at once: there is no surface to look at.
inline constexpr double k_least_view = 1e-6;

// From flying to orbiting: puts the centre on the surface in the middle of the screen, the eye
// and with it the picture staying as they are (set_eye_distance). Only fog, which starts
// at the centre and thins out in units of scale, changes. Does nothing where the middle shows
// no surface, and for the projections whose picture depends on scale itself (all but
// perspective and curvilinear). Returns whether the centre moved.
bool centre_on_surface(ViewState& state);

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

// --- the fixed cut -------------------------------------------------------------------------
//
// The divider fixed in space (not follow_camera), seen from the 3D slice: the slice meets the
// cut's hyperplane in a plane, the cut face, unless the normal is perpendicular to the slice.

// The unit vector from the cut's plane into the kept side (a degenerate normal means +y, as
// for the renderer).
Vec4 kept_direction(const Divider& divider);

// The length of the part of the unit vector `direction` within the 3D slice (axes 0 to 2): 1
// in the slice, 0 perpendicular to it. Below k_min_slice_part the cut has no face in the
// slice: it keeps all of the slice or nothing of it.
double slice_part(const Frame& frame, const Vec4& direction);
inline constexpr double k_min_slice_part = 1e-3;

// The formulas on the world point (z0, c): the plane z0 = 0 is their parameter plane, which
// holds the Mandelbrot set (complex_pair), the Burning Ship or the Tricorn. (The R^4 formulas
// have their z0 or c in `fixed`, not in the world point.)
inline bool has_parameter_plane(Formula formula) {
    return formula == Formula::complex_pair || formula == Formula::burning_ship ||
           formula == Formula::tricorn;
}

// The two flat pictures of those formulas; only the slice and the frame change.
//
// The filled Julia set of the c of `point` (its last two coordinates): the z0 plane centred
// on z0 = 0, with axes 2 and 3 along c, so Space/C and Shift+Space/C morph it.
void show_julia(ViewState& state, const Point4& point, double scale = 1.5);
// The Mandelbrot set (c plane, z0 = 0) centred on the c of `point`.
void show_mandelbrot(ViewState& state, const Point4& point, double scale = 1.25);

// Both at once: the set in 3D over both c directions, cut at z0.re = 0, so that the cut face is
// the picture of show_mandelbrot. Sets the view and the divider (its face flat).
void show_mandelbrot_cut(ViewState& state);

// The divider as a fixed cut along the parameter plane: through z0 = 0 at the c looked at,
// with the normal the z0 direction that lies in the 3D slice, towards the side the view
// looks at, and the face flat. The cut face is then the slice's points with z0 parallel to
// the z0 part of axes[3]: the plane z0 = 0, the Mandelbrot set itself, where the slice
// passes through it (the default frame with the 4D offset 0; any slice whose axes[3] is a
// z0 direction and whose 4D offset is 0). Where axes[3] has no z0 part the slice holds the
// whole z0 plane and only a line of z0 = 0: the normal is then the z0 part of the view axis.
Divider parameter_plane_cut(const ViewState& state);

// The frame that looks straight at the fixed cut's face from the cut-away side: axes 0 to 2
// turned within the slice (axes[3] and so the slice stay) by the smallest turn that puts
// axis 2 along the kept direction's part in the slice, and the point looked at moved along
// it onto the cut's plane. Nothing where the cut has no face in the slice.
std::optional<Frame> facing_cut(const ViewState& state);

// The fixed cut at coordinate `axis` = `position`, seen from its cut-away side: what lies beyond
// the plane from the eye stays, and the view turns to the cut face by the smallest turn. Orbiting,
// the centre comes onto the face, as in facing_cut. Flying, the eye stays, unless it is so near
// the plane that it would see one colour; then as orbiting. The face's lighting is left alone.
// False, and nothing changed, where the slice has no part in that direction.
bool cut_across(ViewState& state, int axis, double position, const Steering& steering);

// The position along coordinate `axis` of the fixed cut across it; nothing without such a cut.
std::optional<double> cut_position(const Divider& divider, int axis);

} // namespace mj
