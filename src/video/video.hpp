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
#include <string_view>
#include <vector>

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
    // With the frame's state, for writers that keep it (PNG frames); the others drop it.
    virtual Result<void> write_frame(const Image& frame, std::string_view state_json) {
        (void)state_json;
        return write(frame);
    }
    // Flush and close; the file is complete only after this.
    virtual Result<void> finish() = 0;
    // E.g. "libx264 (FFmpeg 8.0)".
    virtual std::string description() const = 0;
};

Result<std::unique_ptr<VideoWriter>> open_video(const VideoOptions& options);

// Numbered PNG frames instead of a video (builds without FFmpeg): `directory`/frame_00000.png,
// counting from `first_frame`, each carrying the state it is given (write_frame). The directory
// is created. remove_png_frames deletes such frames and then the directory, if it is empty.
Result<std::unique_ptr<VideoWriter>> open_png_frames(const std::filesystem::path& directory,
                                                     int first_frame = 0);
std::filesystem::path png_frame_file(const std::filesystem::path& directory, int frame);
void remove_png_frames(const std::filesystem::path& directory);

Result<VideoCodec> parse_codec(std::string_view name);
std::string_view codec_name(VideoCodec codec);
// Why a container (by extension: ".mp4", ".mkv", ".webm", ".mov") cannot hold the codec, or
// empty: WebM holds only AV1 and VP9, QuickTime no AV1.
std::string container_problem(std::string_view extension, VideoCodec codec);
// The encoders open_video tries for `codec` that this build's FFmpeg has, best first (empty
// without FFmpeg). Whether one of them opens shows only when it is tried.
std::vector<std::string> available_encoders(VideoCodec codec);

// The CRF an encoder gets by default (visually lossless for fractal detail), -1 if it has none.
int default_crf(std::string_view encoder);
long long video_bitrate(const VideoOptions& options);

// Whether this build links FFmpeg's libraries.
bool video_libraries_linked();

} // namespace mj
