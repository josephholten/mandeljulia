#include "core/settings.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <set>
#include <string>

using namespace mj;

namespace {

std::vector<std::string>& keys(Settings& s, Action action) {
    return s.keys[static_cast<size_t>(action)];
}
std::vector<std::string>& buttons(Settings& s, Manipulator manipulator) {
    return s.mouse.buttons[static_cast<size_t>(manipulator)];
}

} // namespace

TEST_CASE("the action table: unique names, defaults as they were before settings") {
    std::set<std::string_view> names;
    for (const ActionInfo& action : k_actions) CHECK(names.insert(action.name).second);
    for (const ManipulatorInfo& m : k_manipulators) CHECK(!m.name.empty());
    Settings s;
    CHECK(keys(s, Action::move_up) == std::vector<std::string>{"Space"});
    CHECK(keys(s, Action::move_down) == std::vector<std::string>{"C"});
    CHECK(keys(s, Action::faster) == std::vector<std::string>{"+", "=", "Keypad +"});
    CHECK(keys(s, Action::rotate_xy_back) == std::vector<std::string>{"Shift+1"});
    CHECK(keys(s, Action::reset) == std::vector<std::string>{"R", "Home"});
    CHECK(keys(s, Action::autofocus) == std::vector<std::string>{"F"});
    CHECK(keys(s, Action::save) == std::vector<std::string>{"Ctrl+S"});
    CHECK(keys(s, Action::approach) == std::vector<std::string>{"G"});
    CHECK(keys(s, Action::upright) == std::vector<std::string>{"U"});
    CHECK_FALSE(s.navigation.approach); // Jan's defaults: both off
    CHECK_FALSE(s.navigation.upright);
    CHECK(buttons(s, Manipulator::pan) ==
          std::vector<std::string>{"Right", "Middle", "Shift+Left"});
    CHECK(buttons(s, Manipulator::zoom) == std::vector<std::string>{"Wheel"});
    CHECK(buttons(s, Manipulator::roll).empty());
}

TEST_CASE("settings round-trip through JSON") {
    Settings s;
    keys(s, Action::move_down) = {"Left Shift", "C"};
    keys(s, Action::mouse_look).clear();
    buttons(s, Manipulator::roll) = {"Shift+Left"};
    s.mouse.sensitivity = 0.375;
    s.mouse.invert_y = true;
    s.move_speed = 2.5;
    s.navigation.upright = true;
    s.overlay = false;
    s.start = "tour/seahorse \"quoted\"";
    auto parsed = parse_settings(to_json(s));
    REQUIRE(parsed);
    CHECK(parsed->settings == s);
    CHECK(parsed->unknown_keys.empty());
    CHECK(to_json(parsed->settings) == to_json(s));
}

TEST_CASE("a partial file keeps the defaults of what it leaves out") {
    auto parsed = parse_settings(R"({"keys": {"move_down": ["Left Shift"]}, "overlay": false,
                                     "navigation": {"approach": true}})");
    REQUIRE(parsed);
    Settings expected;
    keys(expected, Action::move_down) = {"Left Shift"};
    expected.overlay = false;
    expected.navigation.approach = true;
    CHECK(parsed->settings == expected);
}

TEST_CASE("unknown keys are listed and ignored") {
    auto parsed = parse_settings(
        R"({"keys": {"fly": ["G"], "move_up": ["E"]}, "colour": 3, "mouse": {"wobble": 1}})");
    REQUIRE(parsed);
    CHECK(keys(parsed->settings, Action::move_up) == std::vector<std::string>{"E"});
    CHECK(parsed->unknown_keys == std::vector<std::string>{"keys.fly", "mouse.wobble", "colour"});
}

TEST_CASE("a broken file is an error and applies nothing") {
    CHECK(!parse_settings("{\"keys\": {"));
    CHECK(!parse_settings("[1, 2]"));
    CHECK(!parse_settings(R"({"keys": {"move_up": "Space"}})"));      // not a list
    CHECK(!parse_settings(R"({"keys": {"move_up": ["Space", 3]}})")); // not a string
    CHECK(!parse_settings(R"({"move_speed": 1e9})"));                 // out of range
    const auto error = parse_settings(R"({"mouse": {"invert_y": 1}})");
    REQUIRE(!error);
    CHECK(error.error().message == "mouse.invert_y: expected true or false");
}

