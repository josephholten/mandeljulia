#include "app/bindings.hpp"

#include "core/compat.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <span>

namespace mj {
namespace {

struct ModifierName {
    std::string_view name;
    SDL_Keymod mod;
};
// The first name of each is the one written.
constexpr ModifierName k_modifier_names[] = {
    {"Ctrl", SDL_KMOD_CTRL}, {"Shift", SDL_KMOD_SHIFT},  {"Alt", SDL_KMOD_ALT},
    {"GUI", SDL_KMOD_GUI},   {"Control", SDL_KMOD_CTRL}, {"Option", SDL_KMOD_ALT},
    {"Cmd", SDL_KMOD_GUI},   {"Command", SDL_KMOD_GUI},  {"Super", SDL_KMOD_GUI},
    {"Win", SDL_KMOD_GUI},   {"Meta", SDL_KMOD_GUI},
};

constexpr std::string_view k_button_names[] = {"Wheel", "Left", "Middle", "Right", "X1", "X2"};

bool equal_ignoring_case(std::string_view a, std::string_view b) {
    return std::ranges::equal(a, b, [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) ==
               std::tolower(static_cast<unsigned char>(y));
    });
}

std::optional<SDL_Keymod> modifier_named(std::string_view name) {
    const auto found = std::ranges::find_if(
        k_modifier_names, [&](const ModifierName& m) { return equal_ignoring_case(m.name, name); });
    if (found == std::end(k_modifier_names)) return std::nullopt;
    return found->mod;
}

std::optional<Uint8> button_named(std::string_view name) {
    for (size_t i = 0; i < std::size(k_button_names); ++i)
        if (equal_ignoring_case(k_button_names[i], name)) return static_cast<Uint8>(i);
    return std::nullopt;
}

// Strips leading "Mod+" prefixes; the rest is the key. "Ctrl++" is Ctrl and "+".
Result<SDL_Keymod> take_modifiers(std::string_view& name) {
    SDL_Keymod mods = SDL_KMOD_NONE;
    for (;;) {
        const size_t plus = name.find('+');
        if (plus == 0 || plus == std::string_view::npos || plus + 1 == name.size()) return mods;
        const std::string_view prefix = name.substr(0, plus);
        const auto mod = modifier_named(prefix);
        if (!mod) {
            // A key whose name contains '+' ("Keypad +") has a space before it.
            if (prefix.find(' ') != std::string_view::npos) return mods;
            return mj::unexpected(Error{mj::format("unknown modifier \"{}\"", prefix)});
        }
        mods |= *mod;
        name.remove_prefix(plus + 1);
    }
}

// A key is one character (its key code, as SDL's printable key codes are) or SDL's name.
// SDL_GetKeyFromName would turn "+" into "=" on a US layout, where + is Shift+=, and "=" into
// "0" on a German one: key events carry the unshifted key, so neither would ever match.
SDL_Keycode key_from_name(const std::string& name) {
    const auto byte = [&](size_t i) { return static_cast<unsigned char>(name[i]); };
    const size_t length = byte(0) < 0x80 ? 1 : byte(0) >= 0xF0 ? 4 : byte(0) >= 0xE0 ? 3 : 2;
    if (name.size() == length && name != " ") {
        if (length == 1)
            return static_cast<SDL_Keycode>(std::tolower(byte(0))); // letters: lower case
        SDL_Keycode code = byte(0) & (0xFF >> (length + 1));
        for (size_t i = 1; i < length; ++i) code = (code << 6) | (byte(i) & 0x3F);
        return code;
    }
    return SDL_GetKeyFromName(name.c_str());
}

// The inverse of key_from_name: printable keys as their character (letters in upper case).
std::string name_of_key(SDL_Keycode key) {
    if (key > SDLK_SPACE && key < 0x80 && key != SDLK_DELETE)
        return std::string(1, static_cast<char>(std::toupper(static_cast<int>(key))));
    if (key >= 0x80 && key < 0x110000 && !(key & (SDLK_SCANCODE_MASK | SDLK_EXTENDED_MASK))) {
        std::string utf8;
        if (key < 0x800) {
            utf8 += static_cast<char>(0xC0 | (key >> 6));
        } else if (key < 0x10000) {
            utf8 += static_cast<char>(0xE0 | (key >> 12));
            utf8 += static_cast<char>(0x80 | ((key >> 6) & 0x3F));
        } else {
            utf8 += static_cast<char>(0xF0 | (key >> 18));
            utf8 += static_cast<char>(0x80 | ((key >> 12) & 0x3F));
            utf8 += static_cast<char>(0x80 | ((key >> 6) & 0x3F));
        }
        utf8 += static_cast<char>(0x80 | (key & 0x3F));
        return utf8;
    }
    return SDL_GetKeyName(key);
}

std::string modifier_prefix(SDL_Keymod mods) {
    std::string prefix;
    for (const ModifierName& m : std::span(k_modifier_names).first(4))
        if (mods & m.mod) prefix += mj::format("{}+", m.name);
    return prefix;
}

// The modifier a key is itself (Left Shift: Shift), so that pressing it alone is the bare key.
SDL_Keymod own_modifier(SDL_Scancode scancode) {
    switch (scancode) {
    case SDL_SCANCODE_LCTRL:
    case SDL_SCANCODE_RCTRL:
        return SDL_KMOD_CTRL;
    case SDL_SCANCODE_LSHIFT:
    case SDL_SCANCODE_RSHIFT:
        return SDL_KMOD_SHIFT;
    case SDL_SCANCODE_LALT:
    case SDL_SCANCODE_RALT:
        return SDL_KMOD_ALT;
    case SDL_SCANCODE_LGUI:
    case SDL_SCANCODE_RGUI:
        return SDL_KMOD_GUI;
    default:
        return SDL_KMOD_NONE;
    }
}

bool subset(SDL_Keymod needed, SDL_Keymod held) {
    return (needed & ~held) == 0;
}

int count(SDL_Keymod mods) {
    return std::popcount(static_cast<unsigned>(mods));
}

// Whether the left or right key of each modifier a chord needs is down.
bool modifiers_down(SDL_Keymod mods, const bool* keys) {
    const auto down = [&](SDL_Scancode left, SDL_Scancode right) {
        return keys[left] || keys[right];
    };
    return (!(mods & SDL_KMOD_CTRL) || down(SDL_SCANCODE_LCTRL, SDL_SCANCODE_RCTRL)) &&
           (!(mods & SDL_KMOD_SHIFT) || down(SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT)) &&
           (!(mods & SDL_KMOD_ALT) || down(SDL_SCANCODE_LALT, SDL_SCANCODE_RALT)) &&
           (!(mods & SDL_KMOD_GUI) || down(SDL_SCANCODE_LGUI, SDL_SCANCODE_RGUI));
}

bool physical(Action action) {
    return info(action).kind != ActionKind::pressed;
}

} // namespace

