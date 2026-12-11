#include "app/export_overlay.hpp"

#include "app/widgets.hpp"
#include "core/compat.hpp"
#include "gpu/bloom.hpp"
#include "gpu/tiled.hpp"

#include <imgui.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <utility>

namespace mj {
namespace {

const ImVec4 k_red{1.0f, 0.45f, 0.4f, 1.0f};
const ImVec4 k_yellow{1.0f, 0.85f, 0.35f, 1.0f};
const ImVec4 k_dim{0.6f, 0.6f, 0.6f, 1.0f};

void colored(const ImVec4& color, const std::string& s) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextWrapped("%s", s.c_str());
    ImGui::PopStyleColor();
}

// What the section remembers between frames.
struct Dialog {
    ImageExportOptions options; // its width and height: the size in pixels
#ifdef __EMSCRIPTEN__
    bool relative = true; // the size as a scale of the window
#else
    bool relative = false;
#endif
    float scale = 2.0f; // Jan's SCREENSHOT_RELATIVE_SCALE
    // The quality overrides: whether each is on, and its value.
    bool iterations = false, max_steps = false, step = false, shadow_steps = false;
    ExportQuality values = ExportQuality::jan();
    bool key = false;     // export_image_key() was pressed
    int shown_frame = -2; // the last frame the section was open
};

Dialog& dialog() {
    static Dialog instance;
    return instance;
}

// A checkbox turning an override on, then its value: the view's own, greyed, while off.
template <class T, class Edit>
void override_field(const char* label, bool& on, T& value, T view_value, Edit edit) {
    if (ImGui::Checkbox(label, &on) && on) value = view_value;
    ImGui::SameLine(130.0f);
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::BeginDisabled(!on);
    T shown = on ? value : view_value;
    if (edit(mj::format("##{}", label).c_str(), shown) && on) value = shown;
    ImGui::EndDisabled();
}

// "123" as a positive int, or 0.
int number(std::string_view s) {
    int value = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    return ec == std::errc{} && end == s.data() + s.size() && value > 0 ? value : 0;
}

} // namespace

std::string export_image_command(std::string_view arguments, ImageExportRequest& request) {
    if (arguments == "cancel") {
        request.cancel = true;
        return {};
    }
    ImageExportOptions o = dialog().options;
    size_t at = 0;
    while (at < arguments.size()) {
        const size_t end = std::min(arguments.find(' ', at), arguments.size());
        const std::string_view word = arguments.substr(at, end - at);
        at = end + 1;
        if (word.empty()) continue;
        if (const size_t x = word.find('x'); x != std::string_view::npos &&
                                             number(word.substr(0, x)) &&
                                             number(word.substr(x + 1))) {
            o.width = number(word.substr(0, x));
            o.height = number(word.substr(x + 1));
        } else if (word.starts_with("ss") && number(word.substr(2))) {
            o.supersample = number(word.substr(2));
        } else if (word == "fit" || word == "fill") {
            o.framing = word == "fit" ? Framing::fit : Framing::fill;
        } else if (word == "jan") {
            o.quality = ExportQuality::jan();
        } else {
            return "export: expected a size such as 1600x1200, ss1 to ss4, fit, fill, jan, or "
                   "cancel";
        }
    }
    if (std::string limits = export_limits(o); !limits.empty()) return "export: " + limits;
    request.start = o;
    return {};
}

void export_image_key() {
    dialog().key = true;
}

bool export_image_wants_tab() {
    return dialog().key;
}

