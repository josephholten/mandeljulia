#include "video/video.hpp"

#include "core/compat.hpp"

#include <regex>

namespace mj {

#ifdef MJ_HAVE_LIBAV
Result<std::unique_ptr<VideoWriter>> open_libav_video(const VideoOptions& options); // libav.cpp
std::vector<std::string> libav_encoders(VideoCodec codec);                          // libav.cpp
#endif

namespace {

mj::unexpected<Error> fail(std::string message) {
    return mj::unexpected(Error{std::move(message)});
}

class PngFrames final : public VideoWriter {
public:
    PngFrames(std::filesystem::path directory, int first)
        : directory_(std::move(directory)), next_(first) {}

    Result<void> write(const Image& frame) override { return write_frame(frame, {}); }
    Result<void> write_frame(const Image& frame, std::string_view state_json) override {
        if (auto written = write_png(png_frame_file(directory_, next_), frame, state_json);
            !written)
            return written;
        ++next_;
        return {};
    }
    Result<void> finish() override { return {}; }
    std::string description() const override {
        return mj::format("PNG frames in {}", directory_.string());
    }

private:
    std::filesystem::path directory_;
    int next_ = 0;
};

} // namespace

Result<std::unique_ptr<VideoWriter>> open_png_frames(const std::filesystem::path& directory,
                                                     int first_frame) {
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec) return fail(mj::format("{}: {}", directory.string(), ec.message()));
    return std::unique_ptr<VideoWriter>(std::make_unique<PngFrames>(directory, first_frame));
}

std::filesystem::path png_frame_file(const std::filesystem::path& directory, int frame) {
    return directory / mj::format("frame_{:05}.png", frame);
}

void remove_png_frames(const std::filesystem::path& directory) {
    static const std::regex frame_name(R"(frame_\d{5,}\.png)");
    std::error_code ec;
    std::vector<std::filesystem::path> frames;
    for (const auto& entry : std::filesystem::directory_iterator(directory, ec))
        if (std::regex_match(entry.path().filename().string(), frame_name))
            frames.push_back(entry.path());
    for (const auto& frame : frames) std::filesystem::remove(frame, ec);
    if (std::filesystem::is_empty(directory, ec)) std::filesystem::remove(directory, ec);
}

int default_crf(std::string_view encoder) {
    if (encoder == "libx264") return 18;
    if (encoder == "libx265") return 20;
    if (encoder == "libsvtav1" || encoder == "libvpx-vp9" || encoder == "libaom-av1") return 30;
    return -1;
}

long long video_bitrate(const VideoOptions& options) {
    if (options.bitrate > 0) return options.bitrate;
    return static_cast<long long>(0.2 * options.width * options.height * options.fps);
}

Result<VideoCodec> parse_codec(std::string_view name) {
    if (name == "h264") return VideoCodec::h264;
    if (name == "hevc" || name == "h265") return VideoCodec::hevc;
    if (name == "av1") return VideoCodec::av1;
    if (name == "vp9") return VideoCodec::vp9;
    return fail(mj::format("unknown codec \"{}\" (h264, hevc, av1, vp9)", name));
}

std::string_view codec_name(VideoCodec codec) {
    switch (codec) {
    case VideoCodec::hevc:
        return "hevc";
    case VideoCodec::av1:
        return "av1";
    case VideoCodec::vp9:
        return "vp9";
    case VideoCodec::h264:
        break;
    }
    return "h264";
}

std::string container_problem(std::string_view extension, VideoCodec codec) {
    if (extension == ".webm")
        return codec == VideoCodec::av1 || codec == VideoCodec::vp9
                   ? std::string()
                   : "WebM holds only AV1 and VP9: choose av1, or .mp4 or .mkv";
    if (extension == ".mov")
        return codec == VideoCodec::av1 ? "QuickTime (.mov) holds no AV1: choose .mp4 or .mkv"
                                        : std::string();
    if (extension == ".mp4" || extension == ".mkv") return {};
    return mj::format("unknown container \"{}\" (.mp4, .mkv, .webm, .mov)", extension);
}

std::vector<std::string> available_encoders(VideoCodec codec) {
#ifdef MJ_HAVE_LIBAV
    return libav_encoders(codec);
#else
    (void)codec;
    return {};
#endif
}

bool video_libraries_linked() {
#ifdef MJ_HAVE_LIBAV
    return true;
#else
    return false;
#endif
}

Result<std::unique_ptr<VideoWriter>> open_video(const VideoOptions& options) {
    if (options.width % 2 || options.height % 2)
        return fail(mj::format("video size {}x{}: width and height must be even (YUV 4:2:0)",
                                options.width, options.height));
#ifdef MJ_HAVE_LIBAV
    return open_libav_video(options);
#else
    return fail("this build has no video encoder (FFmpeg's libraries, MJ_FFMPEG); write PNG "
                "frames with --out-dir and encode them, e.g. ffmpeg -framerate 30 -i "
                "frame_%05d.png -pix_fmt yuv420p out.mp4");
#endif
}

} // namespace mj
