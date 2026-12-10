#pragma once

// The overlay's settings tab: where the settings live, presets, the mouse and start options,
// and every action's keys and every manipulator's buttons. A click on a key waits for the
// next key press to replace it (Esc cancels; main.cpp takes the press); a right click
// removes it. Keys shared with another action are shown in yellow, and after a capture
// the other actions can give theirs up with one click. Changes apply and are saved at once.

#include "app/overlay.hpp"
#include "app/user_settings.hpp"

namespace mj {

// Sets requests.settings_changed (or save_settings) when `user.settings` changed.
void draw_settings_tab(UserSettings& user, OverlayRequests& requests);

} // namespace mj
