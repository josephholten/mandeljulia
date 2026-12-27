#include "app/settings_overlay.hpp"

#include "app/widgets.hpp"

#include <imgui.h>

namespace mj {
namespace {

const ImVec4 k_red{1.0f, 0.45f, 0.4f, 1.0f};
const ImVec4 k_yellow{1.0f, 0.85f, 0.35f, 1.0f};
const ImVec4 k_dim{0.6f, 0.6f, 0.6f, 1.0f};

void wrapped(const ImVec4& color, const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

void tooltip(const char* text) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", text);
}

// One table of bindings: a row per action or manipulator, a button per name. Returns true if
// a name was removed.
template <size_t N, class Info>
bool binding_table(const char* id, std::array<std::vector<std::string>, N>& names,
                   const std::array<std::vector<std::string>, N>& notes, const Info (&infos)[N],
                   bool mouse, UserSettings& user) {
    bool changed = false;
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
        return false;
    ImGui::TableSetupColumn("action", ImGuiTableColumnFlags_WidthStretch, 1.2f);
    ImGui::TableSetupColumn("keys", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    for (size_t i = 0; i < N; ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextWrapped("%.*s", static_cast<int>(infos[i].description.size()),
                           infos[i].description.data());
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%.*s", static_cast<int>(infos[i].name.size()), infos[i].name.data());
        ImGui::TableNextColumn();
        const auto capturing = [&](size_t slot) {
            return user.capture && user.capture->mouse == mouse && user.capture->index == i &&
                   user.capture->slot == slot;
        };
        for (size_t j = 0; j < names[i].size(); ++j) {
            ImGui::PushID(static_cast<int>(j));
            const bool note = j < notes[i].size() && !notes[i][j].empty();
            if (note) ImGui::PushStyleColor(ImGuiCol_Text, k_yellow);
            if (ImGui::SmallButton(capturing(j) ? "..." : names[i][j].c_str()))
                user.capture = BindingCapture{mouse, i, j};
            if (note) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s%sclick: change, right click: remove",
                                  note ? notes[i][j].c_str() : "", note ? "\n" : "");
            const bool remove = ImGui::IsItemClicked(ImGuiMouseButton_Right);
            ImGui::SameLine();
            ImGui::PopID();
            if (remove) {
                names[i].erase(names[i].begin() + static_cast<std::ptrdiff_t>(j));
                changed = true;
                break;
            }
        }
        // Dimmed, so that it does not read as a key named "add".
        ImGui::PushStyleColor(ImGuiCol_Text, k_dim);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        if (ImGui::SmallButton(capturing(BindingCapture::k_add) ? "..." : "add"))
            user.capture = BindingCapture{mouse, i, BindingCapture::k_add};
        ImGui::PopStyleColor(2);
        tooltip(mouse ? "add a button: click, then press it (with modifiers) or turn the wheel"
                      : "add a key: click, then press it (with modifiers)");
        ImGui::PopID();
    }
    ImGui::EndTable();
    return changed;
}

} // namespace

void draw_settings_tab(UserSettings& user, OverlayRequests& requests) {
    Settings& s = user.settings;
    bool changed = false;
    ImGui::PushStyleColor(ImGuiCol_Text, k_dim);
    ImGui::TextWrapped("settings: %s", user.location.c_str());
    ImGui::PopStyleColor();
    if (!user.error.empty()) {
        wrapped(k_red, user.error);
        if (ImGui::Button("save, replacing that file")) requests.save_settings = true;
    }
    if (!user.problems.empty()) wrapped(k_yellow, user.problems);
    if (!user.note.empty()) wrapped(k_yellow, user.note);
    if (!user.saved_message.empty()) wrapped(k_dim, user.saved_message);

    ImGui::SeparatorText("presets");
    for (size_t i = 0; i < std::size(k_preset_names); ++i) {
        if (i) ImGui::SameLine();
        const std::string label(k_preset_names[i]);
        if (ImGui::Button(label.c_str())) {
            apply_preset(s, static_cast<Preset>(i));
            user.note.clear();
            changed = true;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("reset all")) {
        s = Settings{};
        changed = true;
    }
    tooltip("every setting back to its default, mj's bindings");
    wrapped(k_dim, "presets set the keys and buttons: mj (the default), classic (mj's before: E/Q "
                   "along the 4th axis, 1-6 rotate, F1-F4 face the axes) and, with its keys, Jan "
                   "(MandelJulia.py's mouse), Minecraft (Shift down, click to fly), ParaView (its "
                   "3D mouse)");

    ImGui::SeparatorText("navigation (3D)");
    changed |= ImGui::Checkbox("approach", &s.navigation.approach);
    tooltip("moving, and the dolly, stop just before the set instead of flying into it "
            "(Jan's Shift+movement)");
    ImGui::SameLine();
    changed |= ImGui::Checkbox("upright", &s.navigation.upright);
    tooltip("world +y stays up: turning yaws about it and stops short of straight up and down, "
            "W/S stay level, the view never rolls (Jan's world-up lock)");
    ImGui::SameLine();
    changed |= ImGui::Checkbox("orientation axes", &s.axes);
    tooltip("the world axes in the bottom left corner: how the view is turned, which axis it "
            "looks along and which one is hidden (not in screenshots and exports)");

    ImGui::SeparatorText("mouse, speed and start");
    ImGui::PushItemWidth(-140.0f);
    // Sliders save when let go, not every frame of the drag.
    slider("mouse sensitivity", s.mouse.sensitivity, 0.1f, 10.0f, "%.2f",
           ImGuiSliderFlags_Logarithmic);
    changed |= ImGui::IsItemDeactivatedAfterEdit();
    tooltip("flying and turning drags; 1: Jan's 0.003 radians per point. Ctrl: 10x finer");
    changed |= ImGui::Checkbox("invert flying up/down", &s.mouse.invert_y);
    slider("move speed", s.move_speed, static_cast<float>(k_move_speeds.min),
           static_cast<float>(k_move_speeds.max), "%.3g", ImGuiSliderFlags_Logarithmic);
    changed |= ImGui::IsItemDeactivatedAfterEdit();
    tooltip("of the keys, in view heights per second (+/- scale it while running; "
            "command: set speed.move=0.5)");
    slider("turn speed", s.turn_speed, static_cast<float>(k_turn_speeds.min),
           static_cast<float>(k_turn_speeds.max), "%.3g", ImGuiSliderFlags_Logarithmic);
    changed |= ImGui::IsItemDeactivatedAfterEdit();
    tooltip("of the keys, in radians per second (+/- scale it too; command: set speed.turn=1)");
    changed |= ImGui::Checkbox("overlay at start", &s.overlay);
    tooltip("on narrow windows (phones) it starts hidden anyway");
    input_text("start with", s.start);
    changed |= ImGui::IsItemDeactivatedAfterEdit();
    tooltip("a state, path, PNG or example name opened when mj is started without one");
    ImGui::PopItemWidth();

    if (user.capture) {
        const BindingCapture& c = *user.capture;
        const std::string_view what =
            c.mouse ? k_manipulators[c.index].description : k_actions[c.index].description;
        ImGui::PushStyleColor(ImGuiCol_Text, k_yellow);
        ImGui::TextWrapped("%s for \"%.*s\" (Esc cancels)",
                           c.mouse ? "press a mouse button (with modifiers) or turn the wheel"
                                   : "press a key (with modifiers)",
                           static_cast<int>(what.size()), what.data());
        ImGui::PopStyleColor();
        if (ImGui::Button("cancel")) user.capture.reset();
    } else if (!user.capture_note.empty()) {
        wrapped(k_yellow, user.capture_note);
        if (!user.capture_conflicts.empty()) {
            if (ImGui::Button("remove it there")) {
                for (const UserSettings::Conflict& conflict : user.capture_conflicts) {
                    auto& list =
                        conflict.mouse ? s.mouse.buttons[conflict.index] : s.keys[conflict.index];
                    std::erase(list, conflict.name);
                }
                user.capture_conflicts.clear();
                user.capture_note.clear();
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("keep both")) {
                user.capture_conflicts.clear();
                user.capture_note.clear();
            }
        }
    }

    ImGui::SeparatorText("keys");
    changed |= binding_table("keys", s.keys, user.key_notes, k_actions, false, user);
    ImGui::SeparatorText("mouse");
    changed |=
        binding_table("buttons", s.mouse.buttons, user.button_notes, k_manipulators, true, user);
    if (changed) requests.settings_changed = true;
}

} // namespace mj
