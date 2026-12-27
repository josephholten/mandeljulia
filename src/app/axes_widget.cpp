#include "app/axes_widget.hpp"

#include "core/axes_view.hpp"
#include "core/coordinates.hpp"

#include <imgui.h>
#include <imgui_internal.h> // where the panel and the buttons are

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>

namespace mj {
namespace {

// Warm for the first complex number, cool for the second; the real part strong, the imaginary
// part pale. Told apart by lightness too, for colour-blind viewers.
constexpr std::array<ImU32, 4> k_colors{IM_COL32(240, 100, 60, 255), IM_COL32(250, 225, 80, 255),
                                        IM_COL32(70, 150, 255, 255), IM_COL32(190, 235, 255, 255)};
constexpr ImU32 k_text = IM_COL32(255, 255, 255, 235);
constexpr ImU32 k_dim_text = IM_COL32(200, 200, 200, 190);
constexpr ImU32 k_outline = IM_COL32(0, 0, 0, 170); // around everything, for bright pictures

// Sizes in units of the font's, so that the widget grows with it.
constexpr float k_arm = 3.6f;    // an axis in the plane of the screen
constexpr float k_label = 3.6f;  // room for a label beside it: "Re z0"
constexpr float k_gap = 0.4f;    // between a tip and its label
constexpr float k_head = 0.6f;   // the arrowhead's length
constexpr float k_ring = 0.4f;   // the ring's radius
constexpr float k_margin = 8.0f; // points, as the view buttons'

void outlined_text(ImDrawList* draw, ImVec2 at, ImU32 color, const std::string& text, float unit) {
    for (const float dx : {-unit, 0.0f, unit})
        for (const float dy : {-unit, 0.0f, unit})
            if (dx != 0.0f || dy != 0.0f)
                draw->AddText(ImVec2(at.x + dx, at.y + dy), IM_COL32(0, 0, 0, 120), text.c_str());
    draw->AddText(at, color, text.c_str());
}

// From `from` to `tip` (apart), thicker by `size`.
void arrow(ImDrawList* draw, ImVec2 from, ImVec2 tip, ImU32 color, float size, float unit) {
    const float dx = tip.x - from.x, dy = tip.y - from.y, length = std::hypot(dx, dy);
    const ImVec2 d(dx / length, dy / length);
    const float head = std::min(k_head * 13.0f * unit * size, length);
    const ImVec2 neck(tip.x - head * d.x, tip.y - head * d.y);
    const auto head_shape = [&](float grow, ImU32 c) {
        const float half = 0.42f * head + grow;
        const ImVec2 base(neck.x - grow * d.x, neck.y - grow * d.y);
        draw->AddTriangleFilled(ImVec2(tip.x + 1.8f * grow * d.x, tip.y + 1.8f * grow * d.y),
                                ImVec2(base.x - half * d.y, base.y + half * d.x),
                                ImVec2(base.x + half * d.y, base.y - half * d.x), c);
    };
    const float width = 2.2f * unit * size;
    draw->AddLine(from, neck, k_outline, width + 2.0f * unit);
    head_shape(unit, k_outline);
    draw->AddLine(from, ImVec2(neck.x + d.x, neck.y + d.y), color, width);
    head_shape(0.0f, color);
}

// An axis along the view direction: a dot towards the viewer, a cross away.
void ring(ImDrawList* draw, ImVec2 at, ImU32 color, bool away, float radius, float unit) {
    draw->AddCircleFilled(at, radius + 1.8f * unit, k_outline);
    draw->AddCircle(at, radius, color, 0, 1.6f * unit);
    if (!away) return draw->AddCircleFilled(at, 0.4f * radius, color);
    const float r = 0.62f * radius;
    draw->AddLine(ImVec2(at.x - r, at.y - r), ImVec2(at.x + r, at.y + r), color, 1.6f * unit);
    draw->AddLine(ImVec2(at.x - r, at.y + r), ImVec2(at.x + r, at.y - r), color, 1.6f * unit);
}

// The window of this name if this frame shows it.
const ImGuiWindow* shown(const char* name) {
    const ImGuiWindow* window = ImGui::FindWindowByName(name);
    return window && window->Active && !window->Hidden ? window : nullptr;
}

} // namespace

void draw_axes_widget(const ViewState& state, float bottom) {
    static std::optional<int> faced; // the axis named last (see facing)
    if (state.slice_dim != 3) return faced.reset();

    const float font = ImGui::GetFontSize(), unit = font / 13.0f, line = 1.2f * font;
    const float half_width = (k_arm + k_gap + k_label) * font;
    const float half_height = (k_arm + k_gap + 1.0f) * font;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float left = viewport->WorkPos.x + k_margin;
    float floor = viewport->WorkPos.y + viewport->WorkSize.y - k_margin - bottom;
    if (const ImGuiWindow* pad = shown("touch pad")) floor = std::min(floor, pad->Pos.y - k_margin);
    const ImRect area(left, floor - 2.0f * half_height - 2.0f * line, left + 2.0f * half_width,
                      floor);
    if (area.Min.y < viewport->WorkPos.y) return;
    for (const char* name : {"overlay", "view buttons"})
        if (const ImGuiWindow* window = shown(name); window && window->Rect().Overlaps(area))
            return;

    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    const ImVec2 centre(left + half_width, area.Min.y + half_height);
    const float arm = k_arm * font;
    const std::array<AxisInView, 4> axes = axes_in_view(state);
    std::string hidden;
    std::array<std::optional<ImRect>, 4> labels; // by axis
    for (const AxisInView& a : axes) {
        const auto i = static_cast<size_t>(a.axis);
        const std::string label = axis_label(state.formula, a.axis);
        if (a.visible() < k_vanishing_axis) {
            hidden = label;
            continue;
        }
        const auto x = static_cast<float>(a.x), y = static_cast<float>(-a.y);
        const ImVec2 tip(centre.x + arm * x, centre.y + arm * y);
        const ImVec2 size = ImGui::CalcTextSize(label.c_str());
        ImVec2 middle; // of the label: beyond the tip, or beside the ring
        if (a.length() < k_vanishing_axis) {
            middle = ImVec2(tip.x + (k_ring + k_gap) * font + 0.5f * size.x,
                            tip.y + k_ring * font + 0.5f * size.y);
        } else {
            // Nearer tips are a little larger, as in perspective.
            arrow(draw, centre, tip, k_colors[i], 1.0f - 0.3f * static_cast<float>(a.depth), unit);
            const auto length = static_cast<float>(a.length());
            middle = ImVec2(tip.x + x / length * (k_gap * font + 0.5f * size.x),
                            tip.y + y / length * (k_gap * font + 0.5f * size.y));
        }
        labels[i] = ImRect(middle.x - 0.5f * size.x, middle.y - 0.5f * size.y,
                           middle.x + 0.5f * size.x, middle.y + 0.5f * size.y);
    }
    // The rings over the lines, which start in the middle of them and would hide the cross.
    for (const AxisInView& a : axes)
        if (a.length() < k_vanishing_axis && a.visible() >= k_vanishing_axis)
            ring(draw,
                 ImVec2(centre.x + arm * static_cast<float>(a.x),
                        centre.y - arm * static_cast<float>(a.y)),
                 k_colors[static_cast<size_t>(a.axis)], a.depth > 0.0, k_ring * font, unit);
    // Labels on top of all lines. One that would cover another moves up above it; in the order
    // of the axes, not of their depths, so that they do not swap places while turning.
    for (size_t i = 0; i < 4; ++i) {
        if (!labels[i]) continue;
        for (size_t pass = 0; pass < i; ++pass)
            for (size_t k = 0; k < i; ++k)
                if (labels[k] && labels[k]->Overlaps(*labels[i]))
                    labels[i]->TranslateY(labels[k]->Min.y - labels[i]->Max.y);
        outlined_text(draw, labels[i]->Min, k_colors[i],
                      axis_label(state.formula, static_cast<int>(i)), unit);
    }

    // Two lines at fixed places; the upper one is empty while no axis is hidden.
    if (!hidden.empty())
        outlined_text(draw, ImVec2(left, floor - 2.0f * line), k_dim_text, "hidden: " + hidden,
                      unit);
    const Facing now = facing(state, faced);
    faced = now.axis;
    outlined_text(draw, ImVec2(left, floor - line), k_text, facing_text(state.formula, now), unit);
}

} // namespace mj
