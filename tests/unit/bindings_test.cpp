#include "app/bindings.hpp"

#include <doctest/doctest.h>

#include <array>

using namespace mj;

namespace {

SDL_KeyboardEvent press(SDL_Keycode key, SDL_Scancode scancode, SDL_Keymod mod = SDL_KMOD_NONE) {
    SDL_KeyboardEvent event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key = key;
    event.scancode = scancode;
    event.mod = mod;
    event.down = true;
    return event;
}

ActionSet only(std::initializer_list<Action> actions) {
    ActionSet set;
    for (const Action a : actions) add(set, a);
    return set;
}

} // namespace

TEST_CASE("key names: modifiers, single characters, SDL's names") {
    auto ctrl_o = parse_key("Ctrl+O", false);
    REQUIRE(ctrl_o);
    CHECK(ctrl_o->key == SDLK_O);
    CHECK(ctrl_o->mods == SDL_KMOD_CTRL);
    CHECK(key_name(*ctrl_o, false) == "Ctrl+O");

    auto shift_one = parse_key("shift+1", false);
    REQUIRE(shift_one);
    CHECK(shift_one->key == SDLK_1);
    CHECK(shift_one->mods == SDL_KMOD_SHIFT);
    CHECK(key_name(*shift_one, false) == "Shift+1");

    // '+' is its own key code, not "=" (US: Shift+=), as key events carry it.
    auto plus = parse_key("+", false);
    REQUIRE(plus);
    CHECK(plus->key == SDLK_PLUS);
    auto ctrl_plus = parse_key("Ctrl++", false);
    REQUIRE(ctrl_plus);
    CHECK(ctrl_plus->key == SDLK_PLUS);
    CHECK(ctrl_plus->mods == SDL_KMOD_CTRL);
    auto keypad_plus = parse_key("Keypad +", false);
    REQUIRE(keypad_plus);
    CHECK(keypad_plus->key == SDLK_KP_PLUS);
    CHECK(keypad_plus->mods == SDL_KMOD_NONE);

    auto many = parse_key("Cmd+Alt+Control+Shift+F12", false);
    REQUIRE(many);
    CHECK(many->key == SDLK_F12);
    CHECK(many->mods == (SDL_KMOD_CTRL | SDL_KMOD_SHIFT | SDL_KMOD_ALT | SDL_KMOD_GUI));
    CHECK(key_name(*many, false) == "Ctrl+Shift+Alt+GUI+F12");

    CHECK(parse_key("Escape", false)->key == SDLK_ESCAPE);
    CHECK(parse_key("Return", false)->key == SDLK_RETURN);
    CHECK(parse_key(",", false)->key == SDLK_COMMA);
    CHECK(parse_key("Shift+.", false)->key == SDLK_PERIOD);
    CHECK(parse_key("f", false)->key == SDLK_F);
    CHECK(parse_key("ß", false)->key == 0xDF);
    CHECK(key_name(*parse_key("ß", false), false) == "ß");

    // Physical keys by their scancode names.
    auto left_shift = parse_key("Left Shift", true);
    REQUIRE(left_shift);
    CHECK(left_shift->scancode == SDL_SCANCODE_LSHIFT);
    CHECK(left_shift->mods == SDL_KMOD_NONE);
    CHECK(key_name(*left_shift, true) == "Left Shift");
    CHECK(parse_key("space", true)->scancode == SDL_SCANCODE_SPACE);
    CHECK(parse_key("d", true)->scancode == SDL_SCANCODE_D);
    CHECK(parse_key("`", true)->scancode == SDL_SCANCODE_GRAVE);

    CHECK(!parse_key("Hyper+X", false));
    CHECK(!parse_key("NoSuchKey", false));
    CHECK(!parse_key("NoSuchKey", true));
    CHECK(!parse_key("", false));
    CHECK(parse_key("Hyper+X", false).error().message == "\"Hyper+X\": unknown modifier \"Hyper\"");
}

