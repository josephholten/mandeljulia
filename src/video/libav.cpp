// The video writer on FFmpeg's libraries (built only with MJ_FFMPEG).
#include "core/compat.hpp"
#include "video/video.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#include <cstdlib>
#include <span>
#include <vector>

namespace mj {

Result<std::unique_ptr<VideoWriter>> open_libav_video(const VideoOptions& options);
std::vector<std::string> libav_encoders(VideoCodec codec);

namespace {

mj::unexpected<Error> fail(std::string message) {
    return mj::unexpected(Error{std::move(message)});
}

std::string av_error(int code) {
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, text, sizeof text);
    return text;
}

// Best first. Software encoders give the best quality per bit; the operating system's and the
// GPU vendors' encoders follow, because the static releases have no H.264 or HEVC library.
// Each platform has one of VideoToolbox, Media Foundation and VAAPI (Linux, Intel and AMD);
// VAAPI comes before NVENC, which a machine with an NVIDIA GPU next to them still reaches.
// Vulkan encoders are missing: their frames would need uploading like VAAPI's.
std::span<const char* const> candidates(VideoCodec codec) {
    static constexpr const char* h264[] = {"libx264",  "libopenh264", "h264_videotoolbox",
                                           "h264_mf",  "h264_vaapi",  "h264_nvenc",
                                           "h264_amf", "h264_qsv"};
    static constexpr const char* hevc[] = {"libx265",    "hevc_videotoolbox", "hevc_mf",
                                           "hevc_vaapi", "hevc_nvenc",        "hevc_amf",
                                           "hevc_qsv"};
    static constexpr const char* av1[] = {"libsvtav1", "libaom-av1", "av1_vaapi", "av1_nvenc",
                                          "av1_amf",   "av1_qsv",    "av1_mf"};
    static constexpr const char* vp9[] = {"libvpx-vp9", "vp9_vaapi", "vp9_qsv"};
    switch (codec) {
    case VideoCodec::hevc:
        return hevc;
    case VideoCodec::av1:
        return av1;
    case VideoCodec::vp9:
        return vp9;
    case VideoCodec::h264:
        break;
    }
    return h264;
}

// yuv420p if the encoder takes it, else nv12 (hardware encoders), else nothing (encoders that
// take only GPU surfaces, see gpu_frames).
AVPixelFormat pixel_format(const AVCodecContext* context, const AVCodec* codec) {
    const AVPixelFormat* formats = nullptr;
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const void* configs = nullptr;
    int count = 0;
    if (avcodec_get_supported_config(context, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &configs,
                                     &count) < 0)
        return AV_PIX_FMT_NONE;
    formats = static_cast<const AVPixelFormat*>(configs);
#else
    (void)context;
    formats = codec->pix_fmts;
#endif
    if (!formats) return AV_PIX_FMT_YUV420P; // anything goes
    AVPixelFormat chosen = AV_PIX_FMT_NONE;
    for (const AVPixelFormat* f = formats; *f != AV_PIX_FMT_NONE; ++f) {
        if (*f == AV_PIX_FMT_YUV420P) return *f;
        if (*f == AV_PIX_FMT_NV12) chosen = *f;
    }
    return chosen;
}

class LibavWriter final : public VideoWriter {
public:
    ~LibavWriter() override {
        sws_freeContext(scaler_);
        av_frame_free(&frame_);
        av_frame_free(&gpu_frame_);
        av_packet_free(&packet_);
        avcodec_free_context(&encoder_);
        if (format_) {
            if (format_->pb && !(format_->oformat->flags & AVFMT_NOFILE)) avio_closep(&format_->pb);
            avformat_free_context(format_);
        }
    }

