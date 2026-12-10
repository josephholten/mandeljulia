#pragma once

// The overlay's edit section for the complex function view (formula "surface"): the
// expressions z(u) and w(u), target coordinates, domain, colouring and the slice band.
// Called from inside the overlay window; returns true if the user edited `state`. A broken
// expression is kept as typed; the renderer keeps drawing the last good one and reports it.

#include "core/state.hpp"

namespace mj {

bool edit_function(ViewState& state);

} // namespace mj