void section_export_image(const ViewState& state, const ImageExportInfo& info,
                          ImageExportRequest& request) {
    Dialog& d = dialog();
    const int frame = ImGui::GetFrameCount();
    bool start = false, scroll = false;
    if (std::exchange(d.key, false)) {
        if (d.shown_frame == frame - 1) {
            start = true;
        } else {
            ImGui::SetNextItemOpen(true);
            scroll = true;
        }
    }
    if (!ImGui::CollapsingHeader("export image")) return;
    if (scroll) ImGui::SetScrollHereY(0.0f);
    d.shown_frame = frame;
    ImageExportOptions& o = d.options;
    const int window_w = std::max(info.window_width, 1), window_h = std::max(info.window_height, 1);

    // Size: pixels or a scale of the window, and presets.
    ImGui::Checkbox("scale of the window", &d.relative);
    ImGui::PushItemWidth(-110.0f);
    if (d.relative) {
        ImGui::SliderFloat("scale", &d.scale, 0.25f, 16.0f, "%.2fx",
                           ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        std::tie(o.width, o.height) = scaled_size(window_w, window_h, d.scale);
    } else {
        int size[2] = {o.width, o.height};
        if (ImGui::InputInt2("size (px)", size)) {
            o.width = std::clamp(size[0], 1, k_max_export_side);
            o.height = std::clamp(size[1], 1, k_max_export_side);
        }
    }
    const auto preset = [&](const char* label, float scale, int w, int h) {
        if (!ImGui::SmallButton(label)) return;
        d.relative = scale > 0.0f;
        if (d.relative)
            d.scale = scale;
        else
            std::tie(o.width, o.height) = std::pair{w, h};
    };
    preset("window", 1.0f, 0, 0);
    ImGui::SameLine();
    preset("x2", 2.0f, 0, 0);
    ImGui::SameLine();
    preset("x4", 4.0f, 0, 0);
    ImGui::SameLine();
    preset("4K", 0.0f, 3840, 2160);
    ImGui::SameLine();
    preset("8000x6000", 0.0f, 8000, 6000);
    if (d.relative) std::tie(o.width, o.height) = scaled_size(window_w, window_h, d.scale);

    const std::string samples = mj::format("{0}x{0}", o.supersample);
    ImGui::SliderInt("supersampling", &o.supersample, 1, k_max_export_supersample, samples.c_str(),
                     ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("samples per pixel along each side, averaged in linear light");
    // Framing, where the shapes differ by more than rounding.
    const double aspect = static_cast<double>(o.width) / o.height;
    const double window_aspect = static_cast<double>(window_w) / window_h;
    if (std::abs(aspect / window_aspect - 1.0) > 2.0 / std::min(o.height, window_h)) {
        constexpr std::string_view framings[] = {"fit (no cropping)", "fill (crop)"};
        combo("framing", o.framing, framings);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("fit: all of the view, and more of the scene beside or above it "
                              "(Jan's screenshot)\nfill: the middle of the view, cropped");
    }
    ImGui::PopItemWidth();

    // Quality for the export only (Jan's SCREENSHOT_*).
    if (ImGui::TreeNode("quality")) {
        const auto int_field = [](const char* id, int& value) {
            return ImGui::InputInt(id, &value, 0, 0);
        };
        override_field("iterations", d.iterations, *d.values.iterations, state.max_iterations,
                       int_field);
        if (state.slice_dim == 3) {
            const Raymarch& r = state.raymarch;
            override_field("max steps", d.max_steps, *d.values.max_steps, r.max_steps, int_field);
            override_field("step", d.step, *d.values.step, r.step,
                           [](const char* id, double& value) {
                               return ImGui::InputDouble(id, &value, 0.0, 0.0, "%.6g");
                           });
            override_field("shadow steps", d.shadow_steps, *d.values.shadow_steps, r.shadow_steps,
                           int_field);
        }
        if (ImGui::SmallButton("Jan's screenshot quality")) {
            d.values = ExportQuality::jan();
            d.iterations = d.max_steps = d.step = d.shadow_steps = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("5000 iterations, 5000 steps, step 0.0005, 1000 shadow steps");
        ImGui::SameLine();
        if (ImGui::SmallButton("the view's"))
            d.iterations = d.max_steps = d.step = d.shadow_steps = false;
        ImGui::TreePop();
    }
    o.quality = {};
    if (d.iterations) o.quality.iterations = d.values.iterations;
    if (state.slice_dim == 3) {
        if (d.max_steps) o.quality.max_steps = d.values.max_steps;
        if (d.step) o.quality.step = d.values.step;
        if (d.shadow_steps) o.quality.shadow_steps = d.values.shadow_steps;
    }

    const double drawn = static_cast<double>(o.width) * o.height * o.supersample * o.supersample;
    colored(k_dim,
            mj::format("{}x{}: {:.1f} megapixels, {:.0f} drawn with supersampling", o.width,
                       o.height, o.width * static_cast<double>(o.height) / 1e6, drawn / 1e6));
    if (uses_bloom(state) && drawn > k_max_bloom_pixels)
        colored(k_yellow, mj::format("bloom is left out: it needs the whole image on the GPU, "
                                     "at most {:.0f} megapixels drawn",
                                     k_max_bloom_pixels / 1e6));
    const std::string limits = export_limits(o);
    if (!limits.empty()) colored(k_red, limits);

    if (info.busy) {
        if (ImGui::Button("cancel")) request.cancel = true;
        ImGui::SameLine();
        const std::string label = mj::format("{} {:.0f}%", info.stage, 100.0 * info.progress);
        ImGui::ProgressBar(static_cast<float>(info.progress), ImVec2(-FLT_MIN, 0.0f),
                           label.c_str());
    } else {
        ImGui::BeginDisabled(!limits.empty());
#ifdef __EMSCRIPTEN__
        const char* label = "export and download PNG";
#else
        const char* label = "export PNG";
#endif
        if ((ImGui::Button(label) || start) && limits.empty()) request.start = o;
        ImGui::EndDisabled();
    }
    if (!info.busy && !info.status.empty()) colored(info.failed ? k_red : k_dim, info.status);
}

} // namespace mj