TEST_CASE("button names") {
    auto shift_left = parse_button("Shift+Left");
    REQUIRE(shift_left);
    CHECK(shift_left->button == SDL_BUTTON_LEFT);
    CHECK(shift_left->mods == SDL_KMOD_SHIFT);
    CHECK(button_name(*shift_left) == "Shift+Left");
    auto middle_wheel = parse_button("ctrl+middle+wheel");
    REQUIRE(middle_wheel);
    CHECK(middle_wheel->button == k_wheel);
    CHECK(middle_wheel->with == SDL_BUTTON_MIDDLE);
    CHECK(button_name(*middle_wheel) == "Ctrl+Middle+Wheel");
    CHECK(!parse_button("Left+Left"));
    CHECK(!parse_button("Wheel+Left"));
    CHECK(!parse_button("Fourth"));
}

namespace {

Bindings classic() {
    Settings s;
    apply_preset(s, Preset::classic);
    return Bindings(s);
}

} // namespace

TEST_CASE("the defaults: what keys and buttons do") {
    const Bindings b;
    CHECK(b.pressed(press(SDLK_1, SDL_SCANCODE_1)).none());
    CHECK(b.pressed(press(SDLK_Z, SDL_SCANCODE_Z, SDL_KMOD_LCTRL)) == only({Action::undo}));
    CHECK(b.pressed(press(SDLK_TAB, SDL_SCANCODE_TAB)) == only({Action::dial}));
    CHECK(b.pressed(press(SDLK_RETURN, SDL_SCANCODE_RETURN)) == only({Action::console}));
    // R resets, and restarts an open path; Ctrl+R only reloads; Shift+R falls back to R.
    CHECK(b.pressed(press(SDLK_R, SDL_SCANCODE_R)) == only({Action::reset, Action::path_restart}));
    CHECK(b.pressed(press(SDLK_R, SDL_SCANCODE_R, SDL_KMOD_RCTRL)) == only({Action::reload}));
    CHECK(b.pressed(press(SDLK_R, SDL_SCANCODE_R, SDL_KMOD_LSHIFT)) ==
          only({Action::reset, Action::path_restart}));
    CHECK(b.pressed(press(SDLK_COMMA, SDL_SCANCODE_COMMA, SDL_KMOD_LSHIFT)) ==
          only({Action::path_back_frame}));
    CHECK(b.pressed(press(SDLK_EQUALS, SDL_SCANCODE_EQUALS, SDL_KMOD_LSHIFT)) ==
          only({Action::faster}));
    CHECK(b.pressed(press(SDLK_M, SDL_SCANCODE_M)) == only({Action::mouse_look}));
    // The backtick by physical key, whatever the layout makes of it.
    CHECK(b.pressed(press(SDLK_CARET, SDL_SCANCODE_GRAVE)) == only({Action::overlay_anywhere}));
    // Held keys are not pressed actions.
    CHECK(b.pressed(press(SDLK_W, SDL_SCANCODE_W)).none());
    CHECK(b.pressed(press(SDLK_S, SDL_SCANCODE_S, SDL_KMOD_LCTRL)) == only({Action::save}));

    std::array<bool, SDL_SCANCODE_COUNT> keys{};
    keys[SDL_SCANCODE_W] = keys[SDL_SCANCODE_C] = keys[SDL_SCANCODE_F2] = true;
    CHECK(b.held(keys.data(), SDL_KMOD_NONE) == only({Action::go_forward, Action::go_down}));
    // With Ctrl or Alt held the keys are shortcuts (Ctrl+S saves, it does not move back);
    // Shift does not stop them.
    CHECK(b.held(keys.data(), SDL_KMOD_LCTRL).none());
    CHECK(b.held(keys.data(), SDL_KMOD_RALT).none());
    keys[SDL_SCANCODE_LSHIFT] = true;
    CHECK(b.held(keys.data(), SDL_KMOD_LSHIFT) ==
          only({Action::go_forward, Action::go_down, Action::fourth}));
    // Shift is seen with Ctrl held too (a fine drag into the 4th dimension).
    CHECK(b.is_down(Action::fourth, keys.data()));
    CHECK(!b.is_down(Action::go_back, keys.data()));

    const SDL_MouseButtonFlags left = SDL_BUTTON_LMASK;
    CHECK(b.manipulator(SDL_BUTTON_LEFT, SDL_KMOD_NONE, left) == Manipulator::orbit);
    CHECK(b.manipulator(SDL_BUTTON_LEFT, SDL_KMOD_LSHIFT, left) == Manipulator::orbit);
    CHECK(b.manipulator(SDL_BUTTON_RIGHT, SDL_KMOD_NONE, 0) == Manipulator::tilt);
    CHECK(b.manipulator(SDL_BUTTON_MIDDLE, SDL_KMOD_NONE, 0) == Manipulator::pan);
    for (const auto mod : {SDL_KMOD_NONE, SDL_KMOD_LSHIFT, SDL_KMOD_LALT, SDL_KMOD_LCTRL})
        CHECK(b.manipulator(k_wheel, static_cast<SDL_Keymod>(mod), 0) == Manipulator::zoom);
    // Ctrl: finer.
    CHECK_FALSE(b.grip(SDL_BUTTON_LEFT, SDL_KMOD_LSHIFT, left)->fine);
    CHECK(b.grip(SDL_BUTTON_LEFT, static_cast<SDL_Keymod>(SDL_KMOD_LSHIFT | SDL_KMOD_RCTRL), left)
              ->fine);
    CHECK(b.grip(k_wheel, SDL_KMOD_LCTRL, 0)->fine);
    CHECK(!b.manipulator(SDL_BUTTON_X1, SDL_KMOD_NONE, 0));
}

