#include "video/video.hpp"

#include "core/compat.hpp"


namespace mj {

#ifdef MJ_HAVE_LIBAV
Result<std::unique_ptr<VideoWriter>> open_libav_video(const VideoOptions& options); // libav.cpp
#endif

namespace {

mj::unexpected<Error> fail(std::string message) {
    return mj::unexpected(Error{std::move(message)});
}

} // namespace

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
