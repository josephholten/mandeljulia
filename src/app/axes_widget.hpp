#pragma once

// The orientation axes in the bottom left corner of a 3D view, as in ParaView: the four world
// axes as the view shows them (core/axes_view.hpp), by name, and which one the view looks along.
// An axis is shorter the more it leans into the direction the slice leaves out; one wholly
// hidden is named below the others. A ring marks an axis along the view direction, with a dot
// where it points at the viewer and a cross where it points away (the tip and the feathers of
// an arrow).
//
// Drawn into ImGui's background list, behind the panel and without a window of its own: the
// mouse goes through to the view, and screenshots and exports, which draw the state alone, are
// without it.

#include "core/state.hpp"

namespace mj {

// Call it after the panel and the buttons, whose places it reads: it moves up above the
// on-screen controls and is left out where the panel or the buttons leave it no room (small
// windows). `bottom` is the height kept free at the bottom edge, in points. Nothing in 2D.
void draw_axes_widget(const ViewState& state, float bottom = 0.0f);

} // namespace mj
