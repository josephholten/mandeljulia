#include "core/help.hpp"

#include "core/compat.hpp"
#include "core/coordinates.hpp"
#include "core/dial.hpp"
#include "core/field_catalogue.hpp"
#include "core/fields.hpp"
#include "core/settings.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>

namespace mj {
namespace {

using Kind = HelpRow::Kind;

// --- the commands ----------------------------------------------------------------------------

struct Form {
    std::string_view form, meaning; // an empty form: a remark
};

struct CommandHelp {
    std::string_view group, name, summary;
    std::span<const Form> forms;
    std::span<const std::string_view> examples;
};

constexpr Form k_center[] = {
    {"center NAME=VALUE ...", "that point in the middle, without turning; what is left out stays"},
    {"center NAME+=VALUE", "moves by that much; also -="},
    {"center scale=VALUE", "the zoom: half the view's height; also *= and /="},
    {"center NAME", "puts the wheel on one coordinate, or on scale"},
    {"center", "shows where the middle is"}};
constexpr std::string_view k_center_examples[] = {"center c=-0.7436+0.1318i scale=1e-6",
                                                  "center c.re+=0.01", "center scale/=10"};
constexpr Form k_eye[] = {
    {"eye NAME=VALUE ...", "the camera at that point, without turning; also += and -="},
    {"eye scale=VALUE", "moves the centre along the view instead, the camera staying"},
    {"eye NAME", "puts the wheel on one coordinate"},
    {"eye", "shows where the camera is"},
    {"", "3D only."}};
constexpr std::string_view k_eye_examples[] = {"eye z0=0 c=-2", "eye c.re"};
constexpr Form k_look[] = {
    {"look NAME=VALUE ...", "faces that direction; what is left out is 0"},
    {"look at NAME=VALUE ...",
     "3D: turns to a point, which becomes the centre; the camera stays, and what is left out is "
     "the present centre's"},
    {"... up=AXIS hidden=AXIS",
     "which way is up, and which direction is left out: an axis such as z0.im or -c.re, or "
     "components, up.z0=1+i"},
    {"look", "shows the present directions"}};
constexpr std::string_view k_look_examples[] = {"look c=1", "look c=1 up=z0.im hidden=c.im",
                                                "look at c=-0.75"};
constexpr Form k_turn[] = {
    {"turn ANGLE=DEGREES ...", "turns by exact angles, in the order written"},
    {"turn ANGLE", "puts the wheel on that angle"},
    {"", "yaw turns right, pitch up, roll as the E key. yaw4, pitch4 and roll4 do the same into "
         "the hidden fourth direction."}};
constexpr std::string_view k_turn_examples[] = {"turn yaw=90 pitch=-5", "turn yaw4"};
constexpr Form k_mandelbrot[] = {
    {"mandelbrot", "the flat picture of the Mandelbrot set, z0 = 0, all of it"},
    {"", "Only the view changes, not the colours. With formula burning_ship or tricorn it is their "
         "set."}};
constexpr Form k_julia[] = {
    {"julia c=VALUE", "the flat picture of the Julia set of that c; also c.re, c.im, += and -="},
    {"julia", "that of the c in the middle of the view"},
    {"", "Only the view changes, not the colours. With formula burning_ship or tricorn it is their "
         "set."}};
constexpr std::string_view k_julia_examples[] = {"julia c=-0.8+0.156i", "julia c=i"};
constexpr Form k_cut[] = {
    {"cut", "a cut that faces you and moves along with the camera; the wheel is on its depth"},
    {"cut depth=VALUE", "that cut at a depth: 0 is at the camera, 1 the centre of the view; also "
                        "+= -= *= /="},
    {"cut NAME=VALUE",
     "a cut that stays at that coordinate, and the view turns to face it; also += "
     "and -="},
    {"cut NAME", "the same where that cut is, or through the centre; the wheel moves it"},
    {"cut mandelbrot", "the Mandelbrot set as the cut face of the 3D shape; sets the view too"},
    {"cut flip", "keeps the other side; the view stays"},
    {"cut off", "no cut"},
    {"", "3D only. A cut in any other direction: help set divider."}};
constexpr std::string_view k_cut_examples[] = {"cut", "cut depth=0.7", "cut z0.re=0",
                                               "cut mandelbrot"};
constexpr Form k_where[] = {
    {"where", "shows the view as commands that bring it back, and copies them"}};
constexpr Form k_undo[] = {{"undo", "takes back the last change, as Ctrl+Z"}};
constexpr Form k_get[] = {{"get", "every setting that is not the default"},
                          {"get NAME", "one setting, or a group as JSON"}};
constexpr std::string_view k_get_examples[] = {"get fov", "get raymarch"};
constexpr Form k_reset[] = {{"reset NAME", "a setting or a whole group back to the default"},
                            {"reset all", "everything, the view too"},
                            {"reset speed", "the speeds of the keys"}};
constexpr std::string_view k_reset_examples[] = {"reset fov", "reset raymarch"};
constexpr Form k_approach[] = {
    {"approach", "on, or off again"},
    {"approach on, approach off", ""},
    {"", "3D: while it is on, moving forward stops just before the set instead of flying in."}};
constexpr Form k_upright[] = {
    {"upright", "on, or off again"},
    {"upright on, upright off", ""},
    {"", "3D: while it is on, the picture never tilts: Im z0 (or y) stays up."}};
constexpr Form k_light[] = {{"light", "puts the light in front of the camera"},
                            {"light carry", "it moves along with the camera, until the same again"},
                            {"", "3D only."}};
constexpr Form k_focus[] = {
    {"focus", "depth of field, sharp at what lens.focus_point shows (the middle unless picked)"},
    {"focus lock", "keeps it sharp there as the view moves, until the same again"},
    {"", "3D only."}};
constexpr Form k_save[] = {{"save", "writes the state file (in the browser: copies a link to the "
                                    "view and downloads the state)"}};
constexpr Form k_png[] = {{"png", "saves a screenshot; the PNG also holds the state"}};
constexpr Form k_mesh[] = {{"mesh [N] [stl|ply] [Nms]",
                            "exports the 3D view as a mesh of N x N x N cells, working at "
                            "least so many ms per frame"},
                           {"mesh cancel", "stops it"},
                           {"", "What is left out is as in the quick tab, export mesh."}};
constexpr std::string_view k_mesh_examples[] = {"mesh 256 stl"};
constexpr Form k_export[] = {
    {"export [WxH] [ssN] [fit|fill] [jan]",
     "a large image: its size, N x N samples per pixel, how the view is framed, Jan's screenshot "
     "quality"},
    {"export video [SIZE] [RATE] [ssN] [shutterN] [CODEC] [FORMAT] [encoder=NAME|auto] [frames] "
     "[jan]",
     "the open path as a video (not in the browser)"},
    {"", "SIZE: WxH, 720p, 1080p, 4k, window or x2. RATE: 24, 30, 60 or path. CODEC: h264, hevc or "
         "av1. FORMAT: mp4, mkv, webm or mov. frames: PNG frames instead."},
    {"export cancel, export video cancel", "stops it"},
    {"", "What is left out is as in the quick tab, export image and export video."}};
constexpr std::string_view k_export_examples[] = {"export 3840x2160 ss2",
                                                  "export video 1080p 60 av1 webm"};
constexpr Form k_clear[] = {{"clear", "empties the log"}};
constexpr Form k_help[] = {{"help", "the commands"},
                           {"help COMMAND", "one command, its forms and examples"},
                           {"help set", "the groups of settings"},
                           {"help set NAME", "a group's settings, or one setting in full"},
                           {"help WORDS", "searches the settings and commands"}};
constexpr std::string_view k_help_examples[] = {"help center", "help set raymarch", "help march",
                                                "help shadow"};
constexpr Form k_set[] = {
    {"set NAME=VALUE", "changes a setting; numbers also take += -= *= /="},
    {"set NAME", "a setting: puts the wheel on it; a group: lists it"},
    {"", "A short name is enough where only one setting has it: fov for raymarch.fov."}};

constexpr CommandHelp k_commands[] = {
    {"view", "center", "puts a point in the middle, and zooms", k_center, k_center_examples},
    {"view", "eye", "places the camera (3D)", k_eye, k_eye_examples},
    {"view", "look", "faces a direction or a point", k_look, k_look_examples},
    {"view", "turn", "turns by an angle", k_turn, k_turn_examples},
    {"view", "mandelbrot", "the flat Mandelbrot set", k_mandelbrot, {}},
    {"view", "julia", "the flat Julia set of a c", k_julia, k_julia_examples},
    {"view", "where", "the view as commands, copied to the clipboard", k_where, {}},
    {"settings", "set", "changes a setting, or puts the mouse wheel on it", k_set, {}},
    {"settings", "get", "shows a setting, or all that are not default", k_get, k_get_examples},
    {"settings", "reset", "a setting, a group or all back to the default", k_reset,
     k_reset_examples},
    {"settings", "undo", "takes back the last change", k_undo, {}},
    {"3D aids", "cut", "cuts the set open and shows its inside", k_cut, k_cut_examples},
    {"3D aids", "approach", "moving stops before the set", k_approach, {}},
    {"3D aids", "upright", "the picture never tilts", k_upright, {}},
    {"3D aids", "light", "the light in front of the camera", k_light, {}},
    {"3D aids", "focus", "depth of field, focused on the middle", k_focus, {}},
    {"files", "save", "writes the state file", k_save, {}},
    {"files", "png", "a screenshot", k_png, {}},
    {"files", "export", "a large image, or a video of a path", k_export, k_export_examples},
    {"files", "mesh", "the 3D view as a mesh, for printing", k_mesh, k_mesh_examples},
    {"console", "help", "this list, or more about a word", k_help, k_help_examples},
    {"console", "clear", "empties the log", k_clear, {}},
};

const CommandHelp* find_command(std::string_view name) {
    const auto found = std::ranges::find(k_commands, name, &CommandHelp::name);
    return found == std::end(k_commands) ? nullptr : &*found;
}

// --- rows ------------------------------------------------------------------------------------

HelpRow text_row(std::string text) {
    HelpRow row;
    row.text = std::move(text);
    return row;
}

HelpRow heading(std::string_view name, std::string_view text) {
    HelpRow row;
    row.kind = Kind::heading;
    row.name = name;
    row.text = text;
    return row;
}

HelpRow entry(std::string_view name, std::string_view text, std::string command) {
    HelpRow row;
    row.kind = Kind::entry;
    row.name = name;
    row.text = text;
    row.command = std::move(command);
    return row;
}

HelpRow example(std::string text) {
    HelpRow row = text_row(std::move(text));
    row.kind = Kind::example;
    return row;
}

HelpRow command_row(const CommandHelp& command) {
    return entry(command.name, command.summary, mj::format("help {}", command.name));
}

std::string not_now(std::string_view condition) {
    return condition.empty() ? "" : mj::format("no effect now, needs {}", condition);
}

const ViewState& defaults() {
    static const ViewState state;
    return state;
}

double speed_value(const Speeds& speeds, std::string_view path) {
    return path == "speed.move" ? speeds.move : speeds.turn;
}

bool is_speed_name(std::string_view path) {
    return speed_info(path) != nullptr;
}

// A row of a list; `shown` is the name to show. In a group's own list (`own`) the group's
// condition is said once, above.
HelpRow setting_row(const FieldInfo& info, std::string_view shown, const ViewState& state,
                    const Speeds& speeds, bool own) {
    if (info.path == "speed" || is_group(info.path)) {
        HelpRow row = entry(shown, info.summary, mj::format("help set {}", info.path));
        if (info.path == "speed") {
            row.changed = speeds != Speeds{};
        } else {
            row.changed = field_json(state, info.path) != field_json(defaults(), info.path);
            row.note = not_now(field_condition(info.path, &state, own));
        }
        return row;
    }
    HelpRow row;
    row.kind = Kind::field;
    row.name = shown;
    row.range = range_text(info.path);
    row.text = info.summary;
    if (is_speed_name(info.path)) {
        row.value = mj::format("{:.4g}", speed_value(speeds, info.path));
        row.changed = speed_value(speeds, info.path) != speed_value(Speeds{}, info.path);
        row.command = mj::format("set {}", info.path);
        return row;
    }
    row.value = value_text(state, info.path);
    row.changed = field_json(state, info.path) != field_json(defaults(), info.path);
    row.note = not_now(field_condition(info.path, &state, own));
    // What the wheel cannot turn (a vector, a colour, a text) shows itself in full.
    row.command =
        mj::format("{} {}", number_field(state, info.path) ? "set" : "help set", info.path);
    return row;
}

// --- one group, one field --------------------------------------------------------------------

std::string_view last_name(std::string_view path) {
    return path.substr(path.rfind('.') + 1); // npos + 1 == 0
}

// Whether `path` is directly inside `group` ("": at the top).
bool is_member(std::string_view path, std::string_view group) {
    if (!group.empty()) {
        if (!path.starts_with(group) || path.size() <= group.size() || path[group.size()] != '.')
            return false;
        path.remove_prefix(group.size() + 1);
    }
    return path.find('.') == std::string_view::npos;
}

void group_rows(std::vector<HelpRow>& rows, const FieldInfo& group, const ViewState& state,
                const Speeds& speeds) {
    HelpRow top = heading(group.path, group.summary);
    top.note = not_now(field_condition(group.path, &state));
    rows.push_back(std::move(top));
    if (!group.detail.empty()) rows.push_back(text_row(std::string(group.detail)));
    std::string_view first; // the first single setting, as an example
    const auto add = [&](const FieldInfo& info) {
        rows.push_back(setting_row(info, last_name(info.path), state, speeds, true));
        if (first.empty() && !is_group(info.path)) first = info.path;
    };
    if (group.path == "speed") {
        add(*speed_info("speed.move"));
        add(*speed_info("speed.turn"));
    } else {
        for (const FieldInfo& info : field_catalogue())
            if (is_member(info.path, group.path)) add(info);
    }
    rows.push_back(text_row(mj::format("* differs from the default. A click puts the wheel on a "
                                       "setting; help set {} tells all about one.",
                                       first)));
}

void overview_rows(std::vector<HelpRow>& rows, const ViewState& state, const Speeds& speeds) {
    rows.push_back(heading("groups", "a click or help set GROUP lists one"));
    for (const FieldInfo& info : field_catalogue())
        if (is_member(info.path, "") && is_group(info.path))
            rows.push_back(setting_row(info, info.path, state, speeds, false));
    rows.push_back(setting_row(*speed_info("speed"), "speed", state, speeds, false));
    rows.push_back(heading("single settings", "a click puts the wheel on one"));
    for (const FieldInfo& info : field_catalogue())
        if (is_member(info.path, "") && !is_group(info.path))
            rows.push_back(setting_row(info, info.path, state, speeds, false));
    rows.push_back(heading("set", find_command("set")->summary));
    for (const Form& form : k_set)
        rows.push_back(form.form.empty() ? text_row(std::string(form.meaning))
                                         : entry(form.form, form.meaning, ""));
    rows.push_back(text_row("* differs from the default. help set NAME tells all about one, "
                            "help WORD searches."));
}

std::string limits_text(double min, double max) {
    if (!std::isfinite(min) && !std::isfinite(max)) return "none";
    if (!std::isfinite(max)) return mj::format("from {:.6g}", min);
    if (!std::isfinite(min)) return mj::format("up to {:.6g}", max);
    return mj::format("{:.6g} to {:.6g}", min, max);
}

// A value to try: another one than the default, in the useful range.
std::string example_value(const FieldInfo& info) {
    if (!info.example.empty()) return std::string(info.example);
    const auto field = number_field(defaults(), info.path);
    if (!field) return value_text(defaults(), info.path);
    NumberField other = *field;
    if (field->kind == NumberField::Kind::boolean || field->kind == NumberField::Kind::choice) {
        other.value = field->value == 0.0 ? 1.0 : 0.0;
        return number_text(other);
    }
    // Ten turns of the wheel, or one, up or else down.
    for (const double steps : {10.0, -10.0, 1.0, -1.0}) {
        ViewState state;
        Speeds speeds;
        Dial dial{Dial::Kind::field, std::string(info.path), 0.0, 0.0};
        if (!turn_dial(dial, state, speeds, {}, steps)) continue;
        other.value = number_field(state, info.path)->value;
        if (field->kind == NumberField::Kind::real) {
            const double size = std::pow(10.0, std::floor(std::log10(std::abs(other.value))) - 1.0);
            if (std::isfinite(size) && size > 0.0)
                other.value = std::round(other.value / size) * size;
        }
        if (other.value != field->value && other.value >= info.useful.min &&
            other.value <= info.useful.max)
            break;
    }
    return number_text(other);
}

// The choices of an enumeration or switch. The heading leaves the value to the mark, which the
// console keeps up to date.
void choice_rows(std::vector<HelpRow>& rows, const FieldInfo& info, const ViewState& state) {
    HelpRow top = heading(info.path, info.summary);
    top.note = not_now(field_condition(info.path, &state));
    rows.push_back(std::move(top));
    NumberField field = *number_field(state, info.path);
    const std::string now = number_text(field), usual = value_text(defaults(), info.path);
    for (int i = static_cast<int>(field.min); i <= static_cast<int>(field.max); ++i) {
        field.value = i;
        HelpRow row;
        row.kind = Kind::choice;
        row.name = number_text(field);
        row.text = field.kind == NumberField::Kind::boolean
                       ? (i ? "on" : "off")
                       : std::string(info.meanings[static_cast<size_t>(i)]);
        if (row.name == usual) row.note = "the default";
        row.setting = info.path;
        row.current = row.name == now;
        row.command = mj::format("set {}={}", info.path, row.name);
        rows.push_back(std::move(row));
    }
}

void field_rows(std::vector<HelpRow>& rows, const FieldInfo& info, const ViewState& state,
                const Speeds& speeds) {
    const std::string path(info.path);
    const bool speed = is_speed_name(path);
    const HelpRow now = setting_row(info, path, state, speeds, false);
    const auto field = number_field(defaults(), path);
    const bool choices = field && (field->kind == NumberField::Kind::choice ||
                                   field->kind == NumberField::Kind::boolean);
    if (choices) {
        choice_rows(rows, info, state);
    } else {
        HelpRow top = now;
        top.range = top.changed ? "" : "the default";
        top.command.clear();
        rows.push_back(std::move(top));
    }
    if (!info.detail.empty()) rows.push_back(text_row(std::string(info.detail)));

    if (now.changed && !choices)
        rows.push_back(entry("default",
                             speed ? mj::format("{:.4g}", speed_value(Speeds{}, path))
                                   : value_text(defaults(), path),
                             mj::format("reset {}", path)));
    if (speed) {
        rows.push_back(entry("limits", now.range, ""));
    } else if (!field) {
        rows.push_back(entry("form", now.range, ""));
    } else if (!choices) {
        rows.push_back(entry("useful", now.range, ""));
        rows.push_back(entry("limits", limits_text(field->min, field->max), ""));
    }
    if (const std::string when = speed ? "" : field_condition(path); !when.empty())
        rows.push_back(entry("needs", when, ""));

    // The short name, coordinates aside ("set c" is refused).
    const std::string_view last = last_name(path);
    if (const auto found = resolve_field(last);
        found && *found == path && last != path && !is_coordinate_name(last))
        rows.push_back(entry("short name", last, ""));
    rows.push_back(example(mj::format("set {}={}", path, speed ? "2" : example_value(info))));
    if (speed || field)
        rows.push_back(entry(mj::format("set {}", path),
                             "alone puts the mouse wheel on it (Ctrl: 10x finer, Esc: lets go)",
                             now.command));
}

// --- commands --------------------------------------------------------------------------------

void command_rows(std::vector<HelpRow>& rows, const CommandHelp& command, const ViewState& state) {
    rows.push_back(heading(command.name, command.summary));
    for (const Form& form : command.forms)
        rows.push_back(form.form.empty() ? text_row(std::string(form.meaning))
                                         : entry(form.form, form.meaning, ""));
    if (command.name == "center" || command.name == "eye" || command.name == "look")
        rows.push_back(text_row(
            mj::format("NAME, in this formula: {}. A complex VALUE is written -0.7436+0.1318i.",
                       coordinate_help(state.formula))));
    if (command.name == "cut")
        rows.push_back(text_row(
            mj::format("NAME, in this formula: {}, {}, {} or {}.",
                       coordinate_name(state.formula, 0), coordinate_name(state.formula, 1),
                       coordinate_name(state.formula, 2), coordinate_name(state.formula, 3))));
    for (const std::string_view line : command.examples) rows.push_back(example(std::string(line)));
}

// --- search ----------------------------------------------------------------------------------

std::string lowercase(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::vector<std::string> words(std::string_view text) {
    std::vector<std::string> out;
    std::string word;
    for (const char c : lowercase(text) + " ") {
        if (c != ' ' && c != '\t') {
            word += c;
        } else if (!word.empty()) {
            out.push_back(std::move(word));
            word.clear();
        }
    }
    return out;
}

bool mentions(std::string_view text, const std::vector<std::string>& wanted) {
    const std::string where = lowercase(text);
    return std::ranges::all_of(
        wanted, [&](const std::string& word) { return where.find(word) != std::string::npos; });
}

// The settings (and the commands, unless only settings are asked for) that mention every word:
// first those named so.
std::vector<HelpRow> search(std::string_view topic, bool commands, const ViewState& state,
                            const Speeds& speeds) {
    const std::vector<std::string> wanted = words(topic);
    std::vector<HelpRow> named, others;
    if (wanted.empty()) return named;
    if (commands)
        for (const CommandHelp& command : k_commands) {
            std::string text = mj::format("{} {}", command.name, command.summary);
            for (const Form& form : command.forms)
                text += mj::format(" {} {}", form.form, form.meaning);
            if (mentions(command.name, wanted))
                named.push_back(command_row(command));
            else if (mentions(text, wanted))
                others.push_back(command_row(command));
        }
    const auto look_at = [&](const FieldInfo& info) {
        std::string text =
            mj::format("{} {} {} {}", info.path, info.summary, info.detail, info.unit);
        if (const auto field = number_field(defaults(), info.path);
            field && field->kind == NumberField::Kind::choice)
            for (size_t i = 0; i < field->names.size(); ++i)
                text += mj::format(" {} {}", field->names[i], info.meanings[i]);
        if (mentions(last_name(info.path), wanted))
            named.push_back(setting_row(info, info.path, state, speeds, false));
        else if (mentions(text, wanted))
            others.push_back(setting_row(info, info.path, state, speeds, false));
    };
    for (const FieldInfo& info : field_catalogue()) look_at(info);
    for (const std::string_view path : {"speed", "speed.move", "speed.turn"})
        look_at(*speed_info(path));
    named.insert(named.end(), others.begin(), others.end());
    return named;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

} // namespace

std::string help_text(const HelpRow& row) {
    const std::string_view mark = row.changed ? "* " : "  ";
    const std::string note = row.note.empty() ? "" : mj::format(" ({})", row.note);
    switch (row.kind) {
    case Kind::text:
        return row.text;
    case Kind::heading:
        return mj::format("{}:{}{}{}", row.name, row.text.empty() ? "" : " ", row.text, note);
    case Kind::entry:
        return mj::format("{}{:<11} {}{}", mark, row.name, row.text, note);
    case Kind::choice:
        return mj::format("{}{:<16} {}{}", row.current ? "> " : "  ", row.name, row.text, note);
    case Kind::field:
        return mj::format("{}{} = {}{}\n      {}{}", mark, row.name, row.value,
                          row.range.empty() ? "" : mj::format("  ({})", row.range), row.text, note);
    case Kind::example:
        return mj::format("  e.g. {}", row.text);
    }
    return "";
}

std::string help_text(std::span<const HelpRow> rows) {
    std::string out;
    for (const HelpRow& row : rows) out += (out.empty() ? "" : "\n") + help_text(row);
    return out;
}

std::span<const std::string_view> command_names() {
    static const auto names = [] {
        std::array<std::string_view, std::size(k_commands)> out;
        std::ranges::transform(k_commands, out.begin(), &CommandHelp::name);
        std::ranges::sort(out);
        return out;
    }();
    return names;
}

std::string_view command_summary(std::string_view name) {
    const CommandHelp* command = find_command(name);
    return command ? command->summary : std::string_view();
}

std::string range_text(std::string_view path) {
    const FieldInfo* info = speed_info(path) ? speed_info(path) : field_info(path);
    if (!info || is_group(path)) return "";
    const auto with_unit = [&](std::string text) {
        return info->unit.empty() ? text : mj::format("{} {}", text, info->unit);
    };
    if (const auto field = number_field(defaults(), path)) {
        if (field->kind == NumberField::Kind::boolean) return "true | false";
        if (field->kind == NumberField::Kind::choice) {
            std::string out;
            for (const std::string_view name : field->names)
                out += mj::format("{}{}", out.empty() ? "" : " | ", name);
            return out;
        }
    }
    if (path == "slice") return "2 | 3";
    if (info->useful.max > info->useful.min)
        return with_unit(mj::format("{:.6g} to {:.6g}", info->useful.min, info->useful.max));
    const std::string json = field_json(defaults(), path).value_or("");
    if (json.starts_with('"')) return "a formula in u";
    if (path == "frame.axes") return "four columns of 4 numbers";
    return std::ranges::count(json, ',') == 2 ? "[red, green, blue], each 0 to 1" : "4 numbers";
}

std::vector<HelpRow> settings_help(std::string_view path, const ViewState& state,
                                   const Speeds& speeds) {
    std::vector<HelpRow> rows;
    const FieldInfo* info = speed_info(path) ? speed_info(path) : field_info(path);
    if (!info)
        overview_rows(rows, state, speeds);
    else if (path == "speed" || is_group(path))
        group_rows(rows, *info, state, speeds);
    else
        field_rows(rows, *info, state, speeds);
    return rows;
}

std::vector<HelpRow> dial_help(std::string_view path, const ViewState& state) {
    std::vector<HelpRow> rows;
    const FieldInfo* info = field_info(path);
    const auto field = number_field(state, path);
    if (!info || !field) return rows;
    if (field->kind == NumberField::Kind::boolean || field->kind == NumberField::Kind::choice) {
        choice_rows(rows, *info, state);
        return rows;
    }
    HelpRow row = heading(path, mj::format("{}; now {}, useful {}", info->summary,
                                           number_text(*field), range_text(path)));
    row.note = not_now(field_condition(path, &state));
    rows.push_back(std::move(row));
    return rows;
}

Result<std::vector<HelpRow>> help(std::string_view topic, const ViewState& state,
                                  const Speeds& speeds) {
    topic = trim(topic);
    std::vector<HelpRow> rows;
    if (topic.empty()) {
        std::string_view group;
        for (const CommandHelp& command : k_commands) {
            if (command.group != group) {
                group = command.group;
                rows.push_back(heading(group, ""));
            }
            rows.push_back(command_row(command));
        }
        rows.push_back(text_row("help COMMAND tells more, help set lists the settings, help WORD "
                                "searches. A click or tap on a line does the same."));
        rows.push_back(text_row("Several commands on a line: separated by ;. Tab completes, "
                                "Up/Down walk the history."));
        return rows;
    }

    const size_t space = topic.find_first_of(" \t");
    const std::string_view first = topic.substr(0, space);
    const std::string_view rest =
        space == std::string_view::npos ? std::string_view() : trim(topic.substr(space));
    const bool settings = first == "set" || ((first == "get" || first == "reset") && !rest.empty());
    if (settings && rest.empty()) return settings_help("", state, speeds);
    if (!settings) {
        const CommandHelp* command = find_command(first == "?"            ? "help"
                                                  : first == "screenshot" ? "png"
                                                                          : first);
        // The rest may be the command's own words: "help look at", "help export video".
        if (command) {
            command_rows(rows, *command, state);
            // "light" is a group too.
            if (field_info(command->name)) {
                rows.push_back(heading("settings", "a click or help set NAME lists them"));
                rows.push_back(
                    setting_row(*field_info(command->name), command->name, state, speeds, false));
            }
            return rows;
        }
    }

    // help set NAME; help NAME, where that is clear. "set fov=70" copied behind help works too.
    std::string_view name = settings ? rest : topic;
    name = trim(name.substr(0, name.find_first_of("=+*/")));
    if (speed_info(name)) return settings_help(name, state, speeds);
    if (is_coordinate_name(name)) {
        rows.push_back(text_row(mj::format("{0} is a coordinate of the view: center {0}=... moves "
                                           "there.",
                                           name)));
        rows.push_back(command_row(*find_command("center")));
        return rows;
    }
    if (const auto path = resolve_field(name_in_view(state, name))) {
        rows = settings_help(*path, state, speeds);
        if (*path == "surface.palette" && name == "palette")
            rows.push_back(text_row("The 2D colouring is the group palette: palette.frequency and "
                                    "palette.phase."));
        return rows;
    }
    std::vector<HelpRow> found = search(settings ? rest : topic, !settings, state, speeds);
    if (found.empty())
        return mj::unexpected(Error{mj::format("help: nothing mentions \"{}\" (help lists the "
                                               "commands, help set the settings)",
                                               settings ? rest : topic)});
    rows.push_back(heading(settings ? rest : topic, mj::format("mentioned by {}", found.size())));
    rows.insert(rows.end(), std::make_move_iterator(found.begin()),
                std::make_move_iterator(found.end()));
    return rows;
}

} // namespace mj
