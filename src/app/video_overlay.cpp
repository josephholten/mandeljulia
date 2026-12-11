#include "app/video_overlay.hpp"

#include "app/export_overlay.hpp"
#include "app/widgets.hpp"
#include "core/compat.hpp"
#include "gpu/bloom.hpp"
#include "gpu/tiled.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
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
    VideoExportSettings settings;
    QualityOverrides quality;
    bool key = false;     // export_video_key() was pressed
    int shown_frame = -2; // the last frame the section was open
};

Dialog& dialog() {
    static Dialog instance;
    return instance;
}

constexpr std::array<std::string_view, 3> k_codecs = {"h264", "hevc", "av1"};
constexpr std::array<std::string_view, 4> k_containers = {".mp4", ".mkv", ".webm", ".mov"};

// "auto (libx264, h264_vaapi, ...)", per codec, asked of FFmpeg once.
const std::string& auto_encoders(VideoCodec codec) {
    static std::array<std::optional<std::string>, 4> cache;
    auto& entry = cache[static_cast<size_t>(codec)];
    if (!entry) {
        std::string names;
        for (const std::string& name : available_encoders(codec))
            names += (names.empty() ? "" : ", ") + name;
        entry = names.empty() ? "this FFmpeg has no encoder for it" : "tries " + names;
    }
    return *entry;
}

} // namespace

std::string export_video_command(std::string_view arguments, VideoExportRequest& request) {
    if (arguments == "cancel") {
        request.cancel = true;
        return {};
    }
    VideoExportSettings s = dialog().settings;
    if (std::string error = parse_video_command(arguments, s); !error.empty()) return error;
    if (s.size != VideoSize::window && s.size != VideoSize::window2) {
        const auto [w, h] = video_size(s, 0, 0);
        if (std::string problem = video_settings_problem(s, w, h); !problem.empty())
            return "export video: " + problem;
    }
    request.start = s;
    return {};
}

void export_video_key() {
    dialog().key = true;
}

bool export_video_wants_tab() {
    return dialog().key;
}

