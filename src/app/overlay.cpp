#include "app/overlay.hpp"

#include "app/console.hpp"
#include "app/controls.hpp"
#include "app/field_editor.hpp"
#include "app/function_overlay.hpp"
#include "app/settings_overlay.hpp"
#include "app/views_overlay.hpp"
#include "app/widgets.hpp"
#include "core/compat.hpp"
#include "core/coordinates.hpp"
#include "core/embedded.hpp"
#include "core/formulas.hpp"
#include "core/navigation.hpp"
#include "core/state_fields.hpp"

#include <imgui.h>
#include <imgui_internal.h> // ui_contains: the windows of the last frame

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace mj {
namespace {

// The panel: a strip along the right edge of windows at least this wide and wider than
// tall, else a drop-down from the top (phones). Its free edge resizes it.
constexpr float k_side_min_window = 700.0f;
constexpr float k_side_width = 400.0f, k_side_min_width = 300.0f;
constexpr float k_drop_fraction = 0.6f, k_drop_min_height = 160.0f; // of the window's height
constexpr float k_margin = 8.0f;                                    // of the view buttons
ImVec2 view_buttons_size(240.0f, 60.0f); // with their margins, as last drawn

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
    return mj::format("({:.6g}, {:.6g}, {:.6g}, {:.6g})", v[0], v[1], v[2], v[3]);
}

// "Ctrl+S: " in front of a tooltip, or nothing for an action without a key.
std::string key_prefix(const Bindings& bindings, Action action) {
    const std::string keys = bindings.keys_text(action);
    return keys.empty() ? keys : keys + ": ";
}

// The layout must not jump while navigating: everything that changes often keeps a fixed
// number of lines, and the variable-length state list comes last. Only errors, which are
// rare and should catch the eye, add lines near the top.
void section_file(const OverlayInfo& info) {
    text(info.state_path.empty() ? "no state file (Ctrl+S needs a path)"
                                 : mj::format("{}{}", info.state_path, info.dirty ? "  *" : ""));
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
        text(mj::format("{:<18} {}", fields[i].path, fields[i].value));
        any = true;
    }
    if (!any) colored(k_dim, "all defaults");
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

// Jan's morph projection as a slider over perspective (0), orthographic (1) and reverse (2),
// which it equals at those values. The ends and the middle switch to the named projection, so
// states keep their names and the plain perspective path; the other projections hide it.
bool edit_perspective(Lens& lens) {
    float morph = 0.0f;
    switch (lens.projection) {
    case Projection::perspective:
        morph = 0.0f;
        break;
    case Projection::orthographic:
        morph = 1.0f;
        break;
    case Projection::reverse:
        morph = 2.0f;
        break;
    case Projection::morph:
        morph = static_cast<float>(lens.morph);
        break;
    default:
        return false;
    }
    const char* format = morph == 0.0f   ? "perspective"
                         : morph == 1.0f ? "orthographic"
                         : morph == 2.0f ? "reverse"
                                         : "%.3f";
    if (!ImGui::SliderFloat("morph", &morph, 0.0f, 2.0f, format)) return false;
    lens.projection = morph == 0.0f   ? Projection::perspective
                      : morph == 1.0f ? Projection::orthographic
                      : morph == 2.0f ? Projection::reverse
                                      : Projection::morph;
    lens.morph = morph;
    return true;
}

// Jan's surface colouring and camera pipeline (3D only).
bool edit_look(ViewState& state, const Bindings& bindings, const OverlayInfo& info,
               OverlayRequests& requests) {
    // Jan's "adaptive orbit distance estimation" and its hit threshold, and his escape threshold.
    bool edited = combo("march", state.raymarch.march, k_march_step_names);
    if (state.raymarch.march == MarchStep::distance) {
        float threshold = static_cast<float>(state.raymarch.step);
        if (ImGui::SliderFloat("DE threshold", &threshold, 0.0f, 0.05f, "%.6f",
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
    edited |= edit_perspective(state.lens);
    edited |= ImGui::Checkbox("depth of field", &state.lens.depth_of_field);
    if (state.lens.depth_of_field) {
        Lens& lens = state.lens;
        // Locked, the slider shows the focus the lock found.
        ImGui::BeginDisabled(lens.autofocus);
        float focus = static_cast<float>(lens.focus_distance);
        if (ImGui::SliderFloat("focus", &focus, 0.1f, 20.0f, "%.2f",
                               ImGuiSliderFlags_Logarithmic)) {
            lens.focus_distance = focus;
            edited = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("auto")) requests.action = OverlayAction::focus;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%sfocus on what the autofocus point shows",
                              key_prefix(bindings, Action::autofocus).c_str());
        // Jan's autofocus, locked on: the focus follows the view.
        edited |= ImGui::Checkbox("lock", &lens.autofocus);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%skeep focusing on what the autofocus point shows",
                              key_prefix(bindings, Action::autofocus_lock).c_str());
        ImGui::SameLine();
        if (ImGui::Button(info.picking_focus ? "click the view###pick" : "pick point###pick"))
            requests.action = OverlayAction::pick_focus;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("the next click on the view sets the autofocus point");
        ImGui::SameLine();
        if (ImGui::Button("centre")) {
            lens.focus_point = {};
            edited = true;
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%.2f, %.2f", lens.focus_point.x, lens.focus_point.y);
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

bool section_edit(ViewState& state, const Bindings& bindings, const OverlayInfo& info,
                  OverlayRequests& requests) {
    if (!ImGui::CollapsingHeader("look", ImGuiTreeNodeFlags_DefaultOpen)) return false;
    bool edited = false;
    ImGui::PushItemWidth(-90.0f);
    // The complex function view has its own fields (app/function_overlay.cpp).
    edited |= combo("formula", state.formula, k_formula_names);
    if (state.formula == Formula::surface) {
        edited |= edit_function(state);
        ImGui::PopItemWidth();
        return edited;
    }
    if (has_power(state.formula)) {
        edited |= ImGui::SliderInt("power", &state.power, 2, 16);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("z <- z^power + c; deep zoom only for 2");
    }
    if (algebra(state) != Algebra::none && !is_pair(algebra(state))) {
        // The fixed quaternion (Jan's sliders); the view's point supplies the other.
        const bool julia = is_julia(state.formula);
        const double min = -2.0, max = 2.0;
        edited |= ImGui::SliderScalarN(julia ? "c" : "z0", ImGuiDataType_Double,
                                       (julia ? state.fixed.c : state.fixed.z0).data(), 4, &min,
                                       &max, "%.3f");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip(julia ? "the fixed parameter c = (x, y, z, w);\n"
                                      "the point in 4D supplies z0"
                                    : "the fixed start z0 = (x, y, z, w);\n"
                                      "the point in 4D supplies c");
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
        edited |= edit_look(state, bindings, info, requests);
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
    if (!ImGui::CollapsingHeader("status", ImGuiTreeNodeFlags_DefaultOpen)) return;
    text(info.cursor_valid ? "cursor " + vec4_string(info.cursor) : "cursor -");
    text(mj::format("frame  {:.2f} ms   speed {:.3g}, turning {:.3g}", info.frame_ms,
                    info.speeds.move, info.speeds.turn));
    text(
        info.sample_progress > 0.0
            ? mj::format("resolution {:.0f}%   samples {} + {:.0f}%", 100.0 * info.resolution,
                         info.samples, 100.0 * info.sample_progress)
            : mj::format("resolution {:.0f}%   samples {}", 100.0 * info.resolution, info.samples));
    text(info.precision);
    ImGui::PushStyleColor(ImGuiCol_Text, info.precision_warning ? k_yellow : k_dim);
    text(info.precision_detail); // one line, clipped, always there
    ImGui::PopStyleColor();
    if (info.shaders_building)
        colored(k_yellow, "shaders building ...");
    else
        text(mj::format("shaders built in {:.0f} ms", 1000.0 * info.shader_build_seconds));
    colored(k_dim, "gpu: " + info.gpu);
    colored(k_dim, "shaders: " + info.shader_source);
}

// The bindings in effect (the settings tab changes them), and what has no binding.
void section_keys(const Bindings& bindings) {
    ImGui::SeparatorText("keys");
    ImGui::PushStyleColor(ImGuiCol_Text, k_dim);
    if (ImGui::BeginTable("keys", 2, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("key", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("action", ImGuiTableColumnFlags_WidthStretch);
        const auto row = [](const std::string& keys, std::string_view description) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", keys.empty() ? "-" : keys.c_str());
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%.*s", static_cast<int>(description.size()), description.data());
        };
        for (size_t i = 0; i < k_action_count; ++i) {
#ifndef MJ_HOT_RELOAD
            if (static_cast<Action>(i) == Action::reload_code) continue; // does nothing here
#endif
            row(bindings.keys_text(static_cast<Action>(i)), k_actions[i].description);
        }
        for (size_t i = 0; i < k_manipulator_count; ++i)
            row(bindings.buttons_text(static_cast<Manipulator>(i)), k_manipulators[i].description);
        ImGui::EndTable();
    }
    ImGui::TextWrapped("Ctrl with a drag or the wheel: 10x finer. A command without a value (set "
                       "fov, center c.im, turn yaw4, cut) gives the wheel to it. The commands "
                       "mandelbrot, julia and cut mandelbrot show the set flat and as a 3D cut. In "
                       "the console, help "
                       "lists the commands, help set the settings, help WORD searches, and a "
                       "click or tap on a line of a list opens it or gives it the wheel. Esc goes "
                       "back a step: typing, the wheel's value, "
                       "flying. Double click or tap: that point becomes the centre. "
                       "Click or tap (2D): pick the point for 'Julia at tap'. "
                       "Click after 'pick point' (3D, by the focus slider): the autofocus "
                       "point. Touch: drag as the left button; two fingers pinch to zoom and pan. "
                       "Drop a .json to open it (one without a frame is a look, applied onto "
                       "this view), a PNG for its view.");
    ImGui::PopStyleColor();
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

// The rotations by a step, back and forwards.
constexpr Action k_rotation_actions[6][2] = {
    {Action::rotate_xy_back, Action::rotate_xy}, {Action::rotate_xz_back, Action::rotate_xz},
    {Action::rotate_xw_back, Action::rotate_xw}, {Action::rotate_yz_back, Action::rotate_yz},
    {Action::rotate_yw_back, Action::rotate_yw}, {Action::rotate_zw_back, Action::rotate_zw},
};
constexpr char k_axis_letters[] = "xyzw";

// What world axis `axis` is for the formula: "c.re", "k part of c".
std::string axis_meaning(Formula formula, int axis) {
    constexpr const char* parts[] = {"i", "j", "k", "real"};
    if (has_parameter_plane(formula) || formula == Formula::surface)
        return coordinate_name(formula, axis);
    const char* of = is_julia(formula) ? "z0" : "c";
    if (algebra(formula) == Algebra::bristorbrot)
        return mj::format("{} of {}", k_axis_letters[axis], of);
    return mj::format("{} part of {}", parts[axis], of);
}

// The keys that move along axis `axis` out of the slice: "Shift+Space/C".
std::string offset_keys(const Bindings& bindings, int slice_dim, int axis) {
    const bool flat = slice_dim == 2;
    const std::string plus = bindings.keys_text(flat ? Action::go_up : Action::go_forward);
    const std::string minus = bindings.keys_text(flat ? Action::go_down : Action::go_back);
    std::string fourth = bindings.keys_text(Action::fourth);
    if (fourth.find("Shift") != std::string::npos) fourth = "Shift"; // either one
    if (!plus.empty() && !minus.empty() && (axis == 2 || !fourth.empty()))
        return mj::format("{}{}{}/{}", axis == 3 ? fourth : "", axis == 3 ? "+" : "", plus, minus);
    return mj::format("{}/{}",
                      bindings.keys_text(axis == 3 ? Action::move_4d_plus : Action::move_forward),
                      bindings.keys_text(axis == 3 ? Action::move_4d_minus : Action::move_back));
}

// What the panel remembers between frames.
struct Panel {
    float side_width = k_side_width;
    float drop_height = 0.0f;        // 0: k_drop_fraction of the window
    std::optional<Frame> mandelbrot; // the view "Julia" left, for "Mandelbrot" to return to
    std::string filter;              // of the fields tab
    MeshExportOptions mesh;
};

Panel& panel() {
    static Panel instance;
    return instance;
}

std::string complex_string(const Decimal& re, const Decimal& im) {
    const double x = re.to_double(), y = im.to_double();
    return mj::format("{:.6g} {} {:.6g}i", x, y < 0.0 ? '-' : '+', std::abs(y));
}

// 2D/3D, Mandelbrot/Julia (2D), the offsets out of the slice, rotations and views.
bool section_view(ViewState& state, const OverlayInfo& info, const Bindings& bindings,
                  OverlayRequests& requests) {
    if (!ImGui::CollapsingHeader("view", ImGuiTreeNodeFlags_DefaultOpen)) return false;
    bool edited = false;
    for (const int dim : {2, 3}) {
        if (dim == 3) ImGui::SameLine();
        if (ImGui::RadioButton(dim == 2 ? "2D" : "3D", state.slice_dim == dim) &&
            state.slice_dim != dim) {
            set_slice(state, dim);
            edited = true;
        }
    }
    Frame& frame = state.frame;
    if (state.slice_dim == 2 && state.formula == Formula::complex_pair) {
        // Julia of the c at the view centre or the last click/tap, and back.
        const Plane plane = classic_plane(frame);
        ImGui::SameLine(0.0f, 20.0f);
        ImGui::TextUnformatted(plane == Plane::mandelbrot ? "Mandelbrot (c plane)"
                               : plane == Plane::julia    ? "Julia (z0 plane)"
                                                          : "tilted plane");
        const auto to_julia = [&](const Point4& point) {
            if (plane == Plane::mandelbrot) panel().mandelbrot = frame;
            show_julia(state, point);
            edited = true;
        };
        if (ImGui::Button("Julia at centre")) to_julia(frame.origin);
        ImGui::SameLine();
        ImGui::BeginDisabled(!info.picked);
        if (ImGui::Button("Julia at tap") && info.picked) to_julia(*info.picked);
        ImGui::EndDisabled();
        if (plane == Plane::julia) {
            ImGui::SameLine();
            if (ImGui::Button("Mandelbrot")) {
                const Frame& back = panel().mandelbrot.value_or(Frame{});
                // Back to where Julia was entered, if it was entered at this c.
                if (panel().mandelbrot && classic_plane(back) == Plane::mandelbrot &&
                    std::abs(difference(back.origin, frame.origin)[2]) < 1.0 &&
                    to_vec4(frame.origin)[0] == 0.0)
                    frame = back;
                else
                    show_mandelbrot(state, frame.origin);
                edited = true;
            }
            colored(k_dim, "c = " + complex_string(frame.origin[2], frame.origin[3]));
        }
        colored(k_dim, info.picked
                           ? "tap: c = " + complex_string((*info.picked)[2], (*info.picked)[3])
                           : "tap: click or tap the view to pick a point");
    }

    // The position along the axes the slice leaves out.
    for (int axis = state.slice_dim; axis < 4; ++axis) {
        double offset = axis_offset(frame, axis);
        const double min = -2.5, max = 2.5;
        const std::string shown = mj::format("{} offset ({})", axis == 3 ? "4D" : "3D",
                                             offset_keys(bindings, state.slice_dim, axis));
        const std::string label = mj::format("{}###offset{}", shown, axis);
        ImGui::PushItemWidth(-ImGui::CalcTextSize(shown.c_str()).x - 8.0f);
        if (ImGui::SliderScalar(label.c_str(), ImGuiDataType_Double, &offset, &min, &max, "%.5f")) {
            set_axis_offset(frame, axis, offset);
            edited = true;
        }
        ImGui::PopItemWidth();
    }

    // Rotations by a step, repeating while held (exact angles: the command turn), and the reset.
    constexpr const char* planes[] = {"xy", "xz", "xw", "yz", "yw", "zw"};
    const float width = (ImGui::GetContentRegionAvail().x - 5.0f * 4.0f) / 6.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
    ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
    for (int i = 0; i < 6; ++i) {
        if (i % 3) ImGui::SameLine();
        ImGui::PushID(i);
        for (const bool back : {true, false}) {
            if (!back) ImGui::SameLine();
            const std::string label = mj::format("{}{}", planes[i], back ? "-" : "+");
            const Action action = k_rotation_actions[i][back ? 0 : 1];
            if (ImGui::Button(label.c_str(), ImVec2(width, 0.0f))) add(requests.actions, action);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%srotate in plane %s", key_prefix(bindings, action).c_str(),
                                  planes[i]);
        }
        ImGui::PopID();
    }
    ImGui::PopItemFlag();
    if (ImGui::Button("reset")) add(requests.actions, Action::reset);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%sback to the view in the state file",
                          key_prefix(bindings, Action::reset).c_str());
    ImGui::PopStyleVar();
    return edited;
}

// Jan's divider (3D): fixed in space, or attached to the camera (section mode).
bool section_cut(ViewState& state, const Bindings& bindings, OverlayRequests& requests) {
    if (!ImGui::CollapsingHeader("cut", ImGuiTreeNodeFlags_DefaultOpen)) return false;
    Divider& d = state.divider;
    bool edited = false;
    edited |= ImGui::Checkbox("cut", &d.enabled);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("draw one side of a plane only (Jan's divider)");
    // Which of the two; choosing one also turns the cut on.
    ImGui::SameLine(0.0f, 16.0f);
    if (ImGui::RadioButton("follows camera", d.follow_camera) && !(d.follow_camera && d.enabled)) {
        d.follow_camera = d.enabled = true;
        d.face = CutFace::flat; // what reads well: a cut face lit as a plane
        edited = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("a cut that moves with the camera: inside the set it shows a\n"
                          "cross-section instead of one colour");
    ImGui::SameLine();
    if (ImGui::RadioButton("fixed", !d.follow_camera) && (d.follow_camera || !d.enabled)) {
        // The point and the normal are as place_section last put them: nothing jumps.
        d.follow_camera = false;
        d.enabled = true;
        edited = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("a cut that stays where it is in space; coming from\n"
                          "\"follows camera\" it starts where that cut is now");
    const auto period_colours = [&] {
        bool period = state.surface.color_mode == ColorMode::period;
        if (ImGui::Checkbox("period colours", &period)) {
            state.surface.color_mode = period ? ColorMode::period : ColorMode::palette;
            edited = true;
        }
    };
    if (!d.enabled) {
        period_colours();
        // Every ray hits where it starts, at the eye: a screen of one colour. The distance
        // march hits within raymarch.step of the set too.
        const Raymarch& r = state.raymarch;
        const OrbitSample orbit =
            orbit_sample(state, camera_ray(state, 1, 1, 0, 0).origin, state.max_iterations);
        const bool inside =
            orbit.escape < 0 || (r.march == MarchStep::distance && orbit.distance <= r.step);
        if (state.formula != Formula::surface && inside)
            colored(k_yellow, "the eye is inside the set: choose \"follows camera\"");
        return edited;
    }
    ImGui::PushItemWidth(-90.0f);
    if (d.follow_camera) {
        edited |= slider("depth", d.depth, 0.01f, 10.0f, "%.3f", ImGuiSliderFlags_Logarithmic);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("times the distance to the point looked at: 1 cuts through it");
    } else {
        // The normal along a world axis, either way; lit: the side kept now.
        const Vec4 kept = kept_direction(d);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
        const float width = (ImGui::GetContentRegionAvail().x - 7.0f * 4.0f) / 8.0f;
        for (int axis = 0; axis < 4; ++axis)
            for (const double sign : {1.0, -1.0}) {
                if (axis || sign < 0.0) ImGui::SameLine();
                const char name[] = {sign < 0.0 ? '-' : '+', k_axis_letters[axis], '\0'};
                const bool lit = sign * kept[axis] > 1.0 - 1e-9;
                if (lit)
                    ImGui::PushStyleColor(ImGuiCol_Button,
                                          ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                if (ImGui::Button(name, ImVec2(width, 0.0f))) {
                    d.normal = {};
                    d.normal[axis] = sign;
                    d.keep_positive = true;
                    edited = true;
                }
                if (lit) ImGui::PopStyleColor();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                    ImGui::SetTooltip("the normal along world axis %s (%s):\n"
                                      "the cut keeps the side it points to",
                                      name, axis_meaning(state.formula, axis).c_str());
            }
        ImGui::PopStyleVar();
        edited |= ImGui::DragScalarN("point", ImGuiDataType_Double, d.point.data(), 4, 0.005f,
                                     nullptr, nullptr, "%.3f");
        edited |= ImGui::DragScalarN("normal", ImGuiDataType_Double, d.normal.data(), 4, 0.005f,
                                     nullptr, nullptr, "%.3f");
        if (has_parameter_plane(state.formula)) {
            const char* set = state.formula == Formula::burning_ship ? "Burning Ship"
                              : state.formula == Formula::tricorn    ? "Tricorn"
                                                                     : "Mandelbrot";
            if (ImGui::Button(set)) {
                d = parameter_plane_cut(state);
                edited = true;
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("a cut along the plane z0 = 0, the %s set: through z0 = 0,\n"
                                  "the normal along z0 within the 3D slice, the cut face flat.\n"
                                  "The face is that set itself where the slice passes through\n"
                                  "z0 = 0 (4D offset 0 in the default orientation)",
                                  set);
            ImGui::SameLine();
        }
        if (ImGui::Button("at the view")) {
            d.point = to_vec4(state.frame.origin);
            d.normal = state.frame.axes[2];
            d.keep_positive = true;
            edited = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("through the point looked at, facing the view");
        ImGui::SameLine();
        if (ImGui::Button("flip")) {
            d.keep_positive = !d.keep_positive;
            edited = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("keep the other side");
        const bool in_slice = slice_part(state.frame, kept) >= k_min_slice_part;
        ImGui::SameLine();
        ImGui::BeginDisabled(!in_slice);
        if (ImGui::Button("face it")) add(requests.actions, Action::face_cut);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%slook straight at the cut face, from the side cut away;\n"
                              "the view turns within the 3D slice",
                              key_prefix(bindings, Action::face_cut).c_str());
        if (!in_slice)
            colored(k_yellow, "the normal is perpendicular to the 3D slice: the cut shows "
                              "all of it or nothing");
    }
    ImGui::PopItemWidth();
    ImGui::SetNextItemWidth(90.0f);
    edited |= combo("cut face", d.face, k_cut_face_names);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("orbit: Jan's, the orbit's gradient (chaotic inside the set)\n"
                          "flat: lit as the plane it is");
    ImGui::SameLine(0.0f, 16.0f);
    period_colours();
    return edited;
}

// The 3D slice as a printable mesh, with mjmesh's defaults (app/mesh_export.hpp).
void section_mesh(const OverlayInfo& info, OverlayRequests& requests) {
    if (!ImGui::CollapsingHeader("export mesh")) return;
    MeshExportOptions& o = panel().mesh;
    ImGui::PushItemWidth(-110.0f);
    ImGui::SliderInt("resolution", &o.mesh.resolution, 32, k_max_mesh_resolution, "%d^3",
                     ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("voxels along the side of the box (half-size raymarch.bound_radius)");
    float thicken = static_cast<float>(o.mesh.thicken.value);
    if (ImGui::SliderFloat("thicken (vox)", &thicken, 0.0f, 4.0f, "%.2f")) {
        o.mesh.thicken = {thicken, Length::Unit::voxels};
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("solid where the distance estimate is below this many voxels:\n"
                          "filaments that would not survive printing get fatter");
    ImGui::PopItemWidth();
    ImGui::Checkbox("fill cavities", &o.mesh.fill_cavities);
    ImGui::SameLine();
    constexpr std::string_view formats[] = {"STL", "PLY (colours)"};
    ImGui::SetNextItemWidth(130.0f);
    combo("##format", o.format, formats);
    if (info.mesh_busy) {
        // The export runs a few milliseconds per frame; the view goes on meanwhile.
        if (ImGui::Button("cancel")) requests.cancel_mesh = true;
        ImGui::SameLine();
        const std::string label =
            mj::format("{} {:.0f}%", info.mesh_stage, 100.0 * info.mesh_progress);
        ImGui::ProgressBar(static_cast<float>(info.mesh_progress), ImVec2(-FLT_MIN, 0.0f),
                           label.c_str());
    } else if (ImGui::Button(o.format == MeshFormat::stl ? "export STL" : "export PLY")) {
        requests.export_mesh = o;
    }
    if (!info.mesh_busy && !info.mesh_status.empty())
        colored(info.mesh_failed ? k_red : k_dim, info.mesh_status);
}

// Native: the keys' actions; web: a link with the state, and downloads.
void section_buttons([[maybe_unused]] const Bindings& bindings, OverlayRequests& requests) {
    OverlayAction& action = requests.action;
#ifdef __EMSCRIPTEN__
    if (ImGui::Button("open")) action = OverlayAction::open;
    ImGui::SameLine();
    if (ImGui::Button("copy link, download state")) action = OverlayAction::save;
    ImGui::SameLine();
    if (ImGui::Button("download PNG")) action = OverlayAction::screenshot;
#else
    // The labels name the keys; the IDs after ### stay put when they are rebound.
    const auto button = [&](const char* name, Action key) {
        const std::string keys = bindings.keys_text(key);
        return ImGui::Button((keys.empty() ? mj::format("{}###{}", name, name)
                                           : mj::format("{} ({})###{}", name, keys, name))
                                 .c_str());
    };
    if (button("open", Action::open)) action = OverlayAction::open;
    ImGui::SameLine();
    if (button("save", Action::save)) action = OverlayAction::save;
    ImGui::SameLine();
    if (button("screenshot", Action::screenshot)) action = OverlayAction::screenshot;
#endif
    // The built-in example states (states/ and the tour's); one shows its view.
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##examples", "examples", ImGuiComboFlags_HeightLarge)) {
        for (const EmbeddedFile& example : embedded_states())
            if (ImGui::Selectable(std::string(example.name).c_str()))
                requests.example = example.name;
        ImGui::EndCombo();
    }
    draw_look_menu(requests.views); // and a look onto the view shown (app/views_overlay.hpp)
}

// The window point of a world point on a 2D view, if it lies in the slice.
std::optional<ImVec2> screen_point(const Frame& frame, const Point4& point) {
    const Vec4 d = difference(point, frame.origin);
    const double u = dot(d, frame.axes[0]) / frame.scale, v = dot(d, frame.axes[1]) / frame.scale;
    const double off = std::hypot(dot(d, frame.axes[2]), dot(d, frame.axes[3])) / frame.scale;
    if (off > 1e-3 || std::abs(u) > 1e4 || std::abs(v) > 1e4) return std::nullopt;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float h = viewport->Size.y;
    return ImVec2(viewport->Pos.x + 0.5f * (static_cast<float>(u) * h + viewport->Size.x),
                  viewport->Pos.y + 0.5f * (h - static_cast<float>(v) * h));
}

// A cross at the picked point, behind the panel.
void draw_picked(const ViewState& state, const OverlayInfo& info) {
    if (state.slice_dim != 2 || !info.picked) return;
    const auto p = screen_point(state.frame, *info.picked);
    if (!p) return;
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    for (const auto& [color, width] :
         {std::pair{IM_COL32(0, 0, 0, 160), 3.0f}, std::pair{IM_COL32(255, 255, 255, 230), 1.5f}}) {
        draw->AddLine(ImVec2(p->x - 9.0f, p->y), ImVec2(p->x - 3.0f, p->y), color, width);
        draw->AddLine(ImVec2(p->x + 3.0f, p->y), ImVec2(p->x + 9.0f, p->y), color, width);
        draw->AddLine(ImVec2(p->x, p->y - 9.0f), ImVec2(p->x, p->y - 3.0f), color, width);
        draw->AddLine(ImVec2(p->x, p->y + 3.0f), ImVec2(p->x, p->y + 9.0f), color, width);
    }
}

// A ring at the autofocus point while the autofocus lock follows it or a click is to pick it,
// behind the panel.
void draw_focus_point(const ViewState& state, const OverlayInfo& info) {
    const Lens& lens = state.lens;
    if (state.slice_dim != 3 || !(info.picking_focus || (lens.autofocus && lens.depth_of_field)))
        return;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 p(viewport->Pos.x + static_cast<float>(lens.focus_point.x) * viewport->Size.x,
                   viewport->Pos.y +
                       static_cast<float>(1.0 - lens.focus_point.y) * viewport->Size.y);
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    for (const auto& [color, width] :
         {std::pair{IM_COL32(0, 0, 0, 160), 3.0f}, std::pair{IM_COL32(255, 255, 255, 230), 1.5f}}) {
        draw->AddCircle(p, 10.0f, color, 0, width);
        draw->AddCircle(p, 1.5f, color, 0, width);
    }
}

// Places the panel for this frame; returns whether it is the side strip.
bool place_panel() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 pos = viewport->WorkPos, size = viewport->WorkSize;
    Panel& p = panel();
    if (size.x >= k_side_min_window && size.x >= size.y) {
        const float max_width = std::max(k_side_min_width, 0.7f * size.x);
        const float width = std::clamp(p.side_width, k_side_min_width, max_width);
        // Below the view buttons (draw_view_buttons) where it would reach them.
        const float top = size.x - width < view_buttons_size.x ? view_buttons_size.y : 0.0f;
        ImGui::SetNextWindowPos(ImVec2(pos.x + size.x - width, pos.y + top));
        ImGui::SetNextWindowSize(ImVec2(width, size.y - top));
        ImGui::SetNextWindowSizeConstraints(ImVec2(k_side_min_width, size.y - top),
                                            ImVec2(max_width, size.y - top));
        return true;
    }
    const float top = view_buttons_size.y, room = size.y - top;
    const float min_height = std::min(k_drop_min_height, room);
    const float height =
        std::clamp(p.drop_height > 0.0f ? p.drop_height : k_drop_fraction * room, min_height, room);
    ImGui::SetNextWindowPos(ImVec2(pos.x, pos.y + top));
    ImGui::SetNextWindowSize(ImVec2(size.x, height));
    ImGui::SetNextWindowSizeConstraints(ImVec2(size.x, min_height), ImVec2(size.x, room));
    return false;
}

} // namespace

bool draw_overlay(ViewState& state, UserSettings& settings, const OverlayInfo& info,
                  bool& focus_console, OverlayRequests& requests) {
    draw_picked(state, info);
    draw_focus_point(state, info);
    const bool side = place_panel();
    ImGui::SetNextWindowBgAlpha(0.85f);
    // Resizable at its free edge (the constraints fix the other size); no title, no moving.
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoScrollbar;
    // Touch screens: larger targets.
    if (!side) {
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 6.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 7.0f));
    }
    bool edited = false;
    if (ImGui::Begin("overlay", nullptr, flags)) {
        (side ? panel().side_width : panel().drop_height) =
            side ? ImGui::GetWindowWidth() : ImGui::GetWindowHeight();
        section_file(info);
        section_buttons(settings.bindings, requests);
        if (ImGui::BeginTabBar("tabs", ImGuiTabBarFlags_FittingPolicyScroll)) {
#ifdef MJ_VIDEO_EXPORT
            const bool export_key = export_image_wants_tab() || export_video_wants_tab();
#else
            const bool export_key = export_image_wants_tab();
#endif
            if (ImGui::BeginTabItem("quick", nullptr,
                                    export_key ? ImGuiTabItemFlags_SetSelected : 0)) {
                if (ImGui::BeginChild("quick")) {
                    edited |= section_view(state, info, settings.bindings, requests);
                    section_saved_views(info.views, requests.views);
                    edited |= section_edit(state, settings.bindings, info, requests);
                    if (state.slice_dim == 3 && state.formula != Formula::surface) {
                        edited |= section_cut(state, settings.bindings, requests);
                        section_mesh(info, requests);
                    }
                    section_export_image(state, info.image_export, requests.image_export);
#ifdef MJ_VIDEO_EXPORT
                    section_export_video(state, info.video_export, requests.video_export);
#endif
                    section_status(info);
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("fields")) {
                ImGui::SetNextItemWidth(-FLT_MIN);
                input_text("##filter", panel().filter);
                if (panel().filter.empty() && !ImGui::IsItemActive()) {
                    // A hint in the empty box.
                    const ImVec2 at = ImGui::GetItemRectMin();
                    ImGui::GetWindowDrawList()->AddText(
                        ImVec2(at.x + ImGui::GetStyle().FramePadding.x,
                               at.y + ImGui::GetStyle().FramePadding.y),
                        ImGui::GetColorU32(ImGuiCol_TextDisabled), "filter, e.g. light, step");
                }
                if (ImGui::BeginChild("fields")) edited |= edit_all_fields(state, panel().filter);
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            // Problems logged while the console was not shown are counted on its tab.
            const int problems = unseen_console_problems();
            const std::string console =
                problems ? mj::format("console ({})###console", problems) : "console###console";
            if (problems) ImGui::PushStyleColor(ImGuiCol_Text, k_yellow);
            const bool console_open = ImGui::BeginTabItem(
                console.c_str(), nullptr, focus_console ? ImGuiTabItemFlags_SetSelected : 0);
            if (problems) ImGui::PopStyleColor();
            if (console_open) {
                draw_console(state, requests, std::exchange(focus_console, false));
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("settings")) {
                if (ImGui::BeginChild("settings")) draw_settings_tab(settings, requests);
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("help")) {
                if (ImGui::BeginChild("help")) {
                    section_keys(settings.bindings);
                    section_state(state);
                    section_licenses();
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }
    ImGui::End();
    if (!side) ImGui::PopStyleVar(2);
    return edited;
}

const MeshExportOptions& mesh_export_options() {
    return panel().mesh;
}

namespace {

constexpr ImVec2 k_pad_button(36.0f, 36.0f); // 8 in a row fit a 360-point phone

void pad_contents(TouchPad& pad) {
    // Held: move along the view's axes 0-3, in 2D as in 3D.
    struct Move {
        const char* label;
        Action action;
    };
    constexpr Move moves[] = {
        {"-x", Action::move_left},     {"+x", Action::move_right},   {"-y", Action::move_down},
        {"+y", Action::move_up},       {"-z", Action::move_back},    {"+z", Action::move_forward},
        {"-w", Action::move_4d_minus}, {"+w", Action::move_4d_plus},
    };
    for (const Move& move : moves) {
        if (&move != moves) ImGui::SameLine();
        ImGui::Button(move.label, k_pad_button);
        if (ImGui::IsItemActive()) add(pad.held, move.action);
    }
    // Repeating while held: rotate in the planes 01 02 03 12 13 23.
    ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
    constexpr const char* planes[] = {"xy", "xz", "xw", "yz", "yw", "zw"};
    for (int i = 0; i < 6; ++i) {
        if (i % 3) ImGui::SameLine();
        ImGui::PushID(i);
        for (const bool back : {true, false}) {
            if (!back) ImGui::SameLine(0.0f, 2.0f);
            const std::string label = mj::format("{}{}", planes[i], back ? "-" : "+");
            if (ImGui::Button(label.c_str(), ImVec2(k_pad_button.x + 10.0f, k_pad_button.y)))
                add(pad.pressed, k_rotation_actions[i][back ? 0 : 1]);
        }
        ImGui::PopID();
    }
    if (ImGui::Button("slower", ImVec2(0.0f, k_pad_button.y))) add(pad.pressed, Action::slower);
    ImGui::SameLine();
    if (ImGui::Button("faster", ImVec2(0.0f, k_pad_button.y))) add(pad.pressed, Action::faster);
    ImGui::PopItemFlag();
    ImGui::SameLine();
    if (ImGui::Button("reset", ImVec2(0.0f, k_pad_button.y))) add(pad.pressed, Action::reset);
}

} // namespace

bool draw_view_buttons(bool& overlay_visible, TouchPad& pad, const Steer& steer) {
    bool release = false;
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoBringToFrontOnFocus;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 8.0f));
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + k_margin, viewport->WorkPos.y + k_margin));
    ImGui::SetNextWindowBgAlpha(0.5f);
    if (ImGui::Begin("view buttons", nullptr, flags)) {
        // Above the overlay, which covers a phone's whole width.
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        if (ImGui::Button(overlay_visible ? "hide menu" : "menu"))
            overlay_visible = !overlay_visible;
        ImGui::SameLine();
        if (ImGui::Button(pad.visible ? "hide controls" : "controls")) pad.visible = !pad.visible;
        // Beside the buttons, on a phone below them.
        bool same_line = viewport->WorkSize.x >= k_side_min_window;
        const auto next = [&] {
            if (std::exchange(same_line, true)) ImGui::SameLine(0.0f, 14.0f);
            ImGui::AlignTextToFramePadding();
        };
        if (!steer.mode.empty()) {
            next();
            ImGui::TextUnformatted(steer.mode.c_str());
        }
        if (!steer.dial.empty()) {
            next();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.5f, 0.1f, 0.9f));
            release = ImGui::Button(mj::format("{}  x###dial", steer.dial).c_str());
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("the wheel changes this (Ctrl: 10x finer);\n"
                                  "Esc or a click here gives it back to zooming");
        }
        if (!steer.speed.empty()) {
            next();
            ImGui::TextUnformatted(steer.speed.c_str());
        }
        const ImVec2 size = ImGui::GetWindowSize();
        view_buttons_size = ImVec2(size.x + 2.0f * k_margin, size.y + 2.0f * k_margin);
    }
    ImGui::End();
    pad.held.reset();
    pad.pressed.reset();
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
    return release;
}

bool ui_contains(float x, float y) {
    const ImGuiContext& context = *ImGui::GetCurrentContext();
    for (const ImGuiWindow* window : context.Windows)
        if (window->WasActive && !window->Hidden && window->Rect().Contains(ImVec2(x, y)))
            return true;
    return false;
}

} // namespace mj
