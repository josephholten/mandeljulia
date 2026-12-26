#pragma once

// The viewer's settings (core/settings.hpp) as it runs: where they came from, what went
// wrong reading them, the bindings built from them, and saving. Natively the file of
// settings_location(); on the web the browser's localStorage.

#include "app/bindings.hpp"
#include "core/settings.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace mj {

// A binding the settings tab waits for: the next key press (or mouse button) replaces name
// `slot` of action (or manipulator) `index`, or is added to it (slot == k_add).
struct BindingCapture {
    static constexpr size_t k_add = static_cast<size_t>(-1);
    bool mouse = false;
    size_t index = 0;
    size_t slot = k_add;
};

struct UserSettings {
    Settings settings;
    Bindings bindings;
    std::filesystem::path file; // native: where they are read from and saved to; empty: nowhere
    std::string location;       // what the settings tab shows: the file or "browser storage"
    std::string error;    // the file does not load: defaults in use, not saved over until asked
    std::string problems; // unknown keys and names that are no key, one per line
    std::string note;     // what became of a file from before the present bindings
    std::string saved_message; // the last save's result
    // Per name of settings.keys[i] and settings.mouse.buttons[i]: empty, or what is wrong with
    // it or which other actions share its key ("also: reset").
    std::array<std::vector<std::string>, k_action_count> key_notes;
    std::array<std::vector<std::string>, k_manipulator_count> button_notes;
    std::optional<BindingCapture> capture;
    std::string capture_note; // after a capture: e.g. which other action has that key too
    struct Conflict {
        bool mouse;
        size_t index;
        std::string name; // as written there
    };
    std::vector<Conflict> capture_conflicts; // other bindings of the key just bound
};

// Ends a capture with the key or button pressed (as from key_chord), Esc cancelling a key
// capture: replaces or adds the name and notes which other bindings have it too. Returns
// whether the settings changed.
bool finish_key_capture(UserSettings& user, const SDL_KeyboardEvent& event);
bool finish_button_capture(UserSettings& user, const ButtonChord& chord);

// Reads the settings (from `environment`'s file, or natively from localStorage) into
// `user`; problems are logged. Missing settings are the defaults and nothing is written.
void load_user_settings(UserSettings& user, const SettingsEnvironment& environment);
// After `user.settings` changed: rebuilds the bindings and the notes, and saves unless the
// file did not load (`force` saves anyway, replacing it).
void settings_changed(UserSettings& user, bool force = false);
// Rebuilds the bindings and notes only.
void rebuild_bindings(UserSettings& user);

// The environment of this process: --settings (may be empty), $MJ_SETTINGS, the executable's
// directory, $XDG_CONFIG_HOME, $HOME, %APPDATA%.
SettingsEnvironment process_settings_environment(const std::filesystem::path& command_line);

} // namespace mj
