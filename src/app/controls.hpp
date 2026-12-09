#pragma once

// Keyboard and mouse navigation, modelled on Jan's MandelJulia bindings so the same keys keep
// their meaning between the 2D slice and (later) the 3D view. All motion is in the frame's own
// axes: 0 right, 1 up, 2 forward, 3 the fourth direction.
//
//   A/D, Space/C, W/S, E/Q   move along local axes 0, 1, 2, 3 (held; speed scales with zoom)
//   +/-                      movement speed
//   arrows                   turn: left/right in plane 0-2, up/down in plane 1-2 (held)
//   1-6 (Shift reverses)     rotate in local plane 01 02 03 12 13 23 by a fixed step
//   F1-F4                    face +x, +y, +z, +w; held together: the diagonal
//   R                        reset the view
//   mouse drag / wheel       pan / zoom about the cursor (2D only; Jan's wheel rotates)

#include "core/state.hpp"

#include <SDL3/SDL_keyboard.h>

namespace mj {

struct Controls {
    double move_speed = 0.5; // view heights per second
};

// Continuous motion from held keys. `keys` is SDL_GetKeyboardState().
void apply_held_keys(Frame& frame, const Controls& controls, const bool* keys, double dt);

// One-shot keys. Returns true if the key was handled.
bool handle_navigation_key(Frame& frame, Controls& controls, SDL_Keycode key, SDL_Keymod mod,
                           const bool* keys);

} // namespace mj
