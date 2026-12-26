#pragma once

// The viewer's actions and mouse manipulators, described once: their names in settings.json,
// what the help shows, and their default keys and buttons (core/settings.hpp has presets with
// the layout before them, Jan's own mouse and others). Adding an action is one line in
// MJ_ACTIONS plus what it does in the app (app/main.cpp, app/controls.cpp); the settings file, the
// bindings, the overlay's settings tab and the generated help follow from the table.
//
// The defaults follow four rules (DESIGN.md, "Controls"): the left hand moves, the arrows turn;
// Shift (the action `fourth`) means the 4th dimension; Ctrl with the mouse is 10x finer; and a
// console command without a value gives the wheel to it (a dial, core/dial.hpp).
//
// Kinds:
//   held      active while a key is held, checked every frame; by physical key (scancode),
//             so movement stays where it is on QWERTZ and AZERTY keyboards
//   pressed   fires on a key press, by the key's meaning on the current layout (keycode)
//   physical  fires on a key press, by physical key
//
// Key names are SDL's (SDL_GetKeyName, SDL_GetScancodeName for held and physical keys), with
// modifiers in front: "Ctrl+O", "Shift+1", "Left Shift". A press fires the bindings whose
// modifiers are all held, and of those only the ones with the most modifiers: with "R" and
// "Ctrl+R" bound, Ctrl+R fires only the latter, Shift+R the former.

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string_view>

