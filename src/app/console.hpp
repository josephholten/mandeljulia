#pragma once

// The overlay's console tab: commands on the state in mjrender's --set syntax (KEY=VALUE),
// with history and Tab completion of keys, and the log of everything mj reports through
// SDL_Log (errors, warnings, information).
//
//   set KEY VALUE, set KEY=VALUE   change a field (VALUE is JSON; a bare word is a string)
//   get [KEY]                      a field or object in that syntax; without KEY, every
//                                  field that differs from the defaults
//   reset KEY, reset all           back to the default
//   save, png                      the overlay's two buttons
//   focus                          autofocus, as F
//   focus lock                     the autofocus lock on or off, as Shift+F
//   mesh [N] [stl|ply] [Nms]       the quick tab's mesh export, at N^3 voxels
//   mesh cancel
//   export [WxH] [ssN] [fit|fill] [jan], export cancel   the quick tab's image export
//   export video [...], export video cancel             its video export (not on the web)
//   clear, help

#include "app/overlay.hpp"
#include "core/state.hpp"

namespace mj {

// Routes SDL's log output through the console as well. Call once, before anything logs.
void install_console_log();
// Gives SDL its own output back (hot reload, before this code is unloaded).
void uninstall_console_log();

// Errors and warnings logged since the console tab was last shown.
int unseen_console_problems();

// Draws the tab. Returns true if a command changed `state`; `requests` gets save, png, focus
// and mesh, the latter starting from `mesh`.
bool draw_console(ViewState& state, OverlayRequests& requests, const MeshExportOptions& mesh);

} // namespace mj
