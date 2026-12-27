#pragma once

// The viewer's user settings (settings.json): key and mouse bindings, mouse sensitivity, the
// movement and turning speeds, the navigation aids, whether the overlay starts shown, the
// orientation axes, and what to open when no file is named. Not the view: that stays in state files
// and PNGs. The headless tools do not read settings.
//
// Precedence: the defaults below < the settings file < the command line. Missing keys keep
// their defaults, so a file can hold just what differs; unknown keys are reported and
// ignored. A file that does not parse is reported, the defaults are used, and the file is left
// alone until the user saves settings.
//
//   {
//     "layout": 2,
//     "keys": {"go_down": ["Left Shift"], "mouse_look": ["M"], ...},
//     "mouse": {"sensitivity": 1, "invert_y": false,
//               "buttons": {"orbit": ["Left"], "pan": ["Middle"], ...}},
//     "move_speed": 0.5, "turn_speed": 1,
//     "navigation": {"approach": false, "upright": false},
//     "overlay": true, "axes": true,
//     "start": ""
//   }
//
// "layout" says which defaults the file's bindings were written against. A file without it is from
// before the present ones (layout 1): see parse_settings.
//
// Where the file is (settings_location): --settings FILE, else $MJ_SETTINGS, else
// settings.json next to the executable if it exists (portable mode, the Windows zip), else
// the per-user file: $XDG_CONFIG_HOME/mj/settings.json (default ~/.config/mj/) on Linux and
// the BSDs, %APPDATA%\mj\settings.json on Windows, ~/Library/Application Support/mj/ on macOS.
// The web build keeps the same text in the browser's localStorage (app/web.hpp).

#include "core/actions.hpp"
#include "core/state.hpp"

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mj {

using KeyNames = std::array<std::vector<std::string>, k_action_count>;
using ButtonNames = std::array<std::vector<std::string>, k_manipulator_count>;

KeyNames default_keys();
ButtonNames default_buttons();
// The defaults of layout 1, Jan's keys (the preset "classic").
KeyNames classic_keys();
ButtonNames classic_buttons();
inline constexpr int k_settings_layout = 2;

struct SpeedRange {
    double min, max;
};
inline constexpr SpeedRange k_move_speeds{0.01, 20.0}; // view heights per second
inline constexpr SpeedRange k_turn_speeds{0.05, 4.0};  // radians per second

struct MouseSettings {
    double sensitivity = 1.0; // scales flying and the turning drags
    bool invert_y = false;    // flying: moving the mouse up looks down
    ButtonNames buttons = default_buttons();
    bool operator==(const MouseSettings&) const = default;
};

// The 3D view's navigation aids (core/navigation.hpp), off as in Jan's program.
struct NavigationSettings {
    bool approach = false; // movement stops before the set (Jan: Shift held while moving)
    bool upright = false;  // world +y stays up, the view never rolls (Jan's WORLD_UP_LOCK)
    bool operator==(const NavigationSettings&) const = default;
};

struct Settings {
    KeyNames keys = default_keys();
    MouseSettings mouse;
    double move_speed = 0.5; // view heights per second (k_move_speeds)
    double turn_speed = 1.0; // of the keys, radians per second (k_turn_speeds)
    NavigationSettings navigation;
    bool overlay = true; // the overlay starts shown (on narrow windows, phones, it never does)
    bool axes = true;    // the orientation axes in the corner of a 3D view (app/axes_widget.hpp)
    std::string start;   // opened when mj is started without a file: state, path, PNG, example
    bool operator==(const Settings&) const = default;
};

// One-click sets of bindings for the overlay. Each changes only bindings; sensitivity, speeds,
// navigation and the rest stay as they are.
//   mj         the defaults
//   classic    the defaults before them (layout 1): Jan's keys (E/Q along axis 3, 1-6 rotate, F1-F4
//              face the axes, F, G, U, L), Shift/Alt+wheel into 4D. The other presets build on it
//   jan        Jan's MandelJulia.py mouse: a left click starts mouse look, the wheel rotates
//              into the fourth dimension (with the middle button held: the other plane), the
//              right button carries the light and a double right click puts it in front
//   minecraft  Left Shift moves down (and nothing else: no Shift+drag pan), a left click
//              starts mouse look, the right button orbits, the middle one pans
//   paraview   ParaView's default 3D mouse mapping
enum class Preset { mj, classic, jan, minecraft, paraview };
inline constexpr std::string_view k_preset_names[] = {"mj", "classic", "Jan", "Minecraft",
                                                      "ParaView"};
void apply_preset(Settings& settings, Preset preset);

struct ParsedSettings {
    Settings settings;
    std::vector<std::string> unknown_keys; // ignored, e.g. "keys.fly"
    std::string note; // a file of layout 1: which of its bindings were kept, if any
};
// A file of layout 1 lists every binding, changed or not. One whose bindings are a preset of then
// other than the defaults keeps that preset. Otherwise bindings equal to that layout's defaults
// become the present defaults, the others are the user's and stay, and a present default gives
// way to them where they share a key or button.
// Errors (invalid JSON, a value of the wrong type) leave nothing applied.
Result<ParsedSettings> parse_settings(std::string_view json);
std::string to_json(const Settings& settings);
// nullopt: there is no such file.
std::optional<Result<ParsedSettings>> load_settings_file(const std::filesystem::path& file);

// --- where the file is -----------------------------------------------------------------------

enum class Platform { unix_like, windows, macos };

// What settings_location looks at, passed in so that tests can set it.
struct SettingsEnvironment {
    Platform platform = Platform::unix_like;
    std::filesystem::path command_line;   // --settings FILE
    std::string mj_settings;              // $MJ_SETTINGS
    std::filesystem::path executable_dir; // SDL_GetBasePath()
    std::string xdg_config_home, home, appdata;
    bool (*exists)(const std::filesystem::path&) = nullptr; // nullptr: std::filesystem::exists
};

struct SettingsLocation {
    std::filesystem::path file; // empty: none (no home directory)
    std::string_view source;    // "--settings", "MJ_SETTINGS", "portable", "user"
};

// A path from UTF-8 text (environment variables and SDL's paths are UTF-8, also on Windows).
std::filesystem::path utf8_path(std::string_view text);

// The file settings are read from and saved to; it need not exist yet.
SettingsLocation settings_location(const SettingsEnvironment& environment);

// Writes next to `file` and renames, creating its directory first.
Result<void> write_file_atomically(const std::filesystem::path& file, std::string_view text);

} // namespace mj
