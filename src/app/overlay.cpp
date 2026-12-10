#include "app/overlay.hpp"

#include "app/function_overlay.hpp"
#include "core/embedded.hpp"
#include "core/state_fields.hpp"

#include <imgui.h>
#include <imgui_internal.h> // ui_contains: the windows of the last frame

#include <algorithm>
#include <format>
#include <vector>

namespace mj {
namespace {

constexpr float k_width = 340.0f;
constexpr ImVec2 k_view_buttons_size(240.0f, 60.0f); // with their margin, about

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

bool slider(const char* label, double& value, float min, float max, const char* format,
            ImGuiSliderFlags flags = 0) {
    float v = static_cast<float>(value);
    if (!ImGui::SliderFloat(label, &v, min, max, format, flags)) return false;
    value = v;
    return true;
}

// Orbit traps, interior periods and grid lines (coloring.glsl): the settings that matter.
bool edit_coloring(Surface& s) {
    bool edited = false;
    if (s.color_mode == ColorMode::trap) {
        edited |= combo("trap", s.trap.shape, k_trap_shape_names);
        edited |=
            slider("trap scale", s.trap.scale, 0.005f, 2.0f, "%.3f", ImGuiSliderFlags_Logarithmic);
        edited |= ImGui::Checkbox("closest iteration", &s.trap.iteration);
    } else if (s.color_mode == ColorMode::period) {
        edited |= ImGui::SliderInt("rings", &s.period.rings, 0, 16);
        edited |= ImGui::SliderInt("burn-in", &s.period.iterations, 50, 20000, "%d",
                                   ImGuiSliderFlags_Logarithmic);
    }
    edited |= ImGui::Checkbox("lines", &s.lines.enabled);
    if (s.lines.enabled) {
        ImGui::SameLine();
        ImGui::PushItemWidth(100.0f);
        edited |= combo("##line coordinates", s.lines.coordinates, k_line_coordinates_names);
        ImGui::PopItemWidth();
        edited |=
            slider("spacing", s.lines.spacing, 0.005f, 1.0f, "%.3f", ImGuiSliderFlags_Logarithmic);
        edited |= slider("line width", s.lines.width, 0.25f, 6.0f, "%.2f");
    }
    return edited;
}

// Jan's surface colouring and camera pipeline (3D only).
bool edit_look(ViewState& state) {
    // Jan's "adaptive orbit distance estimation" and its hit threshold, and his escape threshold.
    bool edited = combo("march", state.raymarch.march, k_march_step_names);
    if (state.raymarch.march == MarchStep::distance) {
        float threshold = static_cast<float>(state.raymarch.step);
        if (ImGui::SliderFloat("DE threshold", &threshold, 1e-4f, 0.05f, "%.4f",
                               ImGuiSliderFlags_Logarithmic)) {
            state.raymarch.step = threshold;
            edited = true;
        }
    }
    edited |= combo("escape radius", state.raymarch.escape_radius, k_escape_radius_names);
    edited |= combo("palette", state.surface.palette, k_surface_palette_names);
    edited |= ImGui::Checkbox("smooth colouring", &state.surface.smooth);
    float exposure = static_cast<float>(state.camera.exposure);
    if (ImGui::SliderFloat("exposure EV", &exposure, -3.0f, 3.0f, "%.2f")) {
        state.camera.exposure = exposure;
        edited = true;
    }
    edited |= combo("tone mapping", state.camera.tone_mapping, k_tone_mapping_names);
    edited |= combo("colour mode", state.surface.color_mode, k_color_mode_names);
    edited |= edit_coloring(state.surface);
    edited |= combo("projection", state.lens.projection, k_projection_names);
    edited |= ImGui::Checkbox("depth of field", &state.lens.depth_of_field);
    if (state.lens.depth_of_field) {
        float focus = static_cast<float>(state.lens.focus_distance);
        if (ImGui::SliderFloat("focus", &focus, 0.1f, 20.0f, "%.2f",
                               ImGuiSliderFlags_Logarithmic)) {
            state.lens.focus_distance = focus;
            edited = true;
        }
    }
    // Jan's ghost-ray overlay: rays tilted towards +-axis 3, the direction the slice leaves out.
    edited |= ImGui::Checkbox("ghost rays", &state.ghost_rays.enabled);
    if (state.ghost_rays.enabled) {
        GhostRays& g = state.ghost_rays;
        float strength = static_cast<float>(g.strength), angle = static_cast<float>(g.angle);
        if (ImGui::SliderFloat("ghost strength", &strength, 0.0f, 1.0f, "%.2f")) {
            g.strength = strength;
            edited = true;
        }
        if (ImGui::SliderFloat("ghost angle", &angle, 0.0f, 90.0f, "%.2f deg")) {
            g.angle = angle;
            edited = true;
        }
        edited |= ImGui::SliderInt("rays per side", &g.count, 1, 8);
    }
    edited |= combo("material", state.material.mode, k_material_mode_names);
    edited |= ImGui::Checkbox("floor", &state.floor.enabled);
    if (state.floor.enabled) {
        ImGui::SameLine();
        ImGui::PushItemWidth(100.0f);
        edited |= combo("##floor mode", state.floor.mode, k_floor_mode_names);
        ImGui::PopItemWidth();
    }
    // Lighting beyond Jan's (lighting.glsl); the parameters are in the state.
    edited |= ImGui::Checkbox("AO", &state.lighting.ao);
    ImGui::SameLine();
    edited |= ImGui::Checkbox("soft shadows", &state.lighting.soft_shadows);
    ImGui::SameLine();
    edited |= ImGui::Checkbox("GI", &state.lighting.gi);
    // The atmosphere, with its defaults (state files and --set tune it).
    edited |= ImGui::Checkbox("glow", &state.atmosphere.glow);
    ImGui::SameLine();
    edited |= ImGui::Checkbox("fog", &state.atmosphere.fog);
    ImGui::SameLine();
    edited |= ImGui::Checkbox("bloom", &state.atmosphere.bloom);
    return edited;
}

bool section_edit(ViewState& state) {
    ImGui::SeparatorText("edit");
    bool edited = false;
    ImGui::PushItemWidth(-90.0f);
    // The complex function view has its own fields (app/function_overlay.cpp).
    edited |= combo("formula", state.formula, k_formula_names);
    if (state.formula == Formula::surface) {
        edited |= edit_function(state);
        ImGui::PopItemWidth();
        return edited;
    }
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
    if (state.slice_dim == 3) {
        edited |= edit_look(state);
    } else {
        // The interior coloured by the period of c's attracting cycle (period.glsl).
        bool period = state.surface.color_mode == ColorMode::period;
        if (ImGui::Checkbox("interior period", &period)) {
            state.surface.color_mode = period ? ColorMode::period : ColorMode::palette;
            edited = true;
        }
    }
    ImGui::PopItemWidth();
    return edited;
}

void section_status(const OverlayInfo& info) {
    ImGui::SeparatorText("status");
    text(info.cursor_valid ? "cursor " + vec4_string(info.cursor) : "cursor -");
    text(std::format("frame  {:.2f} ms   speed {:.3g}", info.frame_ms, info.move_speed));
    text(std::format("resolution {:.0f}%   samples {}", 100.0 * info.resolution, info.samples));
    text(info.precision);
    ImGui::PushStyleColor(ImGuiCol_Text, info.precision_warning ? k_yellow : k_dim);
    text(info.precision_detail); // one line, clipped, always there
    ImGui::PopStyleColor();
    if (info.shaders_building)
        colored(k_yellow, "shaders building ...");
    else
        text(std::format("shaders built in {:.0f} ms", 1000.0 * info.shader_build_seconds));
    colored(k_dim, "gpu: " + info.gpu);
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
                   "touch: drag as the mouse; two fingers pinch to zoom and pan\n"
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
    const float width = std::min(k_width, viewport->WorkSize.x); // phones
    // Below the view buttons (draw_view_buttons) where it would reach them.
    const float top =
        viewport->WorkSize.x - width < k_view_buttons_size.x ? k_view_buttons_size.y : 0.0f;
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - width, viewport->WorkPos.y + top));
    ImGui::SetNextWindowSize(ImVec2(width, viewport->WorkSize.y - top));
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

namespace {

// A key press as the viewer's key handler sees it.
SDL_KeyboardEvent key_event(SDL_Keycode key, SDL_Keymod mod = SDL_KMOD_NONE) {
    SDL_KeyboardEvent event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key = key;
    event.mod = mod;
    event.down = true;
    return event;
}

constexpr ImVec2 k_pad_button(36.0f, 36.0f); // 8 in a row fit a 360-point phone

void pad_contents(TouchPad& pad) {
    // Held: move along the view's axes 0-3 (A/D, C/Space, S/W, Q/E).
    struct Move {
        const char* label;
        SDL_Scancode key;
    };
    constexpr Move moves[] = {
        {"-x", SDL_SCANCODE_A},     {"+x", SDL_SCANCODE_D}, {"-y", SDL_SCANCODE_C},
        {"+y", SDL_SCANCODE_SPACE}, {"-z", SDL_SCANCODE_S}, {"+z", SDL_SCANCODE_W},
        {"-w", SDL_SCANCODE_Q},     {"+w", SDL_SCANCODE_E},
    };
    for (const Move& move : moves) {
        if (&move != moves) ImGui::SameLine();
        ImGui::Button(move.label, k_pad_button);
        if (ImGui::IsItemActive()) pad.held.push_back(move.key);
    }
    // Repeating while held: rotate in the planes 01 02 03 12 13 23 (keys 1-6, Shift: back).
    ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
    constexpr const char* planes[] = {"xy", "xz", "xw", "yz", "yw", "zw"};
    for (int i = 0; i < 6; ++i) {
        if (i % 3) ImGui::SameLine();
        ImGui::PushID(i);
        for (const bool back : {true, false}) {
            if (!back) ImGui::SameLine(0.0f, 2.0f);
            const std::string label = std::format("{}{}", planes[i], back ? "-" : "+");
            if (ImGui::Button(label.c_str(), ImVec2(k_pad_button.x + 10.0f, k_pad_button.y)))
                pad.keys.push_back(key_event(SDLK_1 + i, back ? SDL_KMOD_LSHIFT : SDL_KMOD_NONE));
        }
        ImGui::PopID();
    }
    if (ImGui::Button("slower", ImVec2(0.0f, k_pad_button.y)))
        pad.keys.push_back(key_event(SDLK_MINUS));
    ImGui::SameLine();
    if (ImGui::Button("faster", ImVec2(0.0f, k_pad_button.y)))
        pad.keys.push_back(key_event(SDLK_PLUS));
    ImGui::PopItemFlag();
    ImGui::SameLine();
    if (ImGui::Button("reset", ImVec2(0.0f, k_pad_button.y))) pad.keys.push_back(key_event(SDLK_R));
}

} // namespace

void draw_view_buttons(bool& overlay_visible, TouchPad& pad) {
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoBringToFrontOnFocus;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 8.0f));
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + 8.0f, viewport->WorkPos.y + 8.0f));
    ImGui::SetNextWindowBgAlpha(0.5f);
    if (ImGui::Begin("view buttons", nullptr, flags)) {
        // Above the overlay, which covers a phone's whole width.
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        if (ImGui::Button(overlay_visible ? "hide menu" : "menu"))
            overlay_visible = !overlay_visible;
        ImGui::SameLine();
        if (ImGui::Button(pad.visible ? "hide controls" : "controls")) pad.visible = !pad.visible;
    }
    ImGui::End();
    pad.held.clear();
    pad.keys.clear();
    if (pad.visible) {
        ImGui::SetNextWindowPos(
            ImVec2(viewport->WorkPos.x + 8.0f, viewport->WorkPos.y + viewport->WorkSize.y - 8.0f),
            ImGuiCond_Always, ImVec2(0.0f, 1.0f));
        ImGui::SetNextWindowBgAlpha(0.5f);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 6.0f));
        if (ImGui::Begin("touch pad", nullptr, flags)) pad_contents(pad);
        ImGui::End();
        ImGui::PopStyleVar();
    }
    ImGui::PopStyleVar();
}

bool ui_contains(float x, float y) {
    const ImGuiContext& context = *ImGui::GetCurrentContext();
    for (const ImGuiWindow* window : context.Windows)
        if (window->WasActive && !window->Hidden && window->Rect().Contains(ImVec2(x, y)))
            return true;
    return false;
}

} // namespace mj
