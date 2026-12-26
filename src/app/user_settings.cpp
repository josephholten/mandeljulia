#include "app/user_settings.hpp"

#include "core/compat.hpp"
#ifdef __EMSCRIPTEN__
#include "app/web.hpp"
#endif

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>

namespace mj {
namespace {

// Path actions only fire while a path is open, where they take precedence: sharing a key
// with an action outside (R: reset and restart) is no conflict.
bool path_action(size_t index) {
    return k_actions[index].name.starts_with("path_");
}

bool physical(size_t index) {
    return k_actions[index].kind != ActionKind::pressed;
}

bool same_key(const KeyChord& a, const KeyChord& b) {
    return a.mods == b.mods &&
           (a.key == b.key || (a.scancode == b.scancode && a.scancode != SDL_SCANCODE_UNKNOWN));
}

std::string env(const char* name) {
    const char* value = SDL_getenv(name);
    return value ? value : "";
}

void log_problems(const UserSettings& user) {
    if (!user.error.empty())
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "settings: %s (using the defaults)",
                     user.error.c_str());
    if (!user.problems.empty())
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "settings: %s", user.problems.c_str());
}

Result<void> save(const UserSettings& user) {
    const std::string text = to_json(user.settings);
#ifdef __EMSCRIPTEN__
    if (!web::store_settings(text))
        return mj::unexpected(Error{"the browser does not store settings (private mode?)"});
    return {};
#else
    if (user.file.empty()) return mj::unexpected(Error{"no home directory to save settings in"});
    return write_file_atomically(user.file, text);
#endif
}

} // namespace

void rebuild_bindings(UserSettings& user) {
    std::vector<std::string> problems;
    user.bindings = Bindings(user.settings, &problems);
    // Notes: what does not parse, and which actions of the same context share a key.
    std::array<std::vector<std::optional<KeyChord>>, k_action_count> chords;
    for (size_t i = 0; i < k_action_count; ++i) {
        const auto& names = user.settings.keys[i];
        user.key_notes[i].assign(names.size(), {});
        for (size_t j = 0; j < names.size(); ++j) {
            auto chord = parse_key(names[j], physical(i));
            if (chord)
                chords[i].push_back(*chord);
            else {
                chords[i].push_back(std::nullopt);
                user.key_notes[i][j] = chord.error().message;
            }
        }
    }
    for (size_t i = 0; i < k_action_count; ++i)
        for (size_t j = 0; j < chords[i].size(); ++j) {
            if (!chords[i][j]) continue;
            std::string others;
            for (size_t k = 0; k < k_action_count; ++k) {
                if (k == i || path_action(k) != path_action(i)) continue;
                for (const auto& other : chords[k])
                    if (other && same_key(*other, *chords[i][j])) {
                        others +=
                            (others.empty() ? "also: " : ", ") + std::string(k_actions[k].name);
                        break;
                    }
            }
            user.key_notes[i][j] = others;
        }
    std::array<std::vector<std::optional<ButtonChord>>, k_manipulator_count> buttons;
    for (size_t i = 0; i < k_manipulator_count; ++i) {
        const auto& names = user.settings.mouse.buttons[i];
        user.button_notes[i].assign(names.size(), {});
        for (size_t j = 0; j < names.size(); ++j) {
            auto chord = parse_button(names[j]);
            buttons[i].push_back(chord ? std::optional(*chord) : std::nullopt);
            if (!chord) user.button_notes[i][j] = chord.error().message;
        }
    }
    for (size_t i = 0; i < k_manipulator_count; ++i)
        for (size_t j = 0; j < buttons[i].size(); ++j) {
            if (!buttons[i][j]) continue;
            std::string others;
            for (size_t k = 0; k < k_manipulator_count; ++k)
                if (k != i && std::ranges::find(buttons[k], buttons[i][j]) != buttons[k].end())
                    others +=
                        (others.empty() ? "also: " : ", ") + std::string(k_manipulators[k].name);
            user.button_notes[i][j] = others;
        }
    // The problems line: what the file had that is ignored.
    std::string text;
    for (const std::string& problem : problems) text += (text.empty() ? "" : "\n") + problem;
    user.problems = std::move(text);
}

