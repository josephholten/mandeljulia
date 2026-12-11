#include "app/console.hpp"

#include "app/widgets.hpp"
#include "core/compat.hpp"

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

// apply_setting speaks of --set, the command-line option.
std::string without_prefix(std::string_view message) {
    return std::string(message.starts_with("--set ") ? message.substr(6) : message);
}

// field_json writes objects and the axes over several lines; one line here.
std::string one_line(std::string_view json) {
    std::string out;
    bool space = false;
    for (const char c : json) {
        if (c == '\n' || c == ' ') {
            space = true;
            continue;
        }
        if (space && !out.empty() && out.back() != '[' && out.back() != '{' && c != ']' && c != '}')
            out += ' ';
        space = false;
        out += c;
    }
    return out;
}

// Every key a command takes: fields and objects, as dotted paths.
const std::vector<std::string>& all_keys() {
    static const std::vector<std::string> keys = [] {
        std::vector<std::string> out;
        for (const FieldText& field : list_fields(ViewState{})) {
            std::string path = field.path.substr(0, field.path.find('['));
            for (size_t dot = path.find('.'); dot != std::string::npos;
                 dot = path.find('.', dot + 1))
                out.push_back(path.substr(0, dot));
            out.push_back(std::move(path));
        }
        std::ranges::sort(out);
        // Not std::ranges::unique: its subrange breaks Clang 14 with libstdc++ 11 (Ubuntu 22.04).
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }();
    return keys;
}

constexpr std::string_view k_commands[] = {"clear", "export", "focus", "get",  "help",
                                           "mesh",  "png",    "reset", "save", "set"};

void help() {
    for (const char* line : {
             "set KEY VALUE, set KEY=VALUE   change a field; VALUE is JSON, a bare word a string",
             "                               e.g. set raymarch.step 0.01, set slice=3,",
             "                               set light.position [0,1,-2,0]",
             "get [KEY]                      a field or object; alone: all non-default fields",
             "reset KEY, reset all           back to the default",
             "save, png                      as the buttons: save (web: link) and screenshot",
             "focus                          as F: depth of field, focused on what the",
             "                               autofocus point (lens.focus_point) shows (3D)",
             "focus lock                     as Shift+F: the autofocus lock on or off",
             "mesh [N] [stl|ply] [Nms]       export the 3D slice as a mesh at N^3 voxels,",
             "                               working at least N ms per frame; the",
             "                               defaults are those of quick, export mesh",
             "mesh cancel                    stop a running export",
             "export [WxH] [ssN] [fit|fill] [jan]",
             "                               export a large image (quick, export image),",
             "                               from that section's settings; export cancel",
#ifdef MJ_VIDEO_EXPORT
             "export video [WxH|720p|1080p|4k|window|x2] [24|30|60|path] [ssN] [shutterN]",
             "             [h264|hevc|av1] [mp4|mkv|webm|mov] [encoder=NAME|auto] [frames] [jan]",
             "                               render the path into a video (quick, export",
             "                               video), from that section's settings;",
             "                               export video cancel",
#endif
             "clear, help",
             "Tab completes keys, Up/Down walk the history.",
         })
        add_line(Kind::output, line);
}

void get(const ViewState& state, std::string_view key) {
    if (!key.empty()) {
        if (const auto json = field_json(state, key))
            return add_line(Kind::output, mj::format("{} = {}", key, one_line(*json)));
        return add_line(Kind::error, mj::format("unknown key \"{}\"", key));
    }
    static const std::vector<FieldText> defaults = list_fields(ViewState{});
    const std::vector<FieldText> fields = list_fields(state);
    std::string last;
    for (size_t i = 0; i < fields.size(); ++i) {
        if (fields[i].value == defaults[i].value) continue;
        const std::string path = fields[i].path.substr(0, fields[i].path.find('['));
        if (path == last) continue; // the axes are listed per column
        last = path;
        get(state, path);
    }
    if (last.empty()) add_line(Kind::output, "all defaults");
}

bool set(ViewState& state, std::string_view arguments) {
    std::string setting(arguments);
    const size_t space = arguments.find_first_of(" \t");
    const size_t equals = arguments.find('=');
    if (equals == std::string_view::npos || (space != std::string_view::npos && space < equals)) {
        if (space == std::string_view::npos) {
            add_line(Kind::error, "set: expected KEY VALUE or KEY=VALUE");
            return false;
        }
        setting =
            mj::format("{}={}", arguments.substr(0, space), trim(arguments.substr(space + 1)));
    }
    if (auto applied = apply_setting(state, setting); !applied) {
        add_line(Kind::error, without_prefix(applied.error().message));
        return false;
    }
    get(state, trim(std::string_view(setting).substr(0, setting.find('='))));
    return true;
}