void section_export_video(const ViewState& view, const VideoExportInfo& info,
                          VideoExportRequest& request) {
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
    if (!ImGui::CollapsingHeader("export video")) return;
    if (scroll) ImGui::SetScrollHereY(0.0f);
    d.shown_frame = frame;
    ImGui::PushID("video"); // the quality overrides' names are the image export's too
    VideoExportSettings& s = d.settings;
    const ViewState& state = info.path ? info.path->keys.front().state : view;

    // The path.
    if (info.path) {
        const VideoTiming at_path = video_timing(*info.path);
        colored(k_dim,
                mj::format("path {}: {} ({:g} fps)", info.path_name,
                           format_duration(info.path->end() - info.path->start()), at_path.fps));
    } else {
        colored(k_yellow, info.path_problem);
    }

    ImGui::PushItemWidth(-110.0f);
    // Size.
    const int window_w = std::max(info.window_width, 2), window_h = std::max(info.window_height, 2);
    VideoExportSettings window_size;
    window_size.size = VideoSize::window;
    const auto [w1, h1] = video_size(window_size, window_w, window_h);
    window_size.size = VideoSize::window2;
    const auto [w2, h2] = video_size(window_size, window_w, window_h);
    const std::string sizes[] = {mj::format("window ({}x{})", w1, h1),
                                 mj::format("window x2 ({}x{})", w2, h2),
                                 "720p (1280x720)",
                                 "1080p (1920x1080)",
                                 "4K (3840x2160)",
                                 "custom"};
    const std::string_view size_names[] = {sizes[0], sizes[1], sizes[2],
                                           sizes[3], sizes[4], sizes[5]};
    combo("size", s.size, size_names);
    if (s.size == VideoSize::custom) {
        int size[2] = {s.width, s.height};
        if (ImGui::InputInt2("pixels", size)) {
            s.width = std::clamp(size[0], 2, k_max_video_side);
            s.height = std::clamp(size[1], 2, k_max_video_side);
        }
    }
    const auto [width, height] = video_size(s, window_w, window_h);

    // Frame rate: the path's or 24, 30, 60.
    const std::string path_fps =
        info.path ? mj::format("the path's ({:g})", info.path->fps) : std::string("the path's");
    const std::string fps_label = s.fps > 0 ? std::to_string(s.fps) : path_fps;
    if (ImGui::BeginCombo("fps", fps_label.c_str())) {
        if (ImGui::Selectable(path_fps.c_str(), s.fps == 0)) s.fps = 0;
        for (const int fps : {24, 30, 60})
            if (ImGui::Selectable(std::to_string(fps).c_str(), s.fps == fps)) s.fps = fps;
        ImGui::EndCombo();
    }

    const std::string samples = mj::format("{0}x{0}", s.supersample);
    ImGui::SliderInt("supersampling", &s.supersample, 1, k_max_video_supersample, samples.c_str(),
                     ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("samples per pixel along each side, averaged in linear light");
    const std::string blur = s.shutter > 1 ? mj::format("{} moments", s.shutter) : "off";
    ImGui::SliderInt("motion blur", &s.shutter, 1, k_max_video_shutter, blur.c_str(),
                     ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("each frame the mean of this many moments of its interval, in linear "
                          "light (mjrender's --shutter); as many times slower");

    // What to write.
    const bool ffmpeg = video_libraries_linked();
    if (!ffmpeg) {
        s.png_frames = true;
        colored(k_dim, "this build has no FFmpeg: numbered PNG frames into a folder, e.g. for "
                       "ffmpeg -framerate 30 -i frame_%05d.png -pix_fmt yuv420p out.mp4");
    } else {
        int output = s.png_frames ? 1 : 0;
        ImGui::RadioButton("video", &output, 0);
        ImGui::SameLine();
        ImGui::RadioButton("PNG frames", &output, 1);
        s.png_frames = output == 1;
    }
    if (!s.png_frames) {
        int codec = std::clamp(static_cast<int>(s.codec), 0, 2);
        VideoCodec shown = static_cast<VideoCodec>(codec);
        combo("codec", shown, k_codecs);
        s.codec = shown;
        int container =
            static_cast<int>(std::ranges::find(k_containers, s.container) - k_containers.begin());
        if (container >= static_cast<int>(k_containers.size())) container = 0;
        combo("container", container, k_containers);
        s.container = std::string(k_containers[static_cast<size_t>(container)]);
        if (ImGui::TreeNode("encoder")) {
            ImGui::SetNextItemWidth(-110.0f);
            input_text("name", s.encoder);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("an FFmpeg encoder, e.g. libsvtav1, h264_vaapi, hevc_nvenc; "
                                  "empty: the first that opens");
            if (s.encoder.empty()) colored(k_dim, "auto: " + auto_encoders(s.codec));
            ImGui::TreePop();
        }
    }
    ImGui::PopItemWidth();

    s.quality = edit_quality(state, d.quality);

    // What it makes.
    if (info.path) {
        const VideoTiming timing = video_timing(*info.path, s.fps);
        colored(k_dim, mj::format("{}x{}, {} frames: {} at {:g} fps", width, height, timing.frames,
                                  format_duration(timing.seconds), timing.fps));
    }
    const double drawn = static_cast<double>(width) * height * s.supersample * s.supersample;
    if (uses_bloom(state) && drawn > k_max_bloom_pixels)
        colored(k_yellow, "bloom is left out at this size");
    std::string problem = video_settings_problem(s, width, height);
    if (problem.empty() && !info.path) problem = "no path to export";
    if (!problem.empty() && info.path) colored(k_red, problem);

    if (info.busy) {
        if (ImGui::Button("cancel")) request.cancel = true;
        ImGui::SameLine();
        const std::string left =
            info.seconds_left >= 0.0 ? ", " + format_duration(info.seconds_left) + " left" : "";
        const std::string label =
            info.stage == "drawing"
                ? mj::format("frame {}/{}{}", std::min(info.frame + 1, info.frames), info.frames,
                             left)
                : mj::format("{} ({}/{})", info.stage, info.frame, info.frames);
        ImGui::ProgressBar(static_cast<float>(info.progress), ImVec2(-FLT_MIN, 0.0f),
                           label.c_str());
        if (!info.encoder.empty()) colored(k_dim, info.encoder);
    } else {
        ImGui::BeginDisabled(!problem.empty());
        const char* label = s.png_frames ? "export PNG frames" : "export video";
        if ((ImGui::Button(label) || start) && problem.empty()) request.start = s;
        ImGui::EndDisabled();
    }
    if (!info.busy && !info.status.empty()) colored(info.failed ? k_red : k_dim, info.status);
    ImGui::PopID();
}

} // namespace mj
