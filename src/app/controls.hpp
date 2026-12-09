#pragma once

// Keyboard and mouse navigation, modelled on Jan's MandelJulia bindings so the same keys keep
// their meaning between the 2D slice and the 3D view. All motion is in the frame's own axes:
// 0 right, 1 up, 2 forward, 3 the fourth direction. Turning pivots about the view centre in 2D
// and about the eye in 3D (Jan's camera turns in place).
//
//   A/D, Space/C, W/S, E/Q   move along local axes 0, 1, 2, 3 (held; speed scales with zoom)
//   +/-                      movement speed
//   arrows                   turn: left/right in plane 0-2, up/down in plane 1-2 (held)
//   1-6 (Shift reverses)     rotate in local plane 01 02 03 12 13 23 by a fixed step
//   F1-F4                    face +x, +y, +z, +w; held together: the diagonal
//   R                        back to the view in the state file
//   mouse drag / wheel       2D: pan / zoom about the cursor; 3D: orbit / dolly about the
//                            focus point frame.origin (Jan's wheel rotates instead)
//   right/middle/Shift drag  pan (3D: in the focus plane)
//   L (held, 3D)             carry the light 1.5 in front of the eye (main.cpp; Jan: right
//                            mouse button)

#include "core/state.hpp"

#include <SDL3/SDL_keyboard.h>

namespace mj {

struct Controls {
    double move_speed = 0.5; // view heights per second
};

// Continuous motion from held keys. `keys` is SDL_GetKeyboardState().
void apply_held_keys(ViewState& state, const Controls& controls, const bool* keys, double dt);

// One-shot keys. Returns true if the key was handled. R restores `home`, the frame in the
// state file.
bool handle_navigation_key(ViewState& state, const Frame& home, Controls& controls, SDL_Keycode key,
                           SDL_Keymod mod, const bool* keys);

// 3D mouse drag: orbit about the focus point by the given angles (radians; right, down).
void orbit(Frame& frame, double right, double down);

} // namespace mj