bool reset(ViewState& state, std::string_view key) {
    if (key == "all") {
        state = ViewState{};
        add_line(Kind::output, "all fields reset");
        return true;
    }
    const auto json = field_json(ViewState{}, key);
    if (!json) {
        add_line(Kind::error, mj::format("unknown key \"{}\"", key));
        return false;
    }
    if (auto applied = apply_setting(state, mj::format("{}={}", key, *json)); !applied) {
        add_line(Kind::error, without_prefix(applied.error().message));
        return false;
    }
    get(state, key);
    return true;
}

// mesh [N] [stl|ply] [Nms], mesh cancel
void mesh(std::string_view arguments, MeshExportOptions options, OverlayRequests& requests) {
    if (arguments == "cancel") {
        requests.cancel_mesh = true;
        return;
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
            return add_line(Kind::error,
                            mj::format("mesh: expected a resolution (8 to {}), stl, ply, a time "
                                       "per frame such as 8ms, or cancel",
                                       k_max_mesh_resolution));
    }
    requests.export_mesh = options;
}

bool execute(ViewState& state, std::string_view command, OverlayRequests& requests,
             const MeshExportOptions& mesh_options) {
    OverlayAction& action = requests.action;
    command = trim(command);
    add_line(Kind::command, mj::format("> {}", command));
    const size_t space = command.find_first_of(" \t");
    const std::string_view verb = command.substr(0, space);
    const std::string_view rest =
        space == std::string_view::npos ? std::string_view() : trim(command.substr(space + 1));
    if (verb == "set") return set(state, rest);
    if (verb == "get") {
        get(state, rest);
    } else if (verb == "reset") {
        return reset(state, rest);
    } else if (verb == "help" || verb == "?") {
        help();
    } else if (verb == "clear") {
        const std::scoped_lock lock(log().mutex);
        log().lines.clear();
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
            add_line(Kind::error, "focus: expected nothing or lock");
    } else if (verb == "mesh") {
        mesh(rest, mesh_options, requests);
    } else if (verb == "export" && (rest == "video" || rest.starts_with("video "))) {
#ifdef MJ_VIDEO_EXPORT
        if (std::string error = export_video_command(trim(rest.substr(5)), requests.video_export);
            !error.empty())
            add_line(Kind::error, error);
#else
        add_line(Kind::error, "export video: not in the browser (no video encoder here)");
#endif
    } else if (verb == "export") {
        if (std::string error = export_image_command(rest, requests.image_export); !error.empty())
            add_line(Kind::error, error);
    } else if (rest.empty() && command.find('=') != std::string_view::npos) {
        return set(state, command); // a bare KEY=VALUE, as mjrender --set takes it
    } else {
        add_line(Kind::error, mj::format("unknown command \"{}\" (help lists them)", verb));
    }
    return false;
}

struct Prompt {
    std::string input;
    std::vector<std::string> history;
    int history_position = -1; // -1: a new line
    bool clear = false;        // empty the line on the next callback (it stays active)
};

// Tab: the word before the cursor, completed to the longest common prefix of the commands
// (first word) or keys that start with it; several candidates are listed.
void complete(ImGuiInputTextCallbackData* data) {
    const std::string_view text(data->Buf, static_cast<size_t>(data->CursorPos));
    const size_t start = text.find_last_of(" \t") + 1; // npos + 1 == 0
    const std::string_view word = text.substr(start);
    std::vector<std::string_view> candidates;
    if (start == 0)
        for (std::string_view c : k_commands)
            if (c.starts_with(word)) candidates.push_back(c);
    if (start > 0)
        for (const std::string& key : all_keys())
            if (key.starts_with(word)) candidates.push_back(key);
    if (candidates.empty()) return;
    std::string_view common = candidates.front();
    for (std::string_view c : candidates) {
        size_t n = 0;
        while (n < common.size() && n < c.size() && common[n] == c[n]) ++n;
        common = common.substr(0, n);
    }
    if (common.size() > word.size()) {
        data->DeleteChars(static_cast<int>(start), static_cast<int>(word.size()));
        const std::string insert(common);
        data->InsertChars(data->CursorPos, insert.c_str());
        if (candidates.size() == 1 && start == 0) data->InsertChars(data->CursorPos, " ");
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
        complete(data);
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

bool draw_console(ViewState& state, OverlayRequests& requests, const MeshExportOptions& mesh) {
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

    bool edited = false;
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
            edited = execute(state, prompt.input, requests, mesh);
            if (prompt.history.empty() || prompt.history.back() != prompt.input)
                prompt.history.push_back(prompt.input);
            if (prompt.history.size() > k_max_history) prompt.history.erase(prompt.history.begin());
        }
        prompt.input.clear();
        prompt.clear = true;
        prompt.history_position = -1;
    }
    return edited;
}

} // namespace mj