void load_user_settings(UserSettings& user, const SettingsEnvironment& environment) {
    user.settings = Settings{};
    user.error.clear();
    user.note.clear();
    std::vector<std::string> unknown;
#ifdef __EMSCRIPTEN__
    (void)environment;
    user.location = "browser storage";
    if (const std::string text = web::load_settings(); !text.empty()) {
        if (auto parsed = parse_settings(text)) {
            user.settings = std::move(parsed->settings);
            user.note = std::move(parsed->note);
            unknown = std::move(parsed->unknown_keys);
        } else {
            user.error = "browser storage: " + parsed.error().message;
        }
    }
#else
    const SettingsLocation location = settings_location(environment);
    user.file = location.file;
    user.location = location.file.empty() ? "nowhere (no home directory)" : location.file.string();
    if (!location.file.empty())
        if (auto loaded = load_settings_file(location.file)) {
            if (*loaded) {
                user.settings = std::move((*loaded)->settings);
                user.note = std::move((*loaded)->note);
                unknown = std::move((*loaded)->unknown_keys);
            } else {
                user.error = loaded->error().message;
            }
        }
#endif
    rebuild_bindings(user);
    for (const std::string& key : unknown)
        user.problems = mj::format("{}: unknown key, ignored{}{}", key,
                                   user.problems.empty() ? "" : "\n", user.problems);
    log_problems(user);
    if (!user.note.empty()) SDL_Log("%s", user.note.c_str());
}

void settings_changed(UserSettings& user, bool force) {
    rebuild_bindings(user);
    if (!user.error.empty() && !force) {
        user.saved_message = "not saved: the settings file has errors (save replaces it)";
        return;
    }
    if (auto saved = save(user); !saved) {
        user.saved_message = "not saved: " + saved.error().message;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "settings: %s", saved.error().message.c_str());
        return;
    }
    user.error.clear();
    user.saved_message = "saved";
}

namespace {

// Puts `name` into slot `slot` of `names` (or adds it), unless it is there already.
void place(std::vector<std::string>& names, size_t slot, const std::string& name) {
    const auto found = std::ranges::find(names, name);
    if (slot < names.size()) {
        if (found != names.end() && found != names.begin() + static_cast<std::ptrdiff_t>(slot))
            names.erase(names.begin() + static_cast<std::ptrdiff_t>(slot));
        else
            names[slot] = name;
    } else if (found == names.end()) {
        names.push_back(name);
    }
}

void note_conflicts(UserSettings& user, const std::string& name) {
    user.capture_note.clear();
    std::string others;
    for (const UserSettings::Conflict& conflict : user.capture_conflicts)
        others += (others.empty() ? "" : ", ") +
                  std::string(conflict.mouse ? k_manipulators[conflict.index].name
                                             : k_actions[conflict.index].name);
    if (!others.empty()) user.capture_note = mj::format("{} is also bound to {}", name, others);
}

} // namespace

bool finish_key_capture(UserSettings& user, const SDL_KeyboardEvent& event) {
    if (!user.capture || user.capture->mouse) return false;
    const BindingCapture capture = *user.capture;
    user.capture.reset();
    if (event.scancode == SDL_SCANCODE_ESCAPE && !plain_modifiers(event.mod)) return false;
    const size_t i = capture.index;
    const KeyChord chord = key_chord(event, physical(i));
    const std::string name = key_name(chord, physical(i));
    place(user.settings.keys[i], capture.slot, name);
    user.capture_conflicts.clear();
    for (size_t k = 0; k < k_action_count; ++k) {
        if (k == i || path_action(k) != path_action(i)) continue;
        for (const std::string& other : user.settings.keys[k])
            if (auto parsed = parse_key(other, physical(k)); parsed && same_key(*parsed, chord))
                user.capture_conflicts.push_back({false, k, other});
    }
    note_conflicts(user, name);
    return true;
}

bool finish_button_capture(UserSettings& user, const ButtonChord& chord) {
    if (!user.capture || !user.capture->mouse) return false;
    const BindingCapture capture = *user.capture;
    user.capture.reset();
    const std::string name = button_name(chord);
    place(user.settings.mouse.buttons[capture.index], capture.slot, name);
    user.capture_conflicts.clear();
    for (size_t k = 0; k < k_manipulator_count; ++k) {
        if (k == capture.index) continue;
        for (const std::string& other : user.settings.mouse.buttons[k])
            if (auto parsed = parse_button(other); parsed && *parsed == chord)
                user.capture_conflicts.push_back({true, k, other});
    }
    note_conflicts(user, name);
    return true;
}

SettingsEnvironment process_settings_environment(const std::filesystem::path& command_line) {
    SettingsEnvironment e;
#if defined(_WIN32)
    e.platform = Platform::windows;
#elif defined(__APPLE__)
    e.platform = Platform::macos;
#endif
    e.command_line = command_line;
    e.mj_settings = env("MJ_SETTINGS");
    if (const char* base = SDL_GetBasePath()) e.executable_dir = utf8_path(base);
    e.xdg_config_home = env("XDG_CONFIG_HOME");
    e.home = env("HOME");
    e.appdata = env("APPDATA");
#ifdef _WIN32
    // Without APPDATA (unusual): SDL's answer, "<APPDATA>\mj\", which it creates.
    if (e.appdata.empty())
        if (char* pref = SDL_GetPrefPath("", "mj")) {
            e.appdata = std::string(pref);
            e.appdata.resize(e.appdata.find_last_of("\\/", e.appdata.size() - 2));
            SDL_free(pref);
        }
#endif
    return e;
}

} // namespace mj
