#include "app/views_overlay.hpp"

#include "app/widgets.hpp"
#include "core/compat.hpp"
#include "core/embedded.hpp"
#include "core/looks.hpp"
#include "core/view_store.hpp"

#include <imgui.h>

#include <algorithm>
#include <optional>

namespace mj {
namespace {

const ImVec4 k_red{1.0f, 0.45f, 0.4f, 1.0f};
const ImVec4 k_yellow{1.0f, 0.85f, 0.35f, 1.0f};
const ImVec4 k_dim{0.6f, 0.6f, 0.6f, 1.0f};
constexpr int k_list_rows = 6; // the list scrolls beyond

void colored(const ImVec4& color, const std::string& s) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextWrapped("%s", s.c_str());
    ImGui::PopStyleColor();
}

void tooltip(const char* text) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", text);
}

// What the section remembers between frames: the selected view, and a name being typed for
// saving or renaming, or a deletion to confirm.
struct Section {
    enum class Editing { none, save, rename, remove };
    Editing editing = Editing::none;
    std::string selected;
    std::string name;
    bool focus = false; // the name field takes the keyboard next frame
};

Section& section() {
    static Section instance;
    return instance;
}

// The saved view other than `own` that `name` would replace, if any.
std::optional<std::string> taken(const ViewsInfo& info, std::string_view name,
                                 std::string_view own) {
    for (const std::string& stored : info.names)
        if (same_view_name(stored, name) && !same_view_name(stored, own)) return stored;
    return std::nullopt;
}

// The name field of save and rename with its buttons and what is wrong with the name. Returns
// true when the name is confirmed (Enter or the button).
bool name_field(Section& s, const ViewsInfo& info, const char* verb) {
    const bool saving = s.editing == Section::Editing::save;
    const std::string own = saving ? std::string() : s.selected;
    const auto problem = view_name_problem(s.name);
    const auto replaces = taken(info, s.name, own);
    const bool ok = !problem && (saving || !replaces);
    const char* label = saving && replaces ? "replace" : verb;
    const ImGuiStyle& style = ImGui::GetStyle();
    const float buttons = ImGui::CalcTextSize(label).x + ImGui::CalcTextSize("cancel").x +
                          4.0f * style.FramePadding.x + 2.0f * style.ItemSpacing.x;
    ImGui::SetNextItemWidth(std::max(80.0f, ImGui::GetContentRegionAvail().x - buttons));
    if (s.focus) {
        ImGui::SetKeyboardFocusHere();
        s.focus = false;
    }
    const bool entered =
        input_text("##view name", s.name,
                   ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll) &&
        ok;
    ImGui::SameLine();
    ImGui::BeginDisabled(!ok);
    const bool confirmed = ImGui::Button(label);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("cancel")) s.editing = Section::Editing::none;
    if (problem && !s.name.empty())
        colored(k_red, *problem);
    else if (replaces)
        colored(k_yellow, saving ? mj::format("replaces the saved view \"{}\"", *replaces)
                                 : mj::format("\"{}\" exists already", *replaces));
    return entered || confirmed;
}

} // namespace

void draw_look_menu(ViewsRequest& request) {
    const char* from_file = "look from file...";
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(from_file).x -
                            2.0f * style.FramePadding.x - style.ItemSpacing.x);
    if (ImGui::BeginCombo("##looks", "look", ImGuiComboFlags_HeightLarge)) {
        for (const EmbeddedFile& look : embedded_looks())
            if (ImGui::Selectable(look_title(look.name).c_str()))
                request = {ViewsRequest::Kind::look, std::string(look.name), {}};
        ImGui::EndCombo();
    }
    tooltip("Jan's material presets, applied onto this view");
    ImGui::SameLine();
    if (ImGui::Button(from_file)) request.kind = ViewsRequest::Kind::look_file;
    tooltip("the look of a state file or PNG (all but its slice and frame), applied onto this "
            "view;\na file without a frame applies whole, as when opened");
}

