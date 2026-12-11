#pragma once

// What the viewer's video export makes of a path (app/video_overlay.hpp is its dialog; mjrender
// --path is the command line's equivalent): the size, frame rate, supersampling, motion blur,
// quality overrides, codec, encoder and container, or PNG frames instead. Also the frame count
// and duration of a path at a frame rate, and the console's `export video ...`.

#include "core/export_settings.hpp"
#include "core/path.hpp"
#include "video/video.hpp"

#include <string>
#include <string_view>
#include <utility>

namespace mj {

inline constexpr int k_max_video_side = 8192;
inline constexpr int k_max_video_supersample = 4;
inline constexpr int k_max_video_shutter = 16;

enum class VideoSize { window, window2, hd720, hd1080, uhd4k, custom };

struct VideoExportSettings {
    VideoSize size = VideoSize::window; // what the window shows
    int width = 1280, height = 720;     // VideoSize::custom
    int fps = 0;                        // 0: the path's
    int supersample = 2;                // per axis, as mjrender's --ss
    int shutter = 1;                    // moments per frame (motion blur), as mjrender's --shutter
    VideoCodec codec = VideoCodec::h264;
    std::string encoder;            // an FFmpeg encoder; empty: the best that opens
    std::string container = ".mp4"; // .mp4 .mkv .webm .mov
    bool png_frames = false;        // numbered PNG frames into a folder instead (no FFmpeg)
    ExportQuality quality;          // none set: the path's own

    bool operator==(const VideoExportSettings&) const = default;
};

// The video's size: the window's (times two), rounded down to even numbers (YUV 4:2:0), the
// preset's, or the custom one.
std::pair<int, int> video_size(const VideoExportSettings& settings, int window_width,
                               int window_height);
// Why a video of these settings at width x height cannot be made, or empty.
std::string video_settings_problem(const VideoExportSettings& settings, int width, int height);

// A path's frames at a frame rate: at start + k / fps up to its end (Path::frame_count), and
// how long they play.
struct VideoTiming {
    double fps = 30.0;
    int frames = 1;
    double seconds = 0.0; // frames / fps
};
VideoTiming video_timing(const Path& path, int fps = 0); // 0: the path's own

// "12.3 s", "2:05", "1:02:03".
std::string format_duration(double seconds);

// The console's `export video ARGUMENTS`, applied to `settings`: words in any order,
//   WxH | 720p | 1080p | 4k | window | x2    size
//   24 | 30 | 60 (or 24fps ...), fps=N        frame rate; path: the path's own
//   ssN, shutterN                             supersampling, motion blur
//   h264 | hevc | av1                         codec
//   mp4 | mkv | webm | mov                    container
//   encoder=NAME, encoder=auto                FFmpeg encoder
//   frames                                    PNG frames instead of a video
//   jan                                       Jan's screenshot quality
// Returns an error, or empty.
std::string parse_video_command(std::string_view arguments, VideoExportSettings& settings);

} // namespace mj
