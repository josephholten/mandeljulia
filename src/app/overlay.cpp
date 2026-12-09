#include "app/overlay.hpp"

#include "core/embedded.hpp"
#include "core/state_fields.hpp"

#include <imgui.h>

#include <format>
#include <vector>

namespace mj {
namespace {

constexpr float k_width = 340.0f;

const ImVec4 k_red{1.0f, 0.45f, 0.4f, 1.0f};
const ImVec4 k_yellow{1.0f, 0.85f, 0.35f, 1.0f};
const ImVec4 k_dim{0.6f, 0.6f, 0.6f, 1.0f};

void text(const std::string& s) {
    ImGui::TextUnformatted(s.c_str());
}

void colored(const ImVec4& color, const std::string& s) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextWrapped("%s", s.c_str());
    ImGui::PopStyleColor();
}

std::string vec4_string(const Vec4& v) {
    return std::format("({:.6g}, {:.6g}, {:.6g}, {:.6g})", v[0], v[1], v[2], v[3]);
}

// The layout must not jump while navigating: everything that changes often keeps a fixed
// number of lines, and the variable-length state list comes last. Only errors, which are
// rare and should catch the eye, add lines near the top.
void section_file(const OverlayInfo& info) {
    text(info.state_path.empty() ? "no state file (Ctrl+S needs a path)"
                                 : std::format("{}{}", info.state_path, info.dirty ? "  *" : ""));
    ImGui::PushStyleColor(ImGuiCol_Text, k_dim);
    text(info.message.empty() ? " " : info.message); // one line, clipped, always there
    ImGui::PopStyleColor();
    if (info.conflict)
        colored(k_yellow, "file changed on disk while edited here: Ctrl+S keeps these "
                          "edits, Ctrl+R takes the file");
    if (!info.state_error.empty()) colored(k_red, info.state_error);
    if (!info.shader_error.empty()) colored(k_red, info.shader_error);
}

// Only what differs from the defaults: a state file is usually small, so is this list.
void section_state(const ViewState& state) {
    static const std::vector<FieldText> defaults = list_fields(ViewState{});
    const std::vector<FieldText> fields = list_fields(state);
    ImGui::SeparatorText("state (non-default)");
    bool any = false;
    for (size_t i = 0; i < fields.size(); ++i) {
        if (fields[i].value == defaults[i].value) continue;
        text(std::format("{:<18} {}", fields[i].path, fields[i].value));
        any = true;
    }
    if (!any) colored(k_dim, "all defaults");
}

template <class E, size_t N>
bool combo(const char* label, E& value, const std::string_view (&names)[N]) {
    int index = static_cast<int>(value);
    bool changed = false;
    if (ImGui::BeginCombo(label, std::string(names[index]).c_str())) {
        for (size_t i = 0; i < N; ++i)
            if (ImGui::Selectable(std::string(names[i]).c_str(), int(i) == index)) {
                value = static_cast<E>(i);
                changed = true;
            }
        ImGui::EndCombo();
    }
    return changed;
}

// Jan's surface colouring and camera pipeline (3D only).
bool edit_look(ViewState& state) {
    bool edited = combo("palette", state.surface.palette, k_surface_palette_names);
    edited |= ImGui::Checkbox("smooth colouring", &state.surface.smooth);
    float exposure = static_cast<float>(state.camera.exposure);
    if (ImGui::SliderFloat("exposure EV", &exposure, -3.0f, 3.0f, "%.2f")) {
        state.camera.exposure = exposure;
        edited = true;
    }
    edited |= combo("tone mapping", state.camera.tone_mapping, k_tone_mapping_names);
    return edited;
}

bool section_edit(ViewState& state) {
    ImGui::SeparatorText("edit");
    bool edited = false;
    ImGui::PushItemWidth(-90.0f);
    edited |= ImGui::SliderInt("iterations", &state.max_iterations, 16, 100000, "%d",
                               ImGuiSliderFlags_Logarithmic);
    float bailout = static_cast<float>(state.bailout);
    if (ImGui::SliderFloat("bailout", &bailout, 2.0f, 1e6f, "%.3g", ImGuiSliderFlags_Logarithmic)) {
        state.bailout = bailout;
        edited = true;
    }
    float frequency = static_cast<float>(state.palette.frequency);
    if (ImGui::SliderFloat("colour freq", &frequency, 0.001f, 1.0f, "%.4f",
                           ImGuiSliderFlags_Logarithmic)) {
        state.palette.frequency = frequency;
        edited = true;
    }
    float phase = static_cast<float>(state.palette.phase);
    if (ImGui::SliderFloat("colour phase", &phase, 0.0f, 1.0f, "%.3f")) {
        state.palette.phase = phase;
        edited = true;
    }
    if (state.slice_dim == 3) edited |= edit_look(state);
    ImGui::PopItemWidth();
    return edited;
}

void section_status(const OverlayInfo& info) {
    ImGui::SeparatorText("status");
    text(info.cursor_valid ? "cursor " + vec4_string(info.cursor) : "cursor -");
    text(std::format("frame  {:.2f} ms   speed {:.3g}   samples {}", info.frame_ms, info.move_speed,
                     info.samples));
    text(info.precision);
    ImGui::PushStyleColor(ImGuiCol_Text, info.precision_warning ? k_yellow : k_dim);
    text(info.precision_detail); // one line, clipped, always there
    ImGui::PopStyleColor();
    if (info.shaders_building)
        colored(k_yellow, "shaders building ...");
    else
        text(std::format("shaders built in {:.0f} ms", 1000.0 * info.shader_build_seconds));
    colored(k_dim, "shaders: " + info.shader_source);
}

void section_keys() {
    ImGui::SeparatorText("keys");
    colored(k_dim, "A/D Space/C W/S E/Q: move along axes 0-3   +/-: speed\n"
                   "arrows: turn   1-6: rotate in plane 01 02 03 12 13 23 (Shift: back)\n"
                   "F1-F4: face x y z w (chords: diagonal)   R: back to the file's view\n"
                   "K: append keyframe to <state>.path.json   P: play/pause it\n"
                   "path open: R: restart  ,/.: step 1 s (Shift: 1 frame)  Esc: leave\n"
                   "drag/wheel: 2D pan/zoom, 3D orbit/dolly   F11: fullscreen\n"
                   "right/middle/Shift+drag: pan (3D: the focus point moves with it)\n"
                   "L (held, 3D): carry the light in front of the eye\n"
                   "Tab/Enter: overlay   Ctrl+S: save   Ctrl+R: reload   F12: screenshot\n"
                   "drop a .json: open it   drop a PNG from F12/mjrender: its view");
}

void section_licenses() {
    if (!ImGui::CollapsingHeader("credits and licences")) return;
    colored(k_dim, "mj by Joseph Holten, based on MandelJulia by Jan "
                   "(github.com/TerenceGitH): the idea and the rendering are his. "
                   "MIT licence. Source: github.com/josephholten/mandeljulia. Third-party:");
    for (const EmbeddedFile& license : embedded_licenses()) {
        const std::string name(license.name);
        if (!ImGui::TreeNode(name.c_str())) continue;
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(license.data.data(), license.data.data() + license.data.size());
        ImGui::PopTextWrapPos();
        ImGui::TreePop();
    }
}

} // namespace

void section_buttons(OverlayAction& action) {
    if (ImGui::Button("copy link, download state")) action = OverlayAction::save;
    ImGui::SameLine();
    if (ImGui::Button("download PNG")) action = OverlayAction::screenshot;
}

bool draw_overlay(ViewState& state, const OverlayInfo& info, OverlayAction* action) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - k_width, viewport->WorkPos.y));
    ImGui::SetNextWindowSize(ImVec2(k_width, viewport->WorkSize.y));
    ImGui::SetNextWindowBgAlpha(0.8f);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoFocusOnAppearing;
    bool edited = false;
    if (ImGui::Begin("overlay", nullptr, flags)) {
        section_file(info);
        if (action) section_buttons(*action);
        edited = section_edit(state);
        section_status(info);
        section_keys();
        section_state(state);
        section_licenses();
    }
    ImGui::End();
    return edited;
}

} // namespace mj