    Result<void> open(const VideoOptions& o) {
        width_ = o.width;
        height_ = o.height;
        const std::string file = o.output.string();
        int error = avformat_alloc_output_context2(&format_, nullptr, nullptr, file.c_str());
        if (error < 0 || !format_)
            return fail(mj::format("{}: no container for this extension (.mp4, .mkv, .webm, "
                                   ".mov)",
                                   file));
        if (auto opened = open_encoder(o); !opened) return opened;

        AVStream* stream = avformat_new_stream(format_, nullptr);
        if (!stream) return fail("cannot add a video stream");
        stream->time_base = encoder_->time_base;
        stream->avg_frame_rate = encoder_->framerate;
        if ((error = avcodec_parameters_from_context(stream->codecpar, encoder_)) < 0)
            return fail("stream parameters: " + av_error(error));
        stream_ = stream;

        if (!(format_->oformat->flags & AVFMT_NOFILE) &&
            (error = avio_open(&format_->pb, file.c_str(), AVIO_FLAG_WRITE)) < 0)
            return fail(mj::format("{}: {}", file, av_error(error)));
        AVDictionary* muxer_options = nullptr;
        const std::string extension = o.output.extension().string();
        if (extension == ".mp4" || extension == ".mov")
            av_dict_set(&muxer_options, "movflags", "+faststart", 0);
        error = avformat_write_header(format_, &muxer_options);
        av_dict_free(&muxer_options);
        if (error < 0) return fail(mj::format("{}: {}", file, av_error(error)));

        frame_ = av_frame_alloc();
        packet_ = av_packet_alloc();
        if (!frame_ || !packet_) return fail("out of memory");
        // Converted in memory; for GPU surfaces in their format (nv12), then uploaded.
        AVPixelFormat format = encoder_->pix_fmt;
        if (encoder_->hw_frames_ctx) {
            format = reinterpret_cast<AVHWFramesContext*>(encoder_->hw_frames_ctx->data)->sw_format;
            if (!(gpu_frame_ = av_frame_alloc())) return fail("out of memory");
        }
        frame_->format = format;
        frame_->width = width_;
        frame_->height = height_;
        if ((error = av_frame_get_buffer(frame_, 0)) < 0)
            return fail("frame buffer: " + av_error(error));
        // RGBA (full range, sRGB) to BT.709 limited-range YUV.
        scaler_ = sws_getContext(width_, height_, AV_PIX_FMT_RGBA, width_, height_, format,
                                 SWS_BICUBIC, nullptr, nullptr, nullptr);
        if (!scaler_) return fail("no RGBA to YUV conversion");
        const int* bt709 = sws_getCoefficients(SWS_CS_ITU709);
        sws_setColorspaceDetails(scaler_, bt709, 1, bt709, 0, 0, 1 << 16, 1 << 16);
        return {};
    }

    Result<void> write(const Image& image) override {
        if (image.width != width_ || image.height != height_)
            return fail(mj::format("frame is {}x{}, the video {}x{}", image.width, image.height,
                                   width_, height_));
        int error = av_frame_make_writable(frame_);
        if (error < 0) return fail("frame: " + av_error(error));
        const uint8_t* source[1] = {image.rgba.data()};
        const int stride[1] = {4 * width_};
        sws_scale(scaler_, source, stride, 0, height_, frame_->data, frame_->linesize);
        frame_->pts = next_pts_++;
        if (!gpu_frame_) return encode(frame_);
        // A surface from the encoder's pool (the encoder keeps its own reference to the last).
        av_frame_unref(gpu_frame_);
        if ((error = av_hwframe_get_buffer(encoder_->hw_frames_ctx, gpu_frame_, 0)) < 0 ||
            (error = av_hwframe_transfer_data(gpu_frame_, frame_, 0)) < 0 ||
            (error = av_frame_copy_props(gpu_frame_, frame_)) < 0)
            return fail("uploading a frame: " + av_error(error));
        return encode(gpu_frame_);
    }

    Result<void> finish() override {
        if (auto flushed = encode(nullptr); !flushed) return flushed;
        const int error = av_write_trailer(format_);
        if (error < 0) return fail("finishing the file: " + av_error(error));
        return {};
    }

    std::string description() const override {
        return mj::format("{} (FFmpeg {})", encoder_->codec->name, av_version_info());
    }

private:
    Result<void> open_encoder(const VideoOptions& o) {
        std::vector<const char*> names;
        if (!o.encoder.empty())
            names.push_back(o.encoder.c_str());
        else
            for (const char* name : candidates(o.codec)) names.push_back(name);

        std::string tried;
#ifdef _WIN32
        if (!std::getenv("SVT_LOG")) _putenv_s("SVT_LOG", "1");
#else
        setenv("SVT_LOG", "1", 0); // SVT-AV1 logs on its own: errors only, unless asked
#endif
        // Probing is noisy; afterwards only errors (no encoder statistics).
        av_log_set_level(o.encoder.empty() ? AV_LOG_QUIET : AV_LOG_ERROR);
        for (const char* name : names) {
            const AVCodec* codec = avcodec_find_encoder_by_name(name);
            if (!codec) continue;
            tried += tried.empty() ? name : std::string(", ") + name;
            AVCodecContext* context = avcodec_alloc_context3(codec);
            if (!context) break;
            AVPixelFormat format = pixel_format(context, codec);
            if (format == AV_PIX_FMT_NONE) {
                AVBufferRef* frames = gpu_frames(codec);
                if (!frames) {
                    avcodec_free_context(&context);
                    continue;
                }
                context->hw_frames_ctx = frames;
                format = reinterpret_cast<AVHWFramesContext*>(frames->data)->format;
            }
            configure(context, format, o, name);
            AVDictionary* encoder_options = nullptr;
            const int crf = o.quality >= 0 ? o.quality : default_crf(name);
            if (crf >= 0) av_dict_set_int(&encoder_options, "crf", crf, 0);
            const int error = avcodec_open2(context, codec, &encoder_options);
            av_dict_free(&encoder_options);
            if (error >= 0) {
                encoder_ = context;
                break;
            }
            avcodec_free_context(&context);
        }
        av_log_set_level(AV_LOG_ERROR);
        if (encoder_) return {};
        if (tried.empty())
            return fail(o.encoder.empty()
                            ? "this FFmpeg has no encoder for the codec; try --codec av1 or vp9"
                            : mj::format("this FFmpeg has no encoder \"{}\"", o.encoder));
        // E.g. H.264 on a machine without a GPU encoder, in a build without libx264.
        const bool software_av1 = o.encoder.empty() && o.codec != VideoCodec::av1 &&
                                  avcodec_find_encoder_by_name("libsvtav1");
        return fail(
            mj::format("no encoder would open (tried {}){}", tried,
                       software_av1 ? "; --codec av1 encodes in software (libsvtav1)" : ""));
    }

