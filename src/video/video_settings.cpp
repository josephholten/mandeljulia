#include "video/video_settings.hpp"

#include "core/compat.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace mj {
namespace {

// "123" as a positive int, or 0.
int number(std::string_view s) {
    int value = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    return ec == std::errc{} && end == s.data() + s.size() && value > 0 ? value : 0;
}

int even(int n) {
    return std::max(2, n - n % 2);
}

} // namespace

std::pair<int, int> video_size(const VideoExportSettings& s, int window_width, int window_height) {
    switch (s.size) {
    case VideoSize::window:
        return {even(window_width), even(window_height)};
    case VideoSize::window2:
        return {even(2 * window_width), even(2 * window_height)};
    case VideoSize::hd720:
        return {1280, 720};
    case VideoSize::hd1080:
        return {1920, 1080};
    case VideoSize::uhd4k:
        return {3840, 2160};
    case VideoSize::custom:
        break;
    }
    return {s.width, s.height};
}

std::string video_settings_problem(const VideoExportSettings& s, int width, int height) {
    if (width < 2 || height < 2 || width > k_max_video_side || height > k_max_video_side)
        return mj::format("the size: 2 to {} pixels per side", k_max_video_side);
    if (!s.png_frames && (width % 2 || height % 2))
        return "a video needs an even width and height (YUV 4:2:0)";
    if (s.supersample < 1 || s.supersample > k_max_video_supersample)
        return mj::format("supersampling 1 to {}", k_max_video_supersample);
    if (s.shutter < 1 || s.shutter > k_max_video_shutter)
        return mj::format("motion blur: 1 to {} moments per frame", k_max_video_shutter);
    if (s.fps < 0 || s.fps > 240) return "the frame rate: 1 to 240";
    if (!s.png_frames) return container_problem(s.container, s.codec);
    return {};
}

VideoTiming video_timing(const Path& path, int fps) {
    VideoTiming t;
    t.fps = fps > 0 ? fps : path.fps;
    // As Path::frame_count.
    t.frames = static_cast<int>(std::floor((path.end() - path.start()) * t.fps + 1e-9)) + 1;
    t.seconds = t.frames / t.fps;
    return t;
}

std::string format_duration(double seconds) {
    if (seconds < 60.0) return mj::format("{:.1f} s", seconds);
    const long total = std::lround(seconds);
    const long h = total / 3600, m = total / 60 % 60, s = total % 60;
    return h > 0 ? mj::format("{}:{:02}:{:02}", h, m, s) : mj::format("{}:{:02}", m, s);
}

std::string parse_video_command(std::string_view arguments, VideoExportSettings& settings) {
    VideoExportSettings s = settings;
    size_t at = 0;
    while (at < arguments.size()) {
        const size_t end = std::min(arguments.find(' ', at), arguments.size());
        const std::string_view word = arguments.substr(at, end - at);
        at = end + 1;
        if (word.empty()) continue;
        std::string_view fps = word;
        if (fps.starts_with("fps=")) fps.remove_prefix(4);
        if (fps.ends_with("fps")) fps.remove_suffix(3);
        if (const size_t x = word.find('x'); x != std::string_view::npos &&
                                             number(word.substr(0, x)) &&
                                             number(word.substr(x + 1))) {
            s.size = VideoSize::custom;
            s.width = number(word.substr(0, x));
            s.height = number(word.substr(x + 1));
        } else if (word == "720p") {
            s.size = VideoSize::hd720;
        } else if (word == "1080p") {
            s.size = VideoSize::hd1080;
        } else if (word == "4k" || word == "4K" || word == "2160p") {
            s.size = VideoSize::uhd4k;
        } else if (word == "window") {
            s.size = VideoSize::window;
        } else if (word == "x2") {
            s.size = VideoSize::window2;
        } else if (word == "path" || word == "fps=path") {
            s.fps = 0;
        } else if (number(fps) && (fps != word || number(fps) <= 240)) {
            s.fps = number(fps);
        } else if (word.starts_with("ss") && number(word.substr(2))) {
            s.supersample = number(word.substr(2));
        } else if (word.starts_with("shutter") && number(word.substr(7))) {
            s.shutter = number(word.substr(7));
        } else if (word == "h264" || word == "hevc" || word == "h265" || word == "av1") {
            s.codec = *parse_codec(word);
            s.png_frames = false;
        } else if (word == "mp4" || word == "mkv" || word == "webm" || word == "mov") {
            s.container = mj::format(".{}", word);
            s.png_frames = false;
        } else if (word.starts_with("encoder=")) {
            s.encoder = word.substr(8) == "auto" ? std::string() : std::string(word.substr(8));
            s.png_frames = false;
        } else if (word == "frames" || word == "png") {
            s.png_frames = true;
        } else if (word == "jan") {
            s.quality = ExportQuality::jan();
        } else {
            return mj::format("export video: \"{}\"? Expected a size (1280x720, 720p, 1080p, 4k, "
                              "window, x2), a frame rate (24, 30, 60, path), ssN, shutterN, "
                              "h264, hevc, av1, mp4, mkv, webm, mov, encoder=NAME, frames, jan "
                              "or cancel",
                              word);
        }
    }
    settings = s;
    return {};
}

} // namespace mj