SDL_Keymod plain_modifiers(SDL_Keymod mod) {
    SDL_Keymod plain = SDL_KMOD_NONE;
    if (mod & SDL_KMOD_CTRL) plain |= SDL_KMOD_CTRL;
    if (mod & SDL_KMOD_SHIFT) plain |= SDL_KMOD_SHIFT;
    if (mod & SDL_KMOD_ALT) plain |= SDL_KMOD_ALT;
    if (mod & SDL_KMOD_GUI) plain |= SDL_KMOD_GUI;
    return plain;
}

Result<KeyChord> parse_key(std::string_view name, bool physical) {
    const std::string_view whole = name;
    auto mods = take_modifiers(name);
    if (!mods) return mj::unexpected(Error{mj::format("\"{}\": {}", whole, mods.error().message)});
    if (name.empty()) return mj::unexpected(Error{"empty key name"});
    const std::string key(name);
    KeyChord chord;
    chord.mods = *mods;
    if (physical) {
        chord.scancode = SDL_GetScancodeFromName(key.c_str());
        if (chord.scancode == SDL_SCANCODE_UNKNOWN) // a key's name on this layout
            chord.scancode = SDL_GetScancodeFromKey(key_from_name(key), nullptr);
        chord.key = SDL_GetKeyFromScancode(chord.scancode, SDL_KMOD_NONE, false);
    } else {
        chord.key = key_from_name(key);
        chord.scancode = SDL_GetScancodeFromKey(chord.key, nullptr);
    }
    if (physical ? chord.scancode == SDL_SCANCODE_UNKNOWN : chord.key == SDLK_UNKNOWN)
        return mj::unexpected(Error{mj::format("\"{}\": unknown key", whole)});
    return chord;
}

std::string key_name(const KeyChord& chord, bool physical) {
    return modifier_prefix(chord.mods) +
           (physical ? std::string(SDL_GetScancodeName(chord.scancode)) : name_of_key(chord.key));
}

KeyChord key_chord(const SDL_KeyboardEvent& event, bool physical) {
    KeyChord chord;
    chord.key = physical ? SDL_GetKeyFromScancode(event.scancode, SDL_KMOD_NONE, false) : event.key;
    chord.scancode = event.scancode;
    chord.mods = plain_modifiers(event.mod) & ~own_modifier(event.scancode);
    return chord;
}

Result<ButtonChord> parse_button(std::string_view name) {
    const std::string_view whole = name;
    ButtonChord chord;
    for (size_t plus; (plus = name.find('+')) != std::string_view::npos;) {
        const std::string_view prefix = name.substr(0, plus);
        if (const auto mod = modifier_named(prefix)) {
            chord.mods |= *mod;
        } else if (const auto with = button_named(prefix);
                   with && *with != k_wheel && !chord.with) {
            chord.with = *with;
        } else {
            return mj::unexpected(
                Error{mj::format("\"{}\": unknown modifier \"{}\"", whole, prefix)});
        }
        name.remove_prefix(plus + 1);
    }
    const auto button = button_named(name);
    if (!button || (chord.with && *button == chord.with))
        return mj::unexpected(Error{
            mj::format("\"{}\": unknown button (Left, Middle, Right, X1, X2 or Wheel)", whole)});
    chord.button = *button;
    return chord;
}

