#pragma once

// The console: a line of commands, run by the viewer, and the overlay's tab with the log of
// everything mj reports through SDL_Log (errors, warnings, information), history and Tab
// completion.
//
//   center, eye, look, turn, where, set, get, reset   the view (core/commands.hpp): NAME=VALUE,
//                                  and a name alone puts the wheel on it
//   undo                           as Ctrl+Z
//   approach [on|off], upright [on|off]   the 3D navigation aids (core/navigation.hpp)
//   light                          puts the light in front of the eye
//   light carry                    it rides along there, until the same again
//   focus                          depth of field, focused on the autofocus point
//   focus lock                     the autofocus lock on or off
//   save, png                      the overlay's two buttons
//   mesh [N] [stl|ply] [Nms]       the quick tab's mesh export, at N^3 voxels
//   mesh cancel
//   export [WxH] [ssN] [fit|fill] [jan], export cancel   the quick tab's image export
//   export video [...], export video cancel             its video export (not on the web)
//   clear, help [TOPIC]            core/help.hpp
//
// Lists of commands and settings (help, "set GROUP") are rows to click or tap: a group opens its
// list and a setting takes the wheel, by running the command that does it, which the log shows. A
// choice is set at once. The mark at the present choice is drawn from the view shown, so it
// follows the wheel, clicks and undo.
//
// Several commands on a line are separated by ; and an error stops there.

#include "app/overlay.hpp"
#include "core/commands.hpp"
#include "core/state.hpp"

namespace mj {

// Routes SDL's log output through the console as well. Call once, before anything logs.
void install_console_log();
// Gives SDL its own output back (hot reload, before this code is unloaded).
void uninstall_console_log();

// Errors and warnings logged since the console tab was last shown.
int unseen_console_problems();

// Draws the tab; a line entered goes into requests.command. `focus` puts the cursor into the
// input.
void draw_console(const ViewState& state, OverlayRequests& requests, bool focus);

// Shows a line entered.
void log_command(std::string_view line);
// Runs one command (split_commands) on the view and the speeds; what the viewer has to do for it
// goes into `requests`, a mesh export starting from `mesh`. False on an error, which is shown.
bool run_command(std::string_view command, ViewState& state, Speeds& speeds,
                 const Steering& steering, const MeshExportOptions& mesh,
                 OverlayRequests& requests);

} // namespace mj