void section_saved_views(const ViewsInfo& info, ViewsRequest& request) {
    const std::string header =
        info.names.empty() ? "saved views###saved views"
                           : mj::format("saved views ({})###saved views", info.names.size());
    if (!ImGui::CollapsingHeader(header.c_str())) return;
    Section& s = section();
    using Editing = Section::Editing;
    if (std::find(info.names.begin(), info.names.end(), s.selected) == info.names.end()) {
        s.selected.clear(); // deleted, or renamed
        if (s.editing == Editing::rename || s.editing == Editing::remove) s.editing = Editing::none;
    }

    ImGui::BeginDisabled(info.location.empty());
    if (ImGui::Button("save view as...")) {
        s.editing = Editing::save;
        s.name.clear();
        s.focus = true;
    }
    ImGui::EndDisabled();
    tooltip("keeps this view and its look under a name");
#ifndef __EMSCRIPTEN__
    ImGui::SameLine();
    if (ImGui::Button("save to file...")) request.kind = ViewsRequest::Kind::save_file;
    tooltip("writes this view to a state file of your choice;\nthe state file stays the one it is");
#endif
    if (s.editing == Editing::save && name_field(s, info, "save")) {
        request = {ViewsRequest::Kind::save, s.name, {}};
        s.selected = s.name;
        s.editing = Editing::none;
    }

    if (info.names.empty()) {
        colored(k_dim, "none saved yet");
    } else {
        const int rows = std::min(static_cast<int>(info.names.size()), k_list_rows);
        const float height = static_cast<float>(rows) * ImGui::GetTextLineHeightWithSpacing() +
                             2.0f * ImGui::GetStyle().FramePadding.y;
        if (ImGui::BeginListBox("##saved views", ImVec2(-FLT_MIN, height))) {
            for (const std::string& name : info.names) {
                if (!ImGui::Selectable(name.c_str(), name == s.selected,
                                       ImGuiSelectableFlags_AllowDoubleClick))
                    continue;
                if (name != s.selected && s.editing != Editing::save) s.editing = Editing::none;
                s.selected = name;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    request = {ViewsRequest::Kind::go_to, name, {}};
            }
            ImGui::EndListBox();
        }
    }

    ImGui::BeginDisabled(s.selected.empty());
    const auto action = [&](const char* label, ViewsRequest::Kind kind, const char* help) {
        if (ImGui::Button(label)) request = {kind, s.selected, {}};
        tooltip(help);
    };
    action("go to", ViewsRequest::Kind::go_to,
           "its slice and frame; the look stays as it is (also a double click)");
    ImGui::SameLine();
    action("apply look", ViewsRequest::Kind::apply_look,
           "everything but its slice and frame; the view stays where it is");
    ImGui::SameLine();
    action("load all", ViewsRequest::Kind::load, "the view and its look, as saved");
    if (ImGui::Button("rename...")) {
        s.editing = Editing::rename;
        s.name = s.selected;
        s.focus = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("delete")) s.editing = Editing::remove;
    ImGui::EndDisabled();

    if (s.editing == Editing::rename && name_field(s, info, "rename")) {
        request = {ViewsRequest::Kind::rename, s.selected, s.name};
        s.selected = s.name;
        s.editing = Editing::none;
    }
    if (s.editing == Editing::remove) {
        ImGui::AlignTextToFramePadding();
        ImGui::Text("delete \"%s\"?", s.selected.c_str());
        ImGui::SameLine();
        if (ImGui::Button("delete###confirm delete")) {
            request = {ViewsRequest::Kind::remove, s.selected, {}};
            s.editing = Editing::none;
        }
        ImGui::SameLine();
        if (ImGui::Button("cancel###cancel delete")) s.editing = Editing::none;
    }

    if (!info.error.empty()) colored(k_red, info.error);
    colored(k_dim, info.location.empty() ? "no place to keep them (no home directory)"
                                         : "in " + info.location);
}

} // namespace mj