TEST_CASE("the classic preset") {
    const Bindings b = classic();
    CHECK(b.pressed(press(SDLK_1, SDL_SCANCODE_1)) == only({Action::rotate_xy}));
    CHECK(b.pressed(press(SDLK_1, SDL_SCANCODE_1, SDL_KMOD_LSHIFT)) ==
          only({Action::rotate_xy_back}));
    CHECK(b.pressed(press(SDLK_F, SDL_SCANCODE_F)) == only({Action::autofocus}));
    CHECK(b.pressed(press(SDLK_F, SDL_SCANCODE_F, SDL_KMOD_RSHIFT)) ==
          only({Action::autofocus_lock}));
    CHECK(b.pressed(press(SDLK_TAB, SDL_SCANCODE_TAB)) == only({Action::overlay}));
    std::array<bool, SDL_SCANCODE_COUNT> keys{};
    keys[SDL_SCANCODE_W] = keys[SDL_SCANCODE_LSHIFT] = keys[SDL_SCANCODE_F2] = true;
    CHECK(b.held(keys.data(), SDL_KMOD_LSHIFT) == only({Action::move_forward}));
    CHECK(b.is_down(Action::face_y, keys.data()));
    CHECK(!b.is_down(Action::face_x, keys.data()));
    CHECK(b.manipulator(SDL_BUTTON_LEFT, SDL_KMOD_LSHIFT, 0) == Manipulator::pan);
    CHECK(b.manipulator(SDL_BUTTON_RIGHT, SDL_KMOD_NONE, 0) == Manipulator::pan);
    CHECK(b.manipulator(k_wheel, SDL_KMOD_LSHIFT, 0) == Manipulator::rotate_4d_y);
    CHECK(b.manipulator(k_wheel, SDL_KMOD_LALT, 0) == Manipulator::rotate_4d_x);
    // A binding that names Ctrl is no finer for it.
    Settings s;
    apply_preset(s, Preset::paraview);
    const Bindings paraview(s);
    CHECK_FALSE(paraview.grip(SDL_BUTTON_LEFT, SDL_KMOD_LCTRL, SDL_BUTTON_LMASK)->fine);
}

