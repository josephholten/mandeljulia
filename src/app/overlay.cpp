#include "app/overlay.hpp"

#include <imgui.h>

#include <format>

namespace mj {
namespace {

constexpr float k_width = 340.0f;

const ImVec4 k_red{1.0f, 0.45f, 0.4f, 1.0f};
const ImVec4 k_yellow{1.0f, 0.85f, 0.35f, 1.0f};
const ImVec4 k_dim{0.6f, 0.6f, 0.6f, 1.0f};

void text(const std::string& s) { ImGui::TextUnformatted(s.c_str()); }

void colored(const ImVec4& color, const std::string& s) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextWrapped("%s", s.c_str());
    ImGui::PopStyleColor();
}

std::string vec4_string(const Vec4& v) {
    return std::format("({:.6g}, {:.6g}, {:.6g}, {:.6g})", v[0], v[1], v[2], v[3]);
}

void section_file(const OverlayInfo& info) {
    text(info.state_path.empty() ? "no state file (Ctrl+S needs a path)"
                                 : std::format("{}{}", info.state_path, info.dirty ? "  *" : ""));
    if (info.conflict)
        colored(k_yellow, "file changed on disk while edited here: Ctrl+S keeps these "
                          "edits, Ctrl+R takes the file");
    if (!info.state_error.empty()) colored(k_red, info.state_error);
}

// Only what differs from the defaults: a state file is usually small, so is this list.
void section_state(const ViewState& state) {
    const ViewState defaults;
    ImGui::SeparatorText("state (non-default)");
    bool any = false;
    auto row = [&](bool differs, const std::string& line) {
        if (!differs) return;
        text(line);
        any = true;
    };
    row(state.formula != defaults.formula,
        std::format("formula     {}", formula_name(state.formula)));
    row(state.slice_dim != defaults.slice_dim, std::format("slice       {}D", state.slice_dim));
    row(state.frame.origin != defaults.frame.origin,
        std::format("origin      {}", vec4_string(state.frame.origin)));
    row(state.frame.scale != defaults.frame.scale,
        std::format("scale       {:.6g}", state.frame.scale));
    if (state.frame.axes != defaults.frame.axes) {
        text("axes        (columns)");
        for (const Vec4& column : state.frame.axes) text("  " + vec4_string(column));
        any = true;
    }
    row(state.max_iterations != defaults.max_iterations,
        std::format("iterations  {}", state.max_iterations));
    row(state.bailout != defaults.bailout, std::format("bailout     {:.6g}", state.bailout));
    row(state.palette != defaults.palette,
        std::format("palette     f={:.4g} phase={:.4g}", state.palette.frequency,
                    state.palette.phase));
    if (!any) colored(k_dim, "all defaults");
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
    ImGui::PopItemWidth();
    return edited;
}

void section_status(const OverlayInfo& info) {
    ImGui::SeparatorText("status");
    if (info.cursor_valid) text("cursor " + vec4_string(info.cursor));
    text(std::format("frame  {:.2f} ms", info.frame_ms));
    if (info.shaders_building) colored(k_yellow, "shaders building ...");
    else text(std::format("shaders built in {:.0f} ms", 1000.0 * info.shader_build_seconds));
    if (!info.shader_error.empty()) colored(k_red, info.shader_error);
}

void section_keys() {
    ImGui::SeparatorText("keys");
    colored(k_dim, "drag: pan   wheel: zoom   1-6: rotate slice in 4D (shift: back)\n"
                   "Tab: overlay   Ctrl+S: save   Ctrl+R: reload file   Home: reset view");
}

} // namespace

bool draw_overlay(ViewState& state, const OverlayInfo& info) {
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
        section_state(state);
        edited = section_edit(state);
        section_status(info);
        section_keys();
    }
    ImGui::End();
    return edited;
}

} // namespace mj
