#include "core/settings.hpp"

#include "core/compat.hpp"
#include "core/json_fields.hpp"

#include <yyjson.h>

#include <fstream>
#include <memory>
#include <sstream>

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
    v.number("move_speed", s.move_speed, {0.01, 20.0});
    v.object("navigation", s.navigation);
    v.boolean("overlay", s.overlay);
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

void apply_preset(Settings& s, Preset preset) {
    s.keys = default_keys();
    s.mouse.buttons = default_buttons();
    switch (preset) {
    case Preset::mj:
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
    describe(reader, parsed.settings);
    reader.reject_unknown_keys();
    if (reader.error) return mj::unexpected(*reader.error);
    return parsed;
}

std::string to_json(const Settings& settings) {
    json::JsonWriter writer(1);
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