TEST_CASE("settings files: missing, broken, written atomically") {
    const auto dir = std::filesystem::temp_directory_path() / "mj_settings_test";
    std::filesystem::remove_all(dir);
    const auto file = dir / "nested" / "settings.json";
    CHECK(!load_settings_file(file)); // missing: nothing, and nothing written
    CHECK(!std::filesystem::exists(dir));

    Settings s;
    s.move_speed = 3.0;
    REQUIRE(write_file_atomically(file, to_json(s)));
    CHECK(!std::filesystem::exists(file.string() + ".tmp"));
    auto loaded = load_settings_file(file);
    REQUIRE(loaded);
    REQUIRE(*loaded);
    CHECK((*loaded)->settings == s);

    std::ofstream(file) << "{ broken";
    loaded = load_settings_file(file);
    REQUIRE(loaded);
    CHECK(!*loaded);
    CHECK(loaded->error().message.starts_with(file.string()));
    std::filesystem::remove_all(dir);
}

TEST_CASE("presets change bindings only") {
    Settings s;
    s.mouse.sensitivity = 2.0;
    apply_preset(s, Preset::minecraft);
    CHECK(keys(s, Action::move_down) == std::vector<std::string>{"Left Shift"});
    CHECK(keys(s, Action::move_up) == std::vector<std::string>{"Space"});
    CHECK(buttons(s, Manipulator::pan) == std::vector<std::string>{"Middle"}); // no Shift+Left
    CHECK(buttons(s, Manipulator::look) == std::vector<std::string>{"Left"});
    CHECK(s.mouse.sensitivity == 2.0);

    apply_preset(s, Preset::paraview);
    CHECK(keys(s, Action::move_down) == std::vector<std::string>{"C"});
    CHECK(buttons(s, Manipulator::roll) == std::vector<std::string>{"Shift+Left"});
    CHECK(buttons(s, Manipulator::zoom_to_mouse) ==
          std::vector<std::string>{"Ctrl+Right", "Ctrl+Wheel"});

    apply_preset(s, Preset::jan);
    CHECK(buttons(s, Manipulator::rotate_4d_y) == std::vector<std::string>{"Wheel"});
    CHECK(buttons(s, Manipulator::rotate_4d_x) == std::vector<std::string>{"Middle+Wheel"});
    CHECK(buttons(s, Manipulator::light) == std::vector<std::string>{"Right"});
    CHECK(buttons(s, Manipulator::orbit).empty());

    apply_preset(s, Preset::mj);
    Settings defaults;
    defaults.mouse.sensitivity = 2.0;
    CHECK(s == defaults);
}

TEST_CASE("where the settings file is") {
    namespace fs = std::filesystem;
    static std::set<fs::path> existing;
    existing.clear();
    SettingsEnvironment e;
    e.exists = [](const fs::path& file) { return existing.contains(file); };
    e.home = "/home/u";
    e.executable_dir = "/opt/mj";

    SUBCASE("per user: XDG, its default, Windows, macOS") {
        CHECK(settings_location(e).file == fs::path("/home/u/.config/mj/settings.json"));
        CHECK(settings_location(e).source == "user");
        e.xdg_config_home = "/xdg";
        CHECK(settings_location(e).file == fs::path("/xdg/mj/settings.json"));
        e.xdg_config_home = "relative/dir"; // invalid by the XDG spec: ignored
        CHECK(settings_location(e).file == fs::path("/home/u/.config/mj/settings.json"));
        e.platform = Platform::windows;
        e.appdata = "C:\\Users\\u\\AppData\\Roaming";
        CHECK(settings_location(e).file == fs::path(e.appdata) / "mj" / "settings.json");
        e.platform = Platform::macos;
        CHECK(settings_location(e).file ==
              fs::path("/home/u/Library/Application Support/mj/settings.json"));
        e.platform = Platform::unix_like;
        e.home.clear();
        e.xdg_config_home.clear();
        CHECK(settings_location(e).file.empty());
    }
    SUBCASE("portable: next to the executable, only if it exists") {
        existing.insert("/opt/mj/settings.json");
        CHECK(settings_location(e).file == fs::path("/opt/mj/settings.json"));
        CHECK(settings_location(e).source == "portable");
    }
    SUBCASE("MJ_SETTINGS, then --settings, whether or not they exist") {
        existing.insert("/opt/mj/settings.json");
        e.mj_settings = "/env/s.json";
        CHECK(settings_location(e).file == fs::path("/env/s.json"));
        e.command_line = "/cli/s.json";
        CHECK(settings_location(e).file == fs::path("/cli/s.json"));
        CHECK(settings_location(e).source == "--settings");
    }
    SUBCASE("never the working directory") {
        existing.insert("settings.json");
        existing.insert(fs::current_path() / "settings.json");
        e.executable_dir.clear();
        CHECK(settings_location(e).file == fs::path("/home/u/.config/mj/settings.json"));
    }
}
