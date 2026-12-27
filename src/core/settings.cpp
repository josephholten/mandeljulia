#include "core/settings.hpp"

#include "core/compat.hpp"
#include "core/json_fields.hpp"

#include <yyjson.h>

#include <algorithm>
#include <fstream>
#include <memory>
#include <sstream>
#include <utility>

namespace mj {
namespace {

// The bindings as JSON objects: one list of names per action or manipulator.
struct KeysObject {
    KeyNames& names;
};
struct ConstKeysObject {
    const KeyNames& names;
};
struct ButtonsObject {
    ButtonNames& names;
};
struct ConstButtonsObject {
    const ButtonNames& names;
};

template <class V> void describe(V& v, KeysObject& keys) {
    for (size_t i = 0; i < k_action_count; ++i) v.texts(k_actions[i].name, keys.names[i]);
}
template <class V> void describe(V& v, const ConstKeysObject& keys) {
    for (size_t i = 0; i < k_action_count; ++i) v.texts(k_actions[i].name, keys.names[i]);
}
template <class V> void describe(V& v, ButtonsObject& buttons) {
    for (size_t i = 0; i < k_manipulator_count; ++i)
        v.texts(k_manipulators[i].name, buttons.names[i]);
}
template <class V> void describe(V& v, const ConstButtonsObject& buttons) {
    for (size_t i = 0; i < k_manipulator_count; ++i)
        v.texts(k_manipulators[i].name, buttons.names[i]);
}

std::vector<std::string>& keys(Settings& s, Action action) {
    return s.keys[static_cast<size_t>(action)];
}
std::vector<std::string>& buttons(Settings& s, Manipulator manipulator) {
    return s.mouse.buttons[static_cast<size_t>(manipulator)];
}

} // namespace

// Found by argument-dependent lookup from json::JsonReader and JsonWriter, so in mj itself.
template <class V, same_or_const<MouseSettings> Self> void describe(V& v, Self& m) {
    v.number("sensitivity", m.sensitivity, {0.01, 100.0});
    v.boolean("invert_y", m.invert_y);
    if constexpr (std::is_const_v<Self>) {
        const ConstButtonsObject object{m.buttons};
        v.object("buttons", object);
    } else {
        ButtonsObject object{m.buttons};
        v.object("buttons", object);
    }
}

template <class V, same_or_const<NavigationSettings> Self> void describe(V& v, Self& n) {
    v.boolean("approach", n.approach);
    v.boolean("upright", n.upright);
}

template <class V, same_or_const<Settings> Self> void describe(V& v, Self& s) {
    if constexpr (std::is_const_v<Self>) {
        const ConstKeysObject object{s.keys};
        v.object("keys", object);
    } else {
        KeysObject object{s.keys};
        v.object("keys", object);
    }
    v.object("mouse", s.mouse);
    v.number("move_speed", s.move_speed, {k_move_speeds.min, k_move_speeds.max});
    v.number("turn_speed", s.turn_speed, {k_turn_speeds.min, k_turn_speeds.max});
    v.object("navigation", s.navigation);
    v.boolean("overlay", s.overlay);
    v.boolean("axes", s.axes);
    v.text("start", s.start);
}

KeyNames default_keys() {
    KeyNames names;
    for (size_t i = 0; i < k_action_count; ++i)
        for (const std::string_view name : k_actions[i].defaults)
            if (!name.empty()) names[i].emplace_back(name);
    return names;
}

ButtonNames default_buttons() {
    ButtonNames names;
    for (size_t i = 0; i < k_manipulator_count; ++i)
        for (const std::string_view name : k_manipulators[i].defaults)
            if (!name.empty()) names[i].emplace_back(name);
    return names;
}

KeyNames classic_keys() {
    Settings s; // for keys() above
    const auto bind = [&](Action action, std::vector<std::string> names) {
        keys(s, action) = std::move(names);
    };
    for (const Action a :
         {Action::go_forward, Action::go_back, Action::go_up, Action::go_down, Action::fourth,
          Action::roll_left, Action::roll_right, Action::dial, Action::console})
        bind(a, {});
    bind(Action::move_up, {"Space"});
    bind(Action::move_down, {"C"});
    bind(Action::move_forward, {"W"});
    bind(Action::move_back, {"S"});
    bind(Action::move_4d_plus, {"E"});
    bind(Action::move_4d_minus, {"Q"});
    constexpr std::pair<Action, Action> rotations[] = {
        {Action::rotate_xy, Action::rotate_xy_back}, {Action::rotate_xz, Action::rotate_xz_back},
        {Action::rotate_xw, Action::rotate_xw_back}, {Action::rotate_yz, Action::rotate_yz_back},
        {Action::rotate_yw, Action::rotate_yw_back}, {Action::rotate_zw, Action::rotate_zw_back}};
    for (size_t i = 0; i < std::size(rotations); ++i) {
        bind(rotations[i].first, {mj::format("{}", i + 1)});
        bind(rotations[i].second, {mj::format("Shift+{}", i + 1)});
    }
    constexpr std::pair<Action, Action> faces[] = {{Action::face_x, Action::face_x_minus},
                                                   {Action::face_y, Action::face_y_minus},
                                                   {Action::face_z, Action::face_z_minus},
                                                   {Action::face_w, Action::face_w_minus}};
    for (size_t i = 0; i < std::size(faces); ++i) {
        bind(faces[i].first, {mj::format("F{}", i + 1)});
        bind(faces[i].second, {mj::format("Shift+F{}", i + 1)});
    }
    bind(Action::carry_light, {"L"});
    bind(Action::autofocus, {"F"});
    bind(Action::autofocus_lock, {"Shift+F"});
    bind(Action::approach, {"G"});
    bind(Action::upright, {"U"});
    bind(Action::overlay, {"Tab", "Return"});
    return s.keys;
}

ButtonNames classic_buttons() {
    Settings s;
    s.mouse.buttons = {};
    buttons(s, Manipulator::orbit) = {"Left"};
    buttons(s, Manipulator::pan) = {"Right", "Middle", "Shift+Left"};
    buttons(s, Manipulator::zoom) = {"Wheel"};
    buttons(s, Manipulator::rotate_4d_y) = {"Shift+Wheel"};
    buttons(s, Manipulator::rotate_4d_x) = {"Alt+Wheel"};
    return s.mouse.buttons;
}

void apply_preset(Settings& s, Preset preset) {
    s.keys = classic_keys();
    s.mouse.buttons = classic_buttons();
    switch (preset) {
    case Preset::mj:
        s.keys = default_keys();
        s.mouse.buttons = default_buttons();
        break;
    case Preset::classic:
        break;
    case Preset::jan:
        // MandelJulia.py's event loop: left button captures (mouse look, Esc releases), the
        // wheel rotates in his planes (1, 3), with the middle button held (0, 3), by
        // SCROLL_ROTATION_SPEED per step; right button held: the light follows the camera,
        // double right click: the light in front of it. No drags, no zoom.
        s.mouse.buttons = {};
        buttons(s, Manipulator::look) = {"Left"};
        buttons(s, Manipulator::rotate_4d_y) = {"Wheel"};
        buttons(s, Manipulator::rotate_4d_x) = {"Middle+Wheel"};
        buttons(s, Manipulator::light) = {"Right"};
        break;
    case Preset::minecraft:
        // Shift only moves down: no Shift+drag pan, no Shift+wheel. A left click captures the
        // mouse for looking around; the right button orbits, the middle one pans.
        keys(s, Action::move_down) = {"Left Shift"};
        buttons(s, Manipulator::look) = {"Left"};
        buttons(s, Manipulator::orbit) = {"Right"};
        buttons(s, Manipulator::pan) = {"Middle"};
        buttons(s, Manipulator::rotate_4d_y) = {"Alt+Wheel"};
        buttons(s, Manipulator::rotate_4d_x) = {"Middle+Wheel"};
        break;
    case Preset::paraview:
        // ParaView's Camera3DManipulators, default_values="4 1 2 3 4 7 2 4 6": (left, middle,
        // right) without modifier, with Shift and with Ctrl, as Rotate Pan Zoom, Roll Rotate
        // SkyboxRotate, Zoom Rotate ZoomToMouse; the wheel dollies, with Ctrl towards the
        // cursor. Shift+right (SkyboxRotate) has no counterpart and falls back to the right
        // button's zoom. https://raw.githubusercontent.com/Kitware/ParaView/master/Remoting/
        // Views/Resources/views_remotingviews.xml, and VTK's vtkInteractorStyleManipulator.cxx
        // (Interaction/Style) for the wheel. mj's Shift/Alt+wheel into 4D stay: ParaView
        // binds neither.
        buttons(s, Manipulator::orbit) = {"Left", "Shift+Middle", "Ctrl+Middle"};
        buttons(s, Manipulator::pan) = {"Middle"};
        buttons(s, Manipulator::zoom) = {"Right", "Ctrl+Left", "Wheel"};
        buttons(s, Manipulator::roll) = {"Shift+Left"};
        buttons(s, Manipulator::zoom_to_mouse) = {"Ctrl+Right", "Ctrl+Wheel"};
        break;
    }
}

namespace {

// "shift+f1" and "Shift+F1" are the same binding.
std::string folded(std::string_view name) {
    std::string out(name);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

// Bindings read over those of layout 1: `was` its defaults, `now` the present ones. Returns the
// names of what the user had changed.
template <size_t N, class Info>
std::string migrate(std::array<std::vector<std::string>, N>& names,
                    const std::array<std::vector<std::string>, N>& was,
                    const std::array<std::vector<std::string>, N>& now, const Info (&infos)[N]) {
    std::string kept;
    std::vector<std::string> taken;
    std::array<bool, N> custom{};
    for (size_t i = 0; i < N; ++i) {
        custom[i] = names[i] != was[i];
        if (!custom[i]) continue;
        kept += (kept.empty() ? "" : ", ") + std::string(infos[i].name);
        for (const std::string& name : names[i]) taken.push_back(folded(name));
    }
    for (size_t i = 0; i < N; ++i) {
        if (custom[i]) continue;
        names[i] = now[i];
        std::erase_if(names[i], [&](const std::string& name) {
            return std::ranges::find(taken, folded(name)) != taken.end();
        });
    }
    return kept;
}

// See parse_settings in the header.
std::string migrate_layout(Settings& s) {
    for (const Preset preset : {Preset::jan, Preset::minecraft, Preset::paraview}) {
        Settings then;
        apply_preset(then, preset);
        if (s.keys == then.keys && s.mouse.buttons == then.mouse.buttons)
            return mj::format("settings from before the new controls: the {} preset stays; \"mj\" "
                              "in the settings tab has the new ones",
                              k_preset_names[static_cast<size_t>(preset)]);
    }
    const std::string keys = migrate(s.keys, classic_keys(), default_keys(), k_actions);
    const std::string buttons =
        migrate(s.mouse.buttons, classic_buttons(), default_buttons(), k_manipulators);
    if (keys.empty() && buttons.empty()) return {};
    return mj::format("settings from before the new controls: kept your bindings of {}{}{}", keys,
                      keys.empty() || buttons.empty() ? "" : ", ", buttons);
}

} // namespace

Result<ParsedSettings> parse_settings(std::string_view text) {
    yyjson_read_err read_error{};
    std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
        yyjson_read_opts(const_cast<char*>(text.data()), text.size(), 0, nullptr, &read_error),
        yyjson_doc_free);
    if (!doc)
        return mj::unexpected(
            Error{mj::format("JSON error at byte {}: {}", read_error.pos, read_error.msg)});
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    if (!yyjson_is_obj(root)) return mj::unexpected(Error{"expected a JSON object"});
    ParsedSettings parsed;
    json::JsonReader reader(root, "", &parsed.unknown_keys);
    int layout = 1;
    reader.integer("layout", layout, 1, 1000);
    const bool migrates = layout < k_settings_layout;
    if (migrates) apply_preset(parsed.settings, Preset::classic);
    describe(reader, parsed.settings);
    reader.reject_unknown_keys();
    if (reader.error) return mj::unexpected(*reader.error);
    if (migrates) parsed.note = migrate_layout(parsed.settings);
    return parsed;
}

std::string to_json(const Settings& settings) {
    json::JsonWriter writer(1);
    writer.integer("layout", k_settings_layout, 1, 1000);
    describe(writer, settings);
    return mj::format("{{\n{}\n}}\n", writer.out);
}

std::optional<Result<ParsedSettings>> load_settings_file(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return std::nullopt;
    std::ifstream in(file, std::ios::binary);
    if (!in) return mj::unexpected(Error{mj::format("{}: cannot open", file.string())});
    std::ostringstream text;
    text << in.rdbuf();
    auto parsed = parse_settings(text.str());
    if (!parsed)
        return mj::unexpected(Error{mj::format("{}: {}", file.string(), parsed.error().message)});
    return parsed;
}

std::filesystem::path utf8_path(std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

SettingsLocation settings_location(const SettingsEnvironment& e) {
    namespace fs = std::filesystem;
    if (!e.command_line.empty()) return {e.command_line, "--settings"};
    if (!e.mj_settings.empty()) return {utf8_path(e.mj_settings), "MJ_SETTINGS"};
    const auto exists = [&](const fs::path& file) {
        if (e.exists) return e.exists(file);
        std::error_code ec;
        return fs::exists(file, ec);
    };
    if (!e.executable_dir.empty())
        if (fs::path portable = e.executable_dir / "settings.json"; exists(portable))
            return {portable, "portable"};
    fs::path dir;
    switch (e.platform) {
    case Platform::windows:
        if (!e.appdata.empty()) dir = utf8_path(e.appdata) / "mj";
        break;
    case Platform::macos:
        if (!e.home.empty()) dir = utf8_path(e.home) / "Library" / "Application Support" / "mj";
        break;
    case Platform::unix_like:
        // XDG: a relative $XDG_CONFIG_HOME is invalid and ignored. A POSIX path is absolute if
        // it starts with '/' (is_absolute() would want a drive letter where the tests run on
        // Windows).
        if (e.xdg_config_home.starts_with('/'))
            dir = utf8_path(e.xdg_config_home) / "mj";
        else if (!e.home.empty())
            dir = utf8_path(e.home) / ".config" / "mj";
        break;
    }
    if (dir.empty()) return {{}, "user"};
    return {dir / "settings.json", "user"};
}

Result<void> write_file_atomically(const std::filesystem::path& file, std::string_view text) {
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out) return mj::unexpected(Error{mj::format("{}: cannot write", temporary.string())});
    }
    std::filesystem::rename(temporary, file, ec);
    if (ec) return mj::unexpected(Error{mj::format("{}: {}", file.string(), ec.message())});
    return {};
}

} // namespace mj
