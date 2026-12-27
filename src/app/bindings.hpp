#pragma once

// Key and mouse bindings: the names in settings.json (core/settings.hpp) turned into SDL key
// codes, scancodes and buttons, and the lookups the event loop makes. Built when settings
// change, so that a key press or a frame only compares a few integers.

#include "core/actions.hpp"
#include "core/settings.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>

#include <array>
#include <bitset>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mj {

using ActionSet = std::bitset<k_action_count>;

inline bool has(const ActionSet& set, Action action) {
    return set.test(static_cast<size_t>(action));
}
inline void add(ActionSet& set, Action action) {
    set.set(static_cast<size_t>(action));
}

// Ctrl, Shift, Alt and GUI, either side: SDL_KMOD_CTRL etc. (Num, Caps and Mode are dropped.)
SDL_Keymod plain_modifiers(SDL_Keymod mod);

// A key with the modifiers it needs. Actions bound by physical key match the scancode, the
// others the key code (whose scancode is looked up when bindings are built, for "held").
struct KeyChord {
    SDL_Keycode key = SDLK_UNKNOWN;
    SDL_Scancode scancode = SDL_SCANCODE_UNKNOWN;
    SDL_Keymod mods = SDL_KMOD_NONE; // plain_modifiers
    bool operator==(const KeyChord&) const = default;
};

// "Ctrl+O", "Shift+1", "Left Shift", "Keypad +", "Ctrl++"; modifiers Ctrl, Shift, Alt and GUI
// (also Control, Cmd, Super, Win, Meta), case-insensitive.
Result<KeyChord> parse_key(std::string_view name, bool physical);
// The canonical name: modifiers in the order Ctrl, Shift, Alt, GUI, then SDL's key name.
std::string key_name(const KeyChord& chord, bool physical);
// A key press as a binding: the key and the modifiers held, apart from the key itself.
KeyChord key_chord(const SDL_KeyboardEvent& event, bool physical);

inline constexpr Uint8 k_wheel = 0; // ButtonChord::button for the wheel
struct ButtonChord {
    Uint8 button = SDL_BUTTON_LEFT; // SDL_BUTTON_*, or k_wheel
    SDL_Keymod mods = SDL_KMOD_NONE;
    Uint8 with = 0; // another button that must be held (SDL_BUTTON_*), 0: none
    bool operator==(const ButtonChord&) const = default;
};
// "Left", "Middle", "Right", "X1", "X2", "Wheel", with modifiers as keys and at most one
// other button: "Shift+Left", "Middle+Wheel".
Result<ButtonChord> parse_button(std::string_view name);
std::string button_name(const ButtonChord& chord);

class Bindings {
public:
    Bindings() : Bindings(Settings{}) {}
    // Names that do not parse are left out and described in `problems`.
    explicit Bindings(const Settings& settings, std::vector<std::string>* problems = nullptr);

    // The actions a key press fires: of the bindings of this key whose modifiers are all held,
    // those with the most modifiers.
    ActionSet pressed(const SDL_KeyboardEvent& event) const;
    // The held actions whose keys (and their modifiers) are down; `keys` is indexed by
    // scancode, as SDL_GetKeyboardState().
    ActionSet held(const bool* keys, SDL_Keymod mod) const;
    // Whether any key of `action` is down, whatever else is (Shift in a Ctrl+Shift+drag; other
    // face keys, for a diagonal).
    bool is_down(Action action, const bool* keys) const;
    // What a drag with `button` (or the wheel) does with these modifiers and other buttons
    // (SDL_MouseButtonFlags) held, and whether Ctrl is held beyond what the binding asks for:
    // then it does so 10x finer.
    struct Grip {
        Manipulator manipulator;
        bool fine;
        bool plain; // the binding names no modifier and no other button
    };
    std::optional<Grip> grip(Uint8 button, SDL_Keymod mod, SDL_MouseButtonFlags buttons) const;
    // Whether a turn of the wheel goes to the dial (core/dial.hpp) that has it: the plain wheel
    // whatever it is bound to, and zooming in any form; not Middle+Wheel or the like bound to
    // something else.
    bool wheel_turns_dial(SDL_Keymod mod, SDL_MouseButtonFlags buttons) const;
    std::optional<Manipulator> manipulator(Uint8 button, SDL_Keymod mod,
                                           SDL_MouseButtonFlags buttons) const;

    // The names of an action's keys or a manipulator's buttons, for the help ("R, Home").
    const std::string& keys_text(Action action) const {
        return key_text_[static_cast<size_t>(action)];
    }
    const std::string& buttons_text(Manipulator manipulator) const {
        return button_text_[static_cast<size_t>(manipulator)];
    }

private:
    std::array<std::vector<KeyChord>, k_action_count> keys_;
    std::array<std::vector<ButtonChord>, k_manipulator_count> buttons_;
    std::array<std::string, k_action_count> key_text_;
    std::array<std::string, k_manipulator_count> button_text_;
};

} // namespace mj
