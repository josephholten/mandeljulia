#include "app/console.hpp"

#include "app/widgets.hpp"
#include "core/compat.hpp"
#include "core/coordinates.hpp"
#include "core/fields.hpp"
#include "core/help.hpp"

#include <SDL3/SDL_log.h>
#include <imgui.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mj {
namespace {

constexpr size_t k_max_lines = 2000;
constexpr size_t k_max_history = 100;

enum class Kind { command, output, info, warning, error };

struct Line {
    Kind kind;
    std::string text;
    std::optional<HelpRow> row = std::nullopt; // a list's; `text` is the same for copying
};

// SDL may log from other threads (the reference orbit job).
struct Log {
    std::mutex mutex;
    std::deque<Line> lines;
    int unseen_problems = 0;
    SDL_LogOutputFunction next = nullptr; // SDL's own output (stderr, the browser console)
    void* next_data = nullptr;
    // Scrolls the log so that its last `show` lines are seen from their first on: a command with
    // all it printed. 0: does not scroll.
    size_t show = 0;
};

Log& log() {
    static Log instance;
    return instance;
}

void add_line(Kind kind, std::string text, std::optional<HelpRow> row = std::nullopt) {
    Log& l = log();
    const std::scoped_lock lock(l.mutex);
    if (kind == Kind::warning || kind == Kind::error) ++l.unseen_problems;
    l.lines.push_back({kind, std::move(text), std::move(row)});
    if (l.show) ++l.show;
    while (l.lines.size() > k_max_lines) l.lines.pop_front();
}

void add_rows(const std::vector<HelpRow>& rows) {
    for (const HelpRow& row : rows) add_line(Kind::output, help_text(row), row);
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
    const auto [start, candidates] = complete_command(text, state, command_names());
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
        if (candidates.size() == 1 &&
            std::ranges::find(command_names(), insert) != command_names().end())
            data->InsertChars(data->CursorPos, " ");
        return;
    }
    std::string list;
    for (std::string_view c : candidates) list += mj::format("{}  ", c);
    add_line(Kind::output, list);
}

// --- drawing the log -------------------------------------------------------------------------

constexpr ImVec4 k_red(1.0f, 0.45f, 0.4f, 1.0f), k_yellow(1.0f, 0.85f, 0.35f, 1.0f),
    k_green(0.5f, 1.0f, 0.6f, 1.0f), k_blue(0.55f, 0.8f, 1.0f, 1.0f), k_dim(0.6f, 0.6f, 0.6f, 1.0f),
    k_plain(0.9f, 0.9f, 0.9f, 1.0f);

void wrapped(const ImVec4& color, std::string_view text) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

// Goes on on the same line if `text` fits there, else on the next.
void flow(const ImVec4& color, std::string_view text) {
    if (text.empty()) return;
    const float width = ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x < width) ImGui::NewLine();
    wrapped(color, text);
}

// A row of a list. Its colours: a name in blue, or yellow where it is not the default (as in the
// fields tab), its value plain, the rest dim.
void draw_row(const HelpRow& row) {
    using RowKind = HelpRow::Kind;
    const ImVec4& name = row.changed ? k_yellow : k_blue;
    const float indent = ImGui::CalcTextSize("  ").x;
    const float column = 12.0f * ImGui::CalcTextSize("m").x; // of the entries' texts
    const std::string mark = row.changed ? "* " : "";
    const std::string note = row.note.empty() ? "" : mj::format("({})", row.note);
    switch (row.kind) {
    case RowKind::text:
        wrapped(k_dim, row.text);
        break;
    case RowKind::heading:
        ImGui::Spacing();
        wrapped(k_plain, row.name + (row.text.empty() ? "" : ": " + row.text));
        if (!note.empty()) wrapped(k_dim, note);
        break;
    case RowKind::example:
        ImGui::Indent(indent);
        wrapped(k_dim, "e.g. " + row.text);
        ImGui::Unindent(indent);
        break;
    case RowKind::entry:
    case RowKind::choice: {
        ImGui::Indent(indent);
        const std::string label = (row.current ? "> " : mark) + row.name;
        wrapped(row.current ? k_green : name, label);
        // Beside the name where there is room for some words, else below it.
        const bool beside = ImGui::CalcTextSize(label.c_str()).x < column &&
                            ImGui::GetContentRegionAvail().x > 2.0f * column;
        if (beside) ImGui::SameLine(column + ImGui::GetCursorPosX());
        const float in = beside ? 0.0f : 2.0f * indent;
        if (in > 0.0f) ImGui::Indent(in);
        ImGui::BeginGroup();
        const bool one_line = row.kind == RowKind::choice && !note.empty(); // "(the default)"
        if (!row.text.empty()) wrapped(k_plain, one_line ? row.text + " " + note : row.text);
        if (!note.empty() && !one_line) wrapped(k_dim, note);
        ImGui::EndGroup();
        if (in > 0.0f) ImGui::Unindent(in);
        ImGui::Unindent(indent);
        break;
    }
    case RowKind::field:
        ImGui::Indent(indent);
        wrapped(name, mark + row.name);
        flow(k_plain, "= " + row.value);
        if (!row.range.empty()) flow(k_dim, mj::format("({})", row.range));
        ImGui::Indent(2.0f * indent);
        wrapped(row.note.empty() ? k_plain : k_dim, row.text);
        if (!note.empty()) wrapped(k_dim, note);
        ImGui::Unindent(2.0f * indent);
        ImGui::Unindent(indent);
        break;
    }
}

