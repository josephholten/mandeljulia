#pragma once

// The overlay's "export video" section (quick tab), below "export image": the path it renders
// (the one open, or the keys K recorded next to the state file) with its duration and frame
// count, the video's size, frame rate, supersampling, motion blur, quality overrides, codec,
// container and encoder (or PNG frames), its progress and its cancel button
// (app/video_export.hpp). The export_video action shows the section, or starts the export when
// it is already in view. Natively only (MJ_VIDEO_EXPORT).

#include "core/path.hpp"
#include "core/state.hpp"
#include "video/video_settings.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace mj {

struct VideoExportInfo {
    int window_width = 0, window_height = 0; // in pixels
    const Path* path = nullptr;              // the path to export, if there is one
    std::string path_name;                   // its file
    std::string path_problem;                // why there is none
    bool busy = false, failed = false;
    double progress = 0.0; // while busy
    std::string stage;     // while busy
    int frame = 0, frames = 0;
    double seconds_left = -1.0;
    std::string encoder; // once open
    std::string status;  // the last result or error
};

struct VideoExportRequest {
    std::optional<VideoExportSettings> start;
    bool cancel = false;
};

// `state`: the view, whose quality the overrides replace when there is no path.
void section_export_video(const ViewState& state, const VideoExportInfo& info,
                          VideoExportRequest& request);
// The export_video action: on the next frame the section opens, or, if it was shown in the
// last frame, the export starts. Whether the quick tab must be selected for that.
void export_video_key();
bool export_video_wants_tab();

// The console's `export video ...` (video/video_settings.hpp, parse_video_command), starting
// from the section's settings, or `export video cancel`. Returns an error, or empty.
std::string export_video_command(std::string_view arguments, VideoExportRequest& request);

} // namespace mj