namespace mj {

enum class ActionKind : std::uint8_t { held, pressed, physical };

// X(name, kind, description, default keys...). From overlay on, actions without default keys:
// commands and buttons reach them, and the presets of the layout before bind them.
#define MJ_ACTIONS(X)                                                                              \
    X(move_right, held, "move right (axis 0)", "D")                                                \
    X(move_left, held, "move left", "A")                                                           \
    X(go_forward, held, "move forward (axis 2; 2D: up in the picture, axis 1)", "W")               \
    X(go_back, held, "move back (2D: down in the picture)", "S")                                   \
    X(go_up, held, "move up (axis 1; 2D: out of the picture, axis 2)", "Space")                    \
    X(go_down, held, "move down (2D: back along axis 2)", "C")                                     \
    X(fourth, held,                                                                                \
      "with it: forward/back (2D: up/down) and turning go into the 4th dimension, axis 3",         \
      "Left Shift", "Right Shift")                                                                 \
    X(turn_left, held, "turn left (plane 02; 4th: plane 03)", "Left")                              \
    X(turn_right, held, "turn right", "Right")                                                     \
    X(turn_up, held, "turn up (plane 12; 4th: plane 13)", "Up")                                    \
    X(turn_down, held, "turn down", "Down")                                                        \
    X(roll_left, held, "roll left (plane 01; 4th: plane 23)", "Q")                                 \
    X(roll_right, held, "roll right", "E")                                                         \
    X(faster, pressed, "move and turn faster", "+", "=", "Keypad +")                               \
    X(slower, pressed, "move and turn slower", "-", "Keypad -")                                    \
    X(mouse_look, pressed, "fly / orbit (3D): the mouse turns the view about the eye; Esc leaves", \
      "M")                                                                                         \
    X(undo, pressed, "undo the last change of the view", "Ctrl+Z")                                 \
    X(dial, pressed, "the wheel to the last dial, or the next one (a command without a value)",    \
      "Tab")                                                                                       \
    X(reset, pressed, "back to the view in the state file", "R", "Home")                           \
    X(console, pressed, "type a command (opens this panel at its console)", "Return")              \
    X(overlay_anywhere, physical, "this panel on/off, also while typing in it", "`")               \
    X(fullscreen, pressed, "fullscreen", "F11")                                                    \
    X(screenshot, pressed, "screenshot next to the state file", "F12")                             \
    X(export_image, pressed, "export a large image: the panel's section, again starts it",         \
      "Shift+F12")                                                                                 \
    X(export_video, pressed, "export the path as a video: the panel's section, again starts it")   \
    X(open, pressed, "open a state, path or PNG", "Ctrl+O")                                        \
    X(save, pressed, "save the state file", "Ctrl+S")                                              \
    X(reload, pressed, "reload the state file", "Ctrl+R")                                          \
    X(reload_code, pressed, "reload the C++ code (hot-reload builds)", "F5")                       \
    X(keyframe, pressed, "append a keyframe to <state>.path.json", "K")                            \
    X(play, pressed, "play / pause that path", "P")                                                \
    X(path_restart, pressed, "path open: restart", "R")                                            \
    X(path_back, pressed, "path open: 1 s back", ",")                                              \
    X(path_forward, pressed, "path open: 1 s forward", ".")                                        \
    X(path_back_frame, pressed, "path open: one frame back", "Shift+,")                            \
    X(path_forward_frame, pressed, "path open: one frame forward", "Shift+.")                      \
    X(path_leave, pressed, "path open: leave it", "Escape")                                        \
    X(overlay, pressed, "this panel on/off")                                                       \
    X(autofocus, pressed, "depth of field, focused on the autofocus point (3D; command: focus)")   \
    X(autofocus_lock, pressed,                                                                     \
      "autofocus lock: the focus follows the view (3D; command: focus lock)")                      \
    X(approach, pressed, "approach on/off: moving stops before the set (3D; command: approach)")   \
    X(upright, pressed, "upright on/off: world +y stays up, no roll (3D; command: upright)")       \
    X(carry_light, held, "carry the light in front of the eye (3D; command: light carry)")         \
    X(face_cut, pressed, "face the fixed cut, straight on (3D)")                                   \
    X(move_up, held, "move along axis 1, in 2D too")                                               \
    X(move_down, held, "move back along axis 1")                                                   \
    X(move_forward, held, "move along axis 2, in 2D too")                                          \
    X(move_back, held, "move back along axis 2")                                                   \
    X(move_4d_plus, held, "move along axis 3")                                                     \
    X(move_4d_minus, held, "move back along axis 3")                                               \
    X(rotate_xy, pressed, "rotate a step in plane 01")                                             \
    X(rotate_xy_back, pressed, "rotate back in plane 01")                                          \
    X(rotate_xz, pressed, "rotate a step in plane 02")                                             \
    X(rotate_xz_back, pressed, "rotate back in plane 02")                                          \
    X(rotate_xw, pressed, "rotate a step in plane 03")                                             \
    X(rotate_xw_back, pressed, "rotate back in plane 03")                                          \
    X(rotate_yz, pressed, "rotate a step in plane 12")                                             \
    X(rotate_yz_back, pressed, "rotate back in plane 12")                                          \
    X(rotate_yw, pressed, "rotate a step in plane 13")                                             \
    X(rotate_yw_back, pressed, "rotate back in plane 13")                                          \
    X(rotate_zw, pressed, "rotate a step in plane 23")                                             \
    X(rotate_zw_back, pressed, "rotate back in plane 23")                                          \
    X(face_x, pressed, "face +x (held together: the diagonal; command: look)")                     \
    X(face_y, pressed, "face +y")                                                                  \
    X(face_z, pressed, "face +z")                                                                  \
    X(face_w, pressed, "face +w")                                                                  \
    X(face_x_minus, pressed, "face -x")                                                            \
    X(face_y_minus, pressed, "face -y")                                                            \
    X(face_z_minus, pressed, "face -z")                                                            \
    X(face_w_minus, pressed, "face -w")

// Mouse buttons ("Left", "Middle", "Right", "X1", "X2", "Wheel") and what a drag or a turn of
// the wheel with them does. Modifiers are written as for keys, and may include one other
// button held down ("Middle+Wheel"). A button with modifiers that no binding names falls back
// to its binding with the most of them, as keys do: so Shift+drag is the drag, which turns into
// the 4th dimension (`fourth`) if it is a turning one (orbit, 2D tilt, flying), and Ctrl+drag and
// Ctrl+wheel are the plain ones 10x finer, unless a binding names Ctrl.
// X(name, description, default buttons...)
#define MJ_MANIPULATORS(X)                                                                         \
    X(orbit, "drag: 3D orbit (turn the view); 2D pan", "Left")                                     \
    X(tilt, "drag: 2D turn the slice out of its plane; 3D pan", "Right")                           \
    X(pan, "drag: pan (3D: moves the centre in its plane)", "Middle")                              \
    X(zoom, "wheel / drag up: 2D zoom (wheel: about the cursor); 3D dolly to the centre", "Wheel") \
    X(zoom_to_mouse, "wheel / drag up: zoom towards the point under the cursor")                   \
    X(roll, "drag: roll about the view axis, following the angle around the middle")               \
    X(rotate_4d_y, "wheel / drag up: rotate in plane 13, y into w (Jan's wheel)")                  \
    X(rotate_4d_x, "wheel / drag right: rotate in plane 03, x into w")                             \
    X(look, "click: start flying (3D); drag (2D): pan")                                            \
    X(light, "held: carry the light in front of the eye; double click: put it there (3D)")

#define MJ_ENUM_ENTRY(name, ...) name,
enum class Action : std::uint8_t { MJ_ACTIONS(MJ_ENUM_ENTRY) count };
enum class Manipulator : std::uint8_t { MJ_MANIPULATORS(MJ_ENUM_ENTRY) count };
#undef MJ_ENUM_ENTRY

inline constexpr std::size_t k_action_count = static_cast<std::size_t>(Action::count);
inline constexpr std::size_t k_manipulator_count = static_cast<std::size_t>(Manipulator::count);

// At most this many default keys per action.
inline constexpr std::size_t k_max_default_keys = 3;

struct ActionInfo {
    std::string_view name;
    ActionKind kind;
    std::string_view description;
    std::array<std::string_view, k_max_default_keys> defaults{};
};

struct ManipulatorInfo {
    std::string_view name;
    std::string_view description;
    std::array<std::string_view, k_max_default_keys> defaults{};
};

#define MJ_ACTION_INFO(name, kind, description, ...)                                               \
    ActionInfo{#name, ActionKind::kind, description, {__VA_ARGS__}},
#define MJ_MANIPULATOR_INFO(name, description, ...)                                                \
    ManipulatorInfo{#name, description, {__VA_ARGS__}},
inline constexpr ActionInfo k_actions[] = {MJ_ACTIONS(MJ_ACTION_INFO)};
inline constexpr ManipulatorInfo k_manipulators[] = {MJ_MANIPULATORS(MJ_MANIPULATOR_INFO)};
#undef MJ_ACTION_INFO
#undef MJ_MANIPULATOR_INFO

constexpr const ActionInfo& info(Action action) {
    return k_actions[static_cast<std::size_t>(action)];
}
constexpr const ManipulatorInfo& info(Manipulator manipulator) {
    return k_manipulators[static_cast<std::size_t>(manipulator)];
}

} // namespace mj
