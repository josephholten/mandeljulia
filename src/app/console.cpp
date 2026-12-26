#include "app/console.hpp"

#include "app/widgets.hpp"
#include "core/compat.hpp"
#include "core/coordinates.hpp"

#include <SDL3/SDL_log.h>
#include <imgui.h>

#include <algorithm>
#include <charconv>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace mj {
namespace {

constexpr size_t k_max_lines = 2000;
constexpr size_t k_max_history = 100;

enum class Kind { command, output, info, warning, error };

struct Line {
    Kind kind;
    std::string text;
};

// SDL may log from other threads (the reference orbit job).
struct Log {
    std::mutex mutex;
    std::deque<Line> lines;
    int unseen_problems = 0;
    SDL_LogOutputFunction next = nullptr; // SDL's own output (stderr, the browser console)
    void* next_data = nullptr;
};

Log& log() {
    static Log instance;
    return instance;
}

void add_line(Kind kind, std::string text) {
    Log& l = log();
    const std::scoped_lock lock(l.mutex);
    if (kind == Kind::warning || kind == Kind::error) ++l.unseen_problems;
    l.lines.push_back({kind, std::move(text)});
    while (l.lines.size() > k_max_lines) l.lines.pop_front();
}

void SDLCALL log_output(void*, int category, SDL_LogPriority priority, const char* message) {
    const Kind kind = priority >= SDL_LOG_PRIORITY_ERROR  ? Kind::error
                      : priority == SDL_LOG_PRIORITY_WARN ? Kind::warning
                                                          : Kind::info;
    add_line(kind, message);
    if (log().next) log().next(log().next_data, category, priority, message);
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

constexpr std::string_view k_commands[] = {
    "approach", "center", "clear", "export", "eye", "focus", "get",  "help",    "light", "look",
    "mesh",     "png",    "reset", "save",   "set", "turn",  "undo", "upright", "where"};

void help(const ViewState& state) {
    struct Entry {
        std::string_view command, meaning;
    };
    static constexpr Entry entries[] = {
        {"center c=-0.75+0.1i scale=0.01", "puts a point in the middle; += and -= move it"},
        {"eye z0=0 c=-2", "places the camera (3D), without turning"},
        {"look c=1, look c=-i", "faces a direction; up=z0.im and hidden=c.im (or components, "
                                "up.z0=1+i) settle the other axes"},
        {"look at c=-0.75", "turns to a point (3D), the eye fixed"},
        {"turn yaw=90 pitch=-5", "degrees: right, up; also roll (as E) and, into the 4th "
                                 "dimension, yaw4 pitch4 roll4"},
        {"where", "the view as commands, copied to the clipboard"},
        {"undo", "as Ctrl+Z"},
        {"set fov=70, set fov+=5", "a field (+= -= *= /= for numbers); values are JSON, a bare "
                                   "word a string: set march=distance"},
        {"set speed.move=2", "the keys' speed; also speed.turn, and reset speed"},
        {"get [KEY], reset KEY|all", "a field or object; get alone: all that are not default"},
        {"set fov, center c.im, turn yaw4", "a name without a value puts the wheel on it. Ctrl: "
                                            "10x finer, Esc: let go, Tab: the last ones"},
        {"approach, upright [on|off]", "the 3D navigation aids"},
        {"light, light carry", "the light in front of the eye (3D); riding along there"},
        {"focus, focus lock", "depth of field, focused on what the autofocus point "
                              "(lens.focus_point) shows (3D); kept so"},
        {"save, png", "as the buttons: save (web: link) and screenshot"},
        {"mesh [N] [stl|ply] [Nms], mesh cancel",
         "exports the 3D slice as a mesh at N^3 voxels, working at least N ms per frame; the "
         "defaults are those of quick, export mesh"},
        {"export [WxH] [ssN] [fit|fill] [jan], export cancel",
         "exports a large image, from the settings of quick, export image"},
#ifdef MJ_VIDEO_EXPORT
        {"export video [WxH|720p|1080p|4k|window|x2] [24|30|60|path] [ssN] [shutterN] "
         "[h264|hevc|av1] [mp4|mkv|webm|mov] [encoder=NAME|auto] [frames] [jan], export video "
         "cancel",
         "renders the path into a video, from the settings of quick, export video"},
#endif
        {"clear", "empties this log"},
    };
    for (const Entry& e : entries) {
        add_line(Kind::command, std::string(e.command));
        add_line(Kind::output, mj::format("  {}", e.meaning));
    }
    add_line(Kind::output, mj::format("Points here: {}. Several commands on a line: separated by "
                                      ";. Tab completes, Up/Down walk the history.",
                                      coordinate_help(state.formula)));
}

bool fail(std::string message) {
    add_line(Kind::error, std::move(message));
    return false;
}

// approach and upright: on, off, or the other of the two.
bool toggle(std::string_view verb, std::string_view arguments, std::optional<bool>& wanted,
            ActionSet& actions, Action action) {
    if (arguments.empty())
        add(actions, action);
    else if (arguments == "on" || arguments == "off")
        wanted = arguments == "on";
    else
        return fail(mj::format("{}: expected on, off or nothing", verb));
    return true;
}

// mesh [N] [stl|ply] [Nms], mesh cancel. False on an error.
bool mesh(std::string_view arguments, MeshExportOptions options, OverlayRequests& requests) {
    if (arguments == "cancel") {
        requests.cancel_mesh = true;
        return true;
    }
    while (!arguments.empty()) {
        const size_t space = arguments.find_first_of(" \t");
        const std::string_view word = arguments.substr(0, space);
        arguments = space == std::string_view::npos ? std::string_view()
                                                    : trim(arguments.substr(space + 1));
        int number = 0;
        const auto [end, ec] = std::from_chars(word.data(), word.data() + word.size(), number);
        const std::string_view unit(end, static_cast<size_t>(word.data() + word.size() - end));
        if (ec == std::errc{} && unit.empty() && number >= 8 && number <= k_max_mesh_resolution)
            options.mesh.resolution = number;
        else if (ec == std::errc{} && unit == "ms" && number >= 1 && number <= 1000)
            options.slice_ms = number;
        else if (word == "stl" || word == "ply")
            options.format = word == "stl" ? MeshFormat::stl : MeshFormat::ply;
        else
            return fail(mj::format("mesh: expected a resolution (8 to {}), stl, ply, a time per "
                                   "frame such as 8ms, or cancel",
                                   k_max_mesh_resolution));
    }
    requests.export_mesh = options;
    return true;
}

struct Prompt {
    std::string input;
    std::vector<std::string> history;
    int history_position = -1;        // -1: a new line
    bool clear = false;               // empty the line on the next callback (it stays active)
    const ViewState* state = nullptr; // this frame's, for the completion
};

// Tab: the word before the cursor (core/commands.hpp), completed as far as the candidates agree;
// several are listed.
void complete(ImGuiInputTextCallbackData* data, const ViewState& state) {
    const std::string_view text(data->Buf, static_cast<size_t>(data->CursorPos));
    const auto [start, candidates] = complete_command(text, state, k_commands);
    const std::string word(text.substr(start));
    if (candidates.empty()) return;
    std::string_view common = candidates.front();
    for (std::string_view c : candidates) {
        size_t n = 0;
        while (n < common.size() && n < c.size() && common[n] == c[n]) ++n;
        common = common.substr(0, n);
    }
    // A short name's candidates begin otherwise: replaced only if they agree on more.
    if (common.size() > word.size() || (candidates.size() == 1 && common != word)) {
        data->DeleteChars(static_cast<int>(start), static_cast<int>(word.size()));
        const std::string insert(common);
        data->InsertChars(data->CursorPos, insert.c_str());
        if (candidates.size() == 1 && std::ranges::find(k_commands, insert) != std::end(k_commands))
            data->InsertChars(data->CursorPos, " ");
        return;
    }
    std::string list;
    for (std::string_view c : candidates) list += mj::format("{}  ", c);
    add_line(Kind::output, list);
}

int prompt_callback(ImGuiInputTextCallbackData* data) {
    auto& prompt = *static_cast<Prompt*>(data->UserData);
    if (data->EventFlag == ImGuiInputTextFlags_CallbackAlways) {
        if (prompt.clear) data->DeleteChars(0, data->BufTextLen);
        prompt.clear = false;
    } else if (data->EventFlag == ImGuiInputTextFlags_CallbackCompletion) {
        complete(data, *prompt.state);
    } else if (data->EventFlag == ImGuiInputTextFlags_CallbackHistory) {
        const int count = static_cast<int>(prompt.history.size());
        int& p = prompt.history_position;
        if (data->EventKey == ImGuiKey_UpArrow)
            p = p < 0 ? count - 1 : std::max(p - 1, 0);
        else if (data->EventKey == ImGuiKey_DownArrow && p >= 0)
            p = p + 1 < count ? p + 1 : -1;
        data->DeleteChars(0, data->BufTextLen);
        if (p >= 0) data->InsertChars(0, prompt.history[static_cast<size_t>(p)].c_str());
    }
    return 0;
}

} // namespace

void install_console_log() {
    SDL_GetLogOutputFunction(&log().next, &log().next_data);
    SDL_SetLogOutputFunction(log_output, nullptr);
}

void uninstall_console_log() {
    SDL_LogOutputFunction current = nullptr;
    void* data = nullptr;
    SDL_GetLogOutputFunction(&current, &data);
    if (current == log_output) SDL_SetLogOutputFunction(log().next, log().next_data);
}

int unseen_console_problems() {
    const std::scoped_lock lock(log().mutex);
    return log().unseen_problems;
}

void log_command(std::string_view line) {
    add_line(Kind::command, mj::format("> {}", trim(line)));
}

bool run_command(std::string_view command, ViewState& state, Speeds& speeds,
                 const Steering& steering, const MeshExportOptions& mesh_options,
                 OverlayRequests& requests) {
    OverlayAction& action = requests.action;
    const size_t space = command.find_first_of(" \t");
    const std::string_view verb = command.substr(0, space);
    const std::string_view rest =
        space == std::string_view::npos ? std::string_view() : trim(command.substr(space + 1));
    const auto view_command = [&](std::string_view name, std::string_view arguments) {
        auto result = run_view_command(state, speeds, steering, name, arguments);
        if (!result) return fail(result.error().message);
        if (!result->output.empty()) add_line(Kind::output, result->output);
        if (result->copy && ImGui::GetCurrentContext())
            ImGui::SetClipboardText(result->output.c_str());
        requests.dial = std::move(result->dial);
        return true;
    };
    if (is_view_command(verb)) return view_command(verb, rest);
    if (verb == "help" || verb == "?") {
        help(state);
    } else if (verb == "clear") {
        const std::scoped_lock lock(log().mutex);
        log().lines.clear();
    } else if (verb == "undo") {
        add(requests.actions, Action::undo);
    } else if (verb == "approach") {
        return toggle(verb, rest, requests.approach, requests.actions, Action::approach);
    } else if (verb == "upright") {
        return toggle(verb, rest, requests.upright, requests.actions, Action::upright);
    } else if (verb == "light") {
        if (rest.empty())
            action = OverlayAction::light;
        else if (rest == "carry")
            action = OverlayAction::carry_light;
        else
            return fail("light: expected nothing or carry (set light. has its settings)");
    } else if (verb == "save") {
        action = OverlayAction::save;
    } else if (verb == "png" || verb == "screenshot") {
        action = OverlayAction::screenshot;
    } else if (verb == "focus") {
        if (rest.empty())
            action = OverlayAction::focus;
        else if (rest == "lock")
            add(requests.actions, Action::autofocus_lock);
        else
            return fail("focus: expected nothing or lock");
    } else if (verb == "mesh") {
        return mesh(rest, mesh_options, requests);
    } else if (verb == "export" && (rest == "video" || rest.starts_with("video "))) {
#ifdef MJ_VIDEO_EXPORT
        if (std::string error = export_video_command(trim(rest.substr(5)), requests.video_export);
            !error.empty())
            return fail(std::move(error));
#else
        return fail("export video: not in the browser (no video encoder here)");
#endif
    } else if (verb == "export") {
        if (std::string error = export_image_command(rest, requests.image_export); !error.empty())
            return fail(std::move(error));
    } else if (command.find('=') != std::string_view::npos) {
        return view_command("set", command); // a bare KEY=VALUE, as mjrender --set takes it
    } else {
        return fail(mj::format("unknown command \"{}\" (help lists them)", verb));
    }
    return true;
}

void draw_console(const ViewState& state, OverlayRequests& requests, bool focus) {
    static Prompt prompt;
    static bool greeted = false;
    if (!greeted) {
        add_line(Kind::output, "help lists the commands");
        greeted = true;
    }
    const float footer = ImGui::GetFrameHeightWithSpacing();
    if (ImGui::BeginChild("log", ImVec2(0.0f, -footer), ImGuiChildFlags_None,
                          ImGuiWindowFlags_None)) {
        const std::scoped_lock lock(log().mutex);
        log().unseen_problems = 0;
        for (const Line& line : log().lines) {
            const ImVec4 color = line.kind == Kind::error     ? ImVec4(1.0f, 0.45f, 0.4f, 1.0f)
                                 : line.kind == Kind::warning ? ImVec4(1.0f, 0.85f, 0.35f, 1.0f)
                                 : line.kind == Kind::command ? ImVec4(0.55f, 0.8f, 1.0f, 1.0f)
                                 : line.kind == Kind::info    ? ImVec4(0.6f, 0.6f, 0.6f, 1.0f)
                                                              : ImVec4(0.9f, 0.9f, 0.9f, 1.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::TextWrapped("%s", line.text.c_str());
            ImGui::PopStyleColor();
        }
        // Follow new lines unless scrolled back.
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f) ImGui::SetScrollHereY(1.0f);
    }
    ImGui::EndChild();

    prompt.state = &state;
    if (focus) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(-FLT_MIN);
    constexpr ImGuiInputTextFlags flags =
        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackCompletion |
        ImGuiInputTextFlags_CallbackHistory | ImGuiInputTextFlags_CallbackAlways;
    // Enter keeps the line active, so typing goes on: no focus round trip, which would stop
    // and restart SDL's text input (and close and reopen a phone's on-screen keyboard).
    ImGuiIO& io = ImGui::GetIO();
    const bool keep_active = io.ConfigInputTextEnterKeepActive;
    io.ConfigInputTextEnterKeepActive = true;
    const bool entered = input_text("##command", prompt.input, flags, prompt_callback, &prompt);
    io.ConfigInputTextEnterKeepActive = keep_active;
    if (entered) {
        if (!trim(prompt.input).empty()) {
            requests.command = prompt.input;
            if (prompt.history.empty() || prompt.history.back() != prompt.input)
                prompt.history.push_back(prompt.input);
            if (prompt.history.size() > k_max_history) prompt.history.erase(prompt.history.begin());
        }
        prompt.input.clear();
        prompt.clear = true;
        prompt.history_position = -1;
    }
}

} // namespace mj