    // Encoders that take only GPU surfaces (VAAPI) get a pool of nv12 surfaces on the default
    // device, the first render node that works, or on $MJ_VAAPI_DEVICE (e.g.
    // /dev/dri/renderD129). Null if the encoder takes no such surfaces or there is no device.
    AVBufferRef* gpu_frames(const AVCodec* codec) const {
        for (int i = 0; const AVCodecHWConfig* config = avcodec_get_hw_config(codec, i); ++i) {
            if (!(config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_FRAMES_CTX) ||
                config->device_type != AV_HWDEVICE_TYPE_VAAPI)
                continue;
            AVBufferRef* device = nullptr;
            if (av_hwdevice_ctx_create(&device, config->device_type, std::getenv("MJ_VAAPI_DEVICE"),
                                       nullptr, 0) < 0)
                return nullptr;
            AVBufferRef* frames = av_hwframe_ctx_alloc(device);
            av_buffer_unref(&device); // the pool holds its own reference
            if (!frames) return nullptr;
            auto* pool = reinterpret_cast<AVHWFramesContext*>(frames->data);
            pool->format = config->pix_fmt;
            pool->sw_format = AV_PIX_FMT_NV12;
            pool->width = width_;
            pool->height = height_;
            if (av_hwframe_ctx_init(frames) < 0) av_buffer_unref(&frames);
            return frames;
        }
        return nullptr;
    }

    void configure(AVCodecContext* c, AVPixelFormat format, const VideoOptions& o,
                   std::string_view name) const {
        c->width = width_;
        c->height = height_;
        c->pix_fmt = format;
        c->framerate = av_d2q(o.fps, 100000);
        c->time_base = av_inv_q(c->framerate);
        c->gop_size = static_cast<int>(o.fps * 2.0); // a keyframe every two seconds, for seeking
        c->color_range = AVCOL_RANGE_MPEG;
        c->colorspace = AVCOL_SPC_BT709;
        c->color_primaries = AVCOL_PRI_BT709;
        c->color_trc = AVCOL_TRC_BT709;
        if (default_crf(name) < 0 || o.bitrate > 0) c->bit_rate = video_bitrate(o);
        if (format_->oformat->flags & AVFMT_GLOBALHEADER) c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        if (name == "libx264" || name == "libx265")
            av_opt_set(c->priv_data, "preset", "slow", 0); // encoding is cheap next to rendering
    }

    // Send one frame (nullptr: flush) and write every packet that comes out.
    Result<void> encode(const AVFrame* frame) {
        int error = avcodec_send_frame(encoder_, frame);
        if (error < 0) return fail("encoding: " + av_error(error));
        while ((error = avcodec_receive_packet(encoder_, packet_)) >= 0) {
            av_packet_rescale_ts(packet_, encoder_->time_base, stream_->time_base);
            packet_->stream_index = stream_->index;
            error = av_interleaved_write_frame(format_, packet_);
            if (error < 0) return fail("writing: " + av_error(error));
        }
        if (error != AVERROR(EAGAIN) && error != AVERROR_EOF)
            return fail("encoding: " + av_error(error));
        return {};
    }

    int width_ = 0, height_ = 0;
    int64_t next_pts_ = 0;
    AVFormatContext* format_ = nullptr;
    AVCodecContext* encoder_ = nullptr;
    AVStream* stream_ = nullptr;
    AVFrame* frame_ = nullptr;
    AVFrame* gpu_frame_ = nullptr; // frame_ uploaded, for encoders on GPU surfaces
    AVPacket* packet_ = nullptr;
    SwsContext* scaler_ = nullptr;
};

} // namespace

std::vector<std::string> libav_encoders(VideoCodec codec) {
    std::vector<std::string> names;
    for (const char* name : candidates(codec))
        if (avcodec_find_encoder_by_name(name)) names.emplace_back(name);
    return names;
}

Result<std::unique_ptr<VideoWriter>> open_libav_video(const VideoOptions& options) {
    auto writer = std::make_unique<LibavWriter>();
    if (auto opened = writer->open(options); !opened) return mj::unexpected(opened.error());
    return std::unique_ptr<VideoWriter>(std::move(writer));
}

} // namespace mj
