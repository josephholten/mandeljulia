#include "app/function_overlay.hpp"

#include "app/widgets.hpp"
#include "core/state_fields.hpp"

#include <imgui.h>

#include <array>

namespace mj {

bool edit_function(ViewState& state) {
    ComplexFunction& f = state.function;
    bool edited = input_text("z(u)", f.z);
    edited |= input_text("w(u)", f.w);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("u, x = Re u, y = Im u, i, pi, e; + - * / ^, 2u, u(u+1);\n"
                          "exp log sqrt sin cos tan sinh cosh tanh conj abs arg re im gamma");
    edited |= combo("target", f.target, k_function_target_names);
    // Re u from, to; Im u from, to. Applied only while both ranges are non-empty.
    std::array<float, 4> domain{static_cast<float>(f.domain[0]), static_cast<float>(f.domain[1]),
                                static_cast<float>(f.domain[2]), static_cast<float>(f.domain[3])};
    if (ImGui::DragFloat4("domain", domain.data(), 0.01f, 0.0f, 0.0f, "%.3g") &&
        domain[0] < domain[1] && domain[2] < domain[3]) {
        for (size_t i = 0; i < 4; ++i) f.domain[i] = domain[i];
        edited = true;
    }
    if (state.slice_dim == 3) {
        edited |= ImGui::SliderInt("resolution", &f.resolution, 16, 2048, "%d",
                                   ImGuiSliderFlags_Logarithmic);
        edited |= slider("clip", f.clip, 0.0f, 100.0f, f.clip > 0.0 ? "%.3g" : "off",
                         ImGuiSliderFlags_Logarithmic);
        edited |= combo("colour", f.color, k_function_color_names);
    }
    edited |= ImGui::Checkbox("modulus bands", &f.modulus_bands);
    ImGui::SameLine();
    ImGui::PushItemWidth(80.0f);
    edited |= ImGui::SliderInt("phase bands", &f.phase_bands, 0, 36);
    ImGui::PopItemWidth();
    if (state.slice_dim == 3) {
        edited |= combo("band", f.band, k_slice_band_names);
        if (f.band != SliceBand::off) {
            float center = static_cast<float>(f.band_center);
            if (ImGui::DragFloat("band centre", &center,
                                 0.002f * static_cast<float>(state.frame.scale), 0.0f, 0.0f,
                                 "%.4g")) {
                f.band_center = center;
                edited = true;
            }
            edited |= slider("band width", f.band_width, 1e-3f, 10.0f, "%.3g",
                             ImGuiSliderFlags_Logarithmic);
        }
    }
    edited |= slider("exposure EV", state.camera.exposure, -3.0f, 3.0f, "%.2f");
    return edited;
}

} // namespace mj