TEST_CASE("a dial takes the plain wheel in every preset, not what else is bound to it") {
    const SDL_MouseButtonFlags middle = SDL_BUTTON_MMASK;
    for (const Preset preset :
         {Preset::mj, Preset::classic, Preset::jan, Preset::minecraft, Preset::paraview}) {
        CAPTURE(static_cast<int>(preset));
        Settings s;
        apply_preset(s, preset);
        const Bindings b(s);
        CHECK(b.wheel_turns_dial(SDL_KMOD_NONE, 0));
        CHECK(b.wheel_turns_dial(SDL_KMOD_LCTRL, 0)); // finer
        // Jan's and Minecraft's Middle+Wheel, the classic Alt+Wheel.
        CHECK(b.wheel_turns_dial(SDL_KMOD_NONE, middle) ==
              (b.manipulator(k_wheel, SDL_KMOD_NONE, middle) != Manipulator::rotate_4d_x));
        CHECK(b.wheel_turns_dial(SDL_KMOD_LALT, 0) ==
              (b.grip(k_wheel, SDL_KMOD_LALT, 0)->plain ||
               b.manipulator(k_wheel, SDL_KMOD_LALT, 0) == Manipulator::zoom));
    }
    Settings s;
    apply_preset(s, Preset::jan);
    CHECK(Bindings(s).manipulator(k_wheel, SDL_KMOD_NONE, 0) == Manipulator::rotate_4d_y);
    CHECK_FALSE(Bindings(s).wheel_turns_dial(SDL_KMOD_NONE, middle));
    // A wheel bound to nothing.
    for (auto& names : s.mouse.buttons) names.clear();
    CHECK(Bindings(s).wheel_turns_dial(SDL_KMOD_NONE, 0));
}

TEST_CASE("Left Shift bound to move down: held, and Shift combinations still work") {
    Settings s;
    apply_preset(s, Preset::classic);
    s.keys[static_cast<size_t>(Action::move_down)] = {"Left Shift"};
    const Bindings b(s);
    std::array<bool, SDL_SCANCODE_COUNT> keys{};
    keys[SDL_SCANCODE_LSHIFT] = true;
    CHECK(b.held(keys.data(), SDL_KMOD_LSHIFT) == only({Action::move_down}));
    // A modifier bound to a held action does not block the others: Left Ctrl down, W forward.
    s.keys[static_cast<size_t>(Action::move_down)] = {"Left Ctrl"};
    const Bindings ctrl(s);
    keys[SDL_SCANCODE_LSHIFT] = false;
    keys[SDL_SCANCODE_LCTRL] = keys[SDL_SCANCODE_W] = true;
    CHECK(ctrl.held(keys.data(), SDL_KMOD_LCTRL) ==
          only({Action::move_forward, Action::move_down}));
    keys[SDL_SCANCODE_LCTRL] = keys[SDL_SCANCODE_W] = false;
    keys[SDL_SCANCODE_LSHIFT] = true;
    // Pressing Shift itself fires nothing; Shift+1 still rotates back.
    CHECK(b.pressed(press(SDLK_LSHIFT, SDL_SCANCODE_LSHIFT, SDL_KMOD_LSHIFT)).none());
    CHECK(b.pressed(press(SDLK_1, SDL_SCANCODE_1, SDL_KMOD_LSHIFT)) ==
          only({Action::rotate_xy_back}));
}

TEST_CASE("a bare modifier as a pressed key; bad names are reported, not bound") {
    Settings s;
    s.keys[static_cast<size_t>(Action::mouse_look)] = {"Left Ctrl", "Nope"};
    std::vector<std::string> problems;
    const Bindings b(s, &problems);
    CHECK(b.pressed(press(SDLK_LCTRL, SDL_SCANCODE_LCTRL, SDL_KMOD_LCTRL)) ==
          only({Action::mouse_look}));
    REQUIRE(problems.size() == 1);
    CHECK(problems[0] == "keys.mouse_look: \"Nope\": unknown key");
    CHECK(b.keys_text(Action::mouse_look) == "Left Ctrl");
}

TEST_CASE("key_chord records a press as a binding") {
    const KeyChord chord = key_chord(press(SDLK_O, SDL_SCANCODE_O, SDL_KMOD_LCTRL), false);
    CHECK(key_name(chord, false) == "Ctrl+O");
    const KeyChord shift =
        key_chord(press(SDLK_RSHIFT, SDL_SCANCODE_RSHIFT, SDL_KMOD_RSHIFT), true);
    CHECK(key_name(shift, true) == "Right Shift");
}