std::string button_name(const ButtonChord& chord) {
    const auto name = [](Uint8 button) {
        return std::string(button < std::size(k_button_names) ? k_button_names[button] : "?");
    };
    return modifier_prefix(chord.mods) + (chord.with ? name(chord.with) + "+" : "") +
           name(chord.button);
}

Bindings::Bindings(const Settings& settings, std::vector<std::string>* problems) {
    for (size_t i = 0; i < k_action_count; ++i) {
        const Action action = static_cast<Action>(i);
        for (const std::string& name : settings.keys[i]) {
            auto chord = parse_key(name, physical(action));
            if (!chord) {
                if (problems)
                    problems->push_back(
                        mj::format("keys.{}: {}", k_actions[i].name, chord.error().message));
                continue;
            }
            keys_[i].push_back(*chord);
            key_text_[i] += (key_text_[i].empty() ? "" : ", ") + key_name(*chord, physical(action));
        }
    }
    for (size_t i = 0; i < k_manipulator_count; ++i)
        for (const std::string& name : settings.mouse.buttons[i]) {
            auto chord = parse_button(name);
            if (!chord) {
                if (problems)
                    problems->push_back(mj::format("mouse.buttons.{}: {}", k_manipulators[i].name,
                                                   chord.error().message));
                continue;
            }
            buttons_[i].push_back(*chord);
            button_text_[i] += (button_text_[i].empty() ? "" : ", ") + button_name(*chord);
        }
}

ActionSet Bindings::pressed(const SDL_KeyboardEvent& event) const {
    const SDL_Keymod held = plain_modifiers(event.mod) & ~own_modifier(event.scancode);
    ActionSet fired;
    int best = -1;
    for (size_t i = 0; i < k_action_count; ++i) {
        const Action action = static_cast<Action>(i);
        if (info(action).kind == ActionKind::held) continue;
        for (const KeyChord& chord : keys_[i]) {
            const bool same_key =
                physical(action) ? chord.scancode == event.scancode : chord.key == event.key;
            if (!same_key || !subset(chord.mods, held)) continue;
            const int n = count(chord.mods);
            if (n > best) {
                fired.reset();
                best = n;
            }
            if (n == best) fired.set(i);
        }
    }
    return fired;
}

ActionSet Bindings::held(const bool* keys, SDL_Keymod mod) const {
    const SDL_Keymod plain = plain_modifiers(mod);
    // Ctrl, Alt or GUI held besides a chord's own modifiers make it a shortcut (Ctrl+S must not
    // also move back), unless that modifier key is itself bound to a held action (Minecraft's
    // Left Shift down). Shift alone does not block.
    SDL_Keymod blocking = SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI;
    for (size_t i = 0; i < k_action_count; ++i)
        if (k_actions[i].kind == ActionKind::held)
            for (const KeyChord& chord : keys_[i])
                blocking = static_cast<SDL_Keymod>(blocking & ~own_modifier(chord.scancode));
    ActionSet down;
    for (size_t i = 0; i < k_action_count; ++i) {
        if (k_actions[i].kind != ActionKind::held) continue;
        for (const KeyChord& chord : keys_[i])
            if (keys[chord.scancode] && subset(chord.mods, plain) &&
                (plain & ~chord.mods & blocking) == 0) {
                down.set(i);
                break;
            }
    }
    return down;
}

bool Bindings::is_down(Action action, const bool* keys) const {
    return std::ranges::any_of(keys_[static_cast<size_t>(action)], [&](const KeyChord& chord) {
        return chord.scancode != SDL_SCANCODE_UNKNOWN && keys[chord.scancode] &&
               modifiers_down(chord.mods, keys);
    });
}

std::optional<Bindings::Grip> Bindings::grip(Uint8 button, SDL_Keymod mod,
                                             SDL_MouseButtonFlags buttons) const {
    const SDL_Keymod held = plain_modifiers(mod);
    std::optional<Grip> found;
    int best = -1;
    for (size_t i = 0; i < k_manipulator_count; ++i)
        for (const ButtonChord& chord : buttons_[i]) {
            if (chord.button != button || !subset(chord.mods, held)) continue;
            if (chord.with && !(buttons & SDL_BUTTON_MASK(chord.with))) continue;
            const int n = count(chord.mods) + (chord.with ? 1 : 0);
            if (n > best) {
                best = n;
                found = Grip{static_cast<Manipulator>(i), (held & ~chord.mods & SDL_KMOD_CTRL) != 0,
                             n == 0};
            }
        }
    return found;
}

bool Bindings::wheel_turns_dial(SDL_Keymod mod, SDL_MouseButtonFlags buttons) const {
    const auto found = grip(k_wheel, mod, buttons);
    return !found || found->plain || found->manipulator == Manipulator::zoom ||
           found->manipulator == Manipulator::zoom_to_mouse;
}

std::optional<Manipulator> Bindings::manipulator(Uint8 button, SDL_Keymod mod,
                                                 SDL_MouseButtonFlags buttons) const {
    const auto found = grip(button, mod, buttons);
    return found ? std::optional(found->manipulator) : std::nullopt;
}

} // namespace mj