// The row's click or tap, over all of its width and down to the next row: on the release, and not
// after a drag. The row is drawn already; the cursor ends where it was.
bool row_clicked(const ImVec2& from, const ImVec2& size) {
    ImGui::SetCursorScreenPos(from);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    const bool released = ImGui::InvisibleButton("row", size);
    ImGui::PopItemFlag();
    if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::GetWindowDrawList()->AddRectFilled(
            from, ImVec2(from.x + size.x, from.y + size.y),
            ImGui::GetColorU32(ImGuiCol_HeaderHovered, 0.35f));
    }
    ImGui::PopStyleVar();
    const ImVec2 dragged = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);
    return released && dragged.x == 0.0f && dragged.y == 0.0f;
}

// The present values of the settings whose choices the log lists, looked up once a frame.
class PresentValues {
public:
    explicit PresentValues(const ViewState& state) : state_(state) {}
    const std::string& operator[](const std::string& path) {
        for (const auto& [name, value] : values_)
            if (name == path) return value;
        return values_.emplace_back(path, value_text(state_, path)).second;
    }

private:
    const ViewState& state_;
    std::deque<std::pair<std::string, std::string>> values_;
};

void draw_line(Line& line, PresentValues& present, OverlayRequests& requests) {
    if (!line.row) {
        wrapped(line.kind == Kind::error     ? k_red
                : line.kind == Kind::warning ? k_yellow
                : line.kind == Kind::command ? k_blue
                : line.kind == Kind::info    ? k_dim
                                             : k_plain,
                line.text);
        return;
    }
    HelpRow& row = *line.row;
    const bool choice = row.kind == HelpRow::Kind::choice;
    if (choice && row.current != (present[row.setting] == row.name)) {
        row.current = !row.current;
        line.text = help_text(row);
    }
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    draw_row(row);
    const float height = ImGui::GetCursorScreenPos().y - from.y;
    if (!row.command.empty() && width > 0.0f && height > 0.0f &&
        row_clicked(from, ImVec2(width, height)))
        (choice ? requests.choice : requests.command) =
            choice ? mj::format("{}={}", row.setting, row.name) : row.command;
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
    {
        const std::scoped_lock lock(log().mutex);
        log().show = 1;
    }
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
        add_rows(result->rows);
        if (result->copy && ImGui::GetCurrentContext())
            ImGui::SetClipboardText(result->output.c_str());
        requests.dial = std::move(result->dial);
        return true;
    };
    if (is_view_command(verb)) return view_command(verb, rest);
    if (verb == "help" || verb == "?") {
        const auto rows = help(rest, state, speeds);
        if (!rows) return fail(rows.error().message);
        add_rows(*rows);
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
    } else if (const auto field = resolve_field(verb); field && !is_coordinate_name(verb)) {
        return fail(mj::format("{0} is a setting: set {0} or help {0}", verb));
    } else {
        return fail(mj::format("unknown command \"{}\" (help lists them)", verb));
    }
    return true;
}

void draw_console(const ViewState& state, OverlayRequests& requests, bool focus) {
    static Prompt prompt;
    static bool greeted = false;
    if (!greeted) {
        add_line(Kind::output, "help lists the commands, help set the settings");
        greeted = true;
    }
    const float footer = ImGui::GetFrameHeightWithSpacing();
    if (ImGui::BeginChild("log", ImVec2(0.0f, -footer), ImGuiChildFlags_None,
                          ImGuiWindowFlags_None)) {
        const std::scoped_lock lock(log().mutex);
        log().unseen_problems = 0;
        const bool at_end = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f;
        std::deque<Line>& lines = log().lines;
        PresentValues present(state);
        const size_t show = std::min(std::exchange(log().show, 0), lines.size());
        std::string copy;
        for (size_t i = 0; i < lines.size(); ++i) {
            if (show && i == lines.size() - show) ImGui::SetScrollHereY(0.0f);
            ImGui::PushID(static_cast<int>(i));
            ImGui::BeginGroup();
            draw_line(lines[i], present, requests);
            ImGui::EndGroup();
            if (ImGui::BeginPopupContextItem("copy")) {
                if (ImGui::MenuItem("copy line")) copy = lines[i].text;
                if (ImGui::MenuItem("copy all"))
                    for (const Line& line : lines) copy += line.text + "\n";
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        if (!copy.empty()) ImGui::SetClipboardText(copy.c_str());
        // Follow new lines unless scrolled back.
        if (!show && at_end) ImGui::SetScrollHereY(1.0f);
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
