#pragma once

// Small ImGui helpers shared by the overlay's tabs: combos over the state's name tables
// (core/state_fields.hpp), float sliders on doubles, text input on std::string.

#include <imgui.h>

#include <span>
#include <string>
#include <string_view>

namespace mj {

// names[i] names value i of E.
template <class E>
bool combo(const char* label, E& value, std::span<const std::string_view> names) {
    const int index = static_cast<int>(value);
    bool changed = false;
    if (ImGui::BeginCombo(label, std::string(names[static_cast<size_t>(index)]).c_str())) {
        for (size_t i = 0; i < names.size(); ++i)
            if (ImGui::Selectable(std::string(names[i]).c_str(), static_cast<int>(i) == index)) {
                value = static_cast<E>(i);
                changed = true;
            }
        ImGui::EndCombo();
    }
    return changed;
}

bool slider(const char* label, double& value, float min, float max, const char* format,
            ImGuiSliderFlags flags = 0);

// ImGui::InputText on a std::string, growing it as needed (as misc/cpp/imgui_stdlib does).
bool input_text(const char* label, std::string& text, ImGuiInputTextFlags flags = 0,
                ImGuiInputTextCallback callback = nullptr, void* user_data = nullptr);

} // namespace mj
