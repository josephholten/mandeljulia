#pragma once

// Video files from rendered frames, through FFmpeg's libraries (MJ_FFMPEG). Encoders are tried
// in order of quality: the software ones (x264, x265, SVT-AV1, ...) that the build has, then the
// operating system's own (VideoToolbox, Media Foundation, VAAPI on Linux) and the GPU vendors'
// (NVENC, AMF, QSV), which need no codec library. VAAPI's take GPU surfaces, so each frame is
// uploaded first. Without the libraries mjrender writes PNG frames instead.
// Frames are RGBA rows top to bottom (Image), converted to YUV 4:2:0 BT.709 limited range,
// which every player understands.

#include "core/image.hpp"

#include <filesystem>
#include <memory>
#include <string>

namespace mj {

enum class VideoCodec { h264, hevc, av1, vp9 };

struct VideoOptions {
    std::filesystem::path output; // container from the extension: .mp4 .mkv .webm .mov
    int width = 0, height = 0;    // even
    double fps = 30.0;
    VideoCodec codec = VideoCodec::h264;
    std::string encoder;   // an FFmpeg encoder name, e.g. libsvtav1; empty: the best available
    int quality = -1;      // CRF for encoders that have one (lower is better); -1: per encoder
    long long bitrate = 0; // bits/s for encoders without CRF; 0: 0.2 bits per pixel
};

class VideoWriter {
public:
    virtual ~VideoWriter() = default;
    virtual Result<void> write(const Image& frame) = 0;
    // Flush and close; the file is complete only after this.
    virtual Result<void> finish() = 0;
    // E.g. "libx264 (FFmpeg 8.0)".
    virtual std::string description() const = 0;
};

Result<std::unique_ptr<VideoWriter>> open_video(const VideoOptions& options);

Result<VideoCodec> parse_codec(std::string_view name);

// The CRF an encoder gets by default (visually lossless for fractal detail), -1 if it has none.
int default_crf(std::string_view encoder);
long long video_bitrate(const VideoOptions& options);

// Whether this build links FFmpeg's libraries.
bool video_libraries_linked();

} // namespace mj
