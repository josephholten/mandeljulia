#pragma once

// The four world axes as a 3D view shows them, for the viewer's orientation axes
// (app/axes_widget.hpp): where each points on screen, which are nearer, which one the view
// looks along. Pure functions of the state.

#include "core/state.hpp"

#include <array>
#include <optional>
#include <string>

namespace mj {

// The unit vector along world axis `axis` (0 to 3) in the view.
struct AxisInView {
    int axis = 0;
    double x = 0.0, y = 0.0; // on screen: right and up
    double depth = 0.0;      // positive: away from the viewer
    double hidden = 0.0;     // along the direction the slice leaves out

    // Its length on screen, and in the slice.
    double length() const;
    double visible() const;
};

// Below this (10 degrees) an axis counts as pointing at or away from the viewer (length), or as
// wholly hidden (visible).
inline constexpr double k_vanishing_axis = 0.17;

// The four axes, the farthest tip first, so that drawing them in order puts nearer ones on top.
// They follow lens.projection: the isometric one looks along (1, 1, 1, 1) of the frame's axes,
// the oblique one shears the picture. Perspective and the others are as in the middle of the
// screen.
std::array<AxisInView, 4> axes_in_view(const ViewState& state);

// The world axis nearest to the view direction.
struct Facing {
    int axis = 0;
    double sign = 1.0;  // -1: looking along minus the axis
    double angle = 0.0; // between the two, in radians
};
// `previous`, the axis named last, stays until another is nearer by k_facing_margin, so that a
// view halfway between two does not flicker between their names.
Facing facing(const ViewState& state, std::optional<int> previous = std::nullopt);
inline constexpr double k_facing_margin = 0.035; // 2 degrees

// "facing +Re c, 23° off", or "facing -x" where the angle rounds to 0 degrees.
std::string facing_text(Formula formula, const Facing& facing);

} // namespace mj
