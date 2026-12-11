// mjrender: render state files to PNG without a window (EGL on Linux: no display server).
// Each PNG carries its state, so it can be dropped onto mj or rendered again here. Images are
// drawn in tiles and written as they come (gpu/tiled.hpp), so their size is not limited by the
// GPU or by memory; the viewer's image export draws them the same way.
// With --path, render an animation (core/path.hpp) to a video and/or numbered PNG frames.

#include "core/compat.hpp"
#include "core/decimal.hpp"
#include "core/formulas.hpp"
#include "core/image.hpp"
#include "core/path.hpp"
#include "gpu/headless.hpp"
#include "gpu/offscreen.hpp"
#include "gpu/tiled.hpp"
#include "video/video.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace {

using namespace mj;

constexpr const char* k_usage = R"(usage: mjrender [options] INPUT...
       mjrender [options] --path PATH.json [--video FILE] [--out-dir DIR]

  INPUT           a state file (.json), a PNG written by mj or mjrender (its state is used),
                  or a built-in example by name (mjstate --list)

  -o FILE         output file; only with a single INPUT
  --out-dir DIR   where outputs go, named after the inputs (default: current directory)
  --size WxH      image size in pixels (default 1920x1080), any size: drawn in tiles
  --ss N          N x N samples per pixel (default 2)
  --set KEY=VALUE override a state field, e.g. --set raymarch.normal=escape (repeatable)
  --shaders DIR   read shaders from DIR (default: source tree in development builds, else built in)
  -q              only report errors

animations (--path):
  --video FILE    encode to FILE (.mp4, .mkv, .webm, .mov); needs an even --size
  --out-dir DIR   also (or only) write DIR/frame_00000.png ...; frames already there are
                  reused, so an interrupted render continues where it stopped
  --frames A:B    only frames A to B-1 (either may be left out, like Python)
  --fps N         override the path's frame rate
  --shutter N     motion blur: average N moments within each frame, in linear light
  --codec C       h264 (default), hevc, av1, vp9
  --encoder NAME  an FFmpeg encoder, e.g. libsvtav1, h264_nvenc (default: best available)
  --crf N         quality for encoders with a CRF, lower is better (default: 18 for x264)
  --bitrate N     bits/s for encoders without one (default: 0.2 bits per pixel)
)";

struct Options {
    std::vector<std::filesystem::path> inputs;
    std::vector<std::string> settings;
    std::filesystem::path output, out_dir = ".", shader_dir;
    int width = 1920, height = 1080, supersample = 2;
    bool quiet = false, out_dir_given = false;
    // animations
    std::filesystem::path path, video;
    int first_frame = 0, end_frame = -1, shutter = 1;
    double fps = 0.0;
    VideoOptions encoding;
};

// Decimal::parse rather than std::from_chars, which Apple's libc++ lacks for floating point.
bool parse_double(std::string_view text, double& out) {
    const std::optional<Decimal> parsed = Decimal::parse(text);
    if (!parsed) return false;
    out = parsed->to_double();
    return out > 0.0;
}

bool parse_int(std::string_view text, int& out) {
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc{} && end == text.data() + text.size() && out > 0;
}

Result<Options> parse(int argc, char** argv) {
    Options o;
    auto fail = [](std::string message) { return mj::unexpected(Error{std::move(message)}); };
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool has_value = i + 1 < argc;
        if (arg == "-h" || arg == "--help") return fail("");
        if (arg == "-q")
            o.quiet = true;
        else if (arg == "-o" && has_value)
            o.output = argv[++i];
        else if (arg == "--out-dir" && has_value) {
            o.out_dir = argv[++i];
            o.out_dir_given = true;
        } else if (arg == "--path" && has_value)
            o.path = argv[++i];
        else if (arg == "--video" && has_value)
            o.video = argv[++i];
        else if (arg == "--encoder" && has_value)
            o.encoding.encoder = argv[++i];
        else if (arg == "--codec" && has_value) {
            auto codec = parse_codec(argv[++i]);
            if (!codec) return fail("--codec: " + codec.error().message);
            o.encoding.codec = *codec;
        } else if (arg == "--crf" && has_value) {
            const std::string_view text = argv[++i];
            const auto [end, ec] =
                std::from_chars(text.data(), text.data() + text.size(), o.encoding.quality);
            if (ec != std::errc{} || end != text.data() + text.size() || o.encoding.quality < 0)
                return fail("--crf: expected a number >= 0");
        } else if (arg == "--bitrate" && has_value) {
            double bitrate = 0.0;
            if (!parse_double(argv[++i], bitrate)) return fail("--bitrate: expected bits/s");
            o.encoding.bitrate = static_cast<long long>(bitrate);
        } else if (arg == "--fps" && has_value) {
            if (!parse_double(argv[++i], o.fps)) return fail("--fps: expected a positive number");
        } else if (arg == "--shutter" && has_value) {
            if (!parse_int(argv[++i], o.shutter))
                return fail("--shutter: expected a positive integer");
        } else if (arg == "--frames" && has_value) {
            const std::string_view range = argv[++i];
            const auto colon = range.find(':');
            auto bound = [](std::string_view text, int& out) {
                if (text.empty()) return true;
                const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
                return ec == std::errc{} && end == text.data() + text.size() && out >= 0;
            };
            if (colon == std::string_view::npos || !bound(range.substr(0, colon), o.first_frame) ||
                !bound(range.substr(colon + 1), o.end_frame))
                return fail("--frames: expected A:B, e.g. 0:300 or 120:");
        } else if (arg == "--shaders" && has_value)
            o.shader_dir = argv[++i];
        else if (arg == "--set" && has_value)
            o.settings.emplace_back(argv[++i]);
        else if (arg == "--ss" && has_value) {
            if (!parse_int(argv[++i], o.supersample))
                return fail("--ss: expected a positive integer");
        } else if (arg == "--size" && has_value) {
            const std::string_view size = argv[++i];
            const auto x = size.find('x');
            if (x == std::string_view::npos || !parse_int(size.substr(0, x), o.width) ||
                !parse_int(size.substr(x + 1), o.height))
                return fail("--size: expected WxH, e.g. 1920x1080");
        } else if (arg.starts_with("-"))
            return fail(mj::format("unknown option {}", arg));
        else
            o.inputs.emplace_back(arg);
    }
    if (!o.path.empty()) {
        if (!o.inputs.empty() || !o.output.empty())
            return fail("--path renders an animation: no INPUT or -o");
        if (o.video.empty() && !o.out_dir_given)
            return fail("--path needs --video FILE, --out-dir DIR or both");
        if (!o.video.empty() && (o.width % 2 || o.height % 2))
            return fail("--video needs an even width and height (YUV 4:2:0)");
        return o;
    }
    if (!o.video.empty()) return fail("--video needs --path");
    if (o.inputs.empty()) return fail("no input");
    if (!o.output.empty() && o.inputs.size() > 1) return fail("-o needs exactly one input");
    return o;
}

std::filesystem::path output_path(const Options& o, const std::filesystem::path& input) {
    if (!o.output.empty()) return o.output;
    std::filesystem::path name = input.filename();
    // Re-rendering a PNG must not overwrite it.
    name.replace_extension(input.extension() == ".png" ? ".render.png" : ".png");
    return o.out_dir / name;
}

// A progress line rewritten in place, only on a terminal (not into logs).
void progress(const Options& o, std::string_view text) {
#ifdef _WIN32
    static const bool terminal = _isatty(_fileno(stdout));
#else
    static const bool terminal = isatty(fileno(stdout));
#endif
    if (o.quiet || !terminal) return;
    std::printf("\r%s\x1b[K", std::string(text).c_str());
    std::fflush(stdout);
}

// The view as drawn: the section placed, and the autofocus lock's focus found for this
// image, every frame of a path anew (where it meets nothing, the state's focus_distance
// stays).
void prepare(ViewState& state, const Options& o) {
    place_section(state);
    apply_autofocus(state, o.width, o.height);
}

ViewState with_settings(ViewState state, const Options& o) {
    for (const auto& setting : o.settings) (void)apply_setting(state, setting); // checked before
    prepare(state, o);
    return state;
}

// Deep views need MPFR beyond double-double; without it the image is noise there.
void warn_if_too_deep(const ViewState& state, std::string_view what) {
    if (too_deep_for_build(state))
        std::fprintf(stderr,
                     "mjrender: warning: %s: scale %.3g is deeper than this build supports "
                     "(built without MPFR: about 1e-23); the image will be wrong\n",
                     std::string(what).c_str(), state.frame.scale);
}

int render_path(Renderer& renderer, const Options& o) {
    auto loaded = load_path_file(o.path);
    if (!loaded) {
        std::fprintf(stderr, "mjrender: %s\n", loaded.error().message.c_str());
        return 1;
    }
    Path& path = *loaded;
    for (const Keyframe& key : path.keys)
        warn_if_too_deep(with_settings(key.state, o), mj::format("key at {:g} s", key.time));
    if (o.fps > 0.0) path.fps = o.fps;
    for (const auto& setting : o.settings) {
        ViewState probe = path.keys.front().state;
        if (auto applied = apply_setting(probe, setting); !applied) {
            std::fprintf(stderr, "mjrender: %s\n", applied.error().message.c_str());
            return 1;
        }
    }
    const int total = path.frame_count();
    const int first = std::min(o.first_frame, total);
    const int end = o.end_frame < 0 ? total : std::min(o.end_frame, total);

    std::unique_ptr<VideoWriter> video;
    if (!o.video.empty()) {
        VideoOptions encoding = o.encoding;
        encoding.output = o.video;
        encoding.width = o.width;
        encoding.height = o.height;
        encoding.fps = path.fps;
        auto opened = open_video(encoding);
        if (!opened) {
            std::fprintf(stderr, "mjrender: %s\n", opened.error().message.c_str());
            return 1;
        }
        video = std::move(*opened);
        if (!o.quiet) std::printf("video: %s\n", video->description().c_str());
    }
    std::error_code ec;
    if (o.out_dir_given) std::filesystem::create_directories(o.out_dir, ec);

    const auto start = std::chrono::steady_clock::now();
    int rendered = 0, reused = 0;
    for (int frame = first; frame < end; ++frame) {
        const auto file = o.out_dir / mj::format("frame_{:05}.png", frame);
        Result<Image> image = mj::unexpected(Error{});
        if (o.out_dir_given && std::filesystem::exists(file)) {
            image = read_png(file);
            if (image && (image->width != o.width || image->height != o.height))
                image = mj::unexpected(Error{
                    mj::format("{}: is {}x{}, not {}x{}; delete it or change --size", file.string(),
                               image->width, image->height, o.width, o.height)});
            ++reused;
        } else {
            // Moments spread evenly over the frame's interval, centred on the frame time.
            std::vector<Image> moments;
            for (int k = 0; k < o.shutter; ++k) {
                const double t = path.frame_time(frame) + ((k + 0.5) / o.shutter - 0.5) / path.fps;
                auto moment = render_image(renderer, with_settings(state_at(path, t), o), o.width,
                                           o.height, o.supersample);
                if (!moment) {
                    image = mj::unexpected(moment.error());
                    break;
                }
                moments.push_back(std::move(*moment));
            }
            if (moments.size() == static_cast<size_t>(o.shutter)) image = average(moments);
            if (image && o.out_dir_given) {
                const ViewState state = with_settings(state_at(path, path.frame_time(frame)), o);
                if (auto written = write_png(file, *image, to_json(state)); !written)
                    image = mj::unexpected(written.error());
            }
            ++rendered;
        }
        Result<void> encoded = image ? (video ? video->write(*image) : Result<void>{})
                                     : Result<void>(mj::unexpected(image.error()));
        if (!encoded) {
            std::fprintf(stderr, "\nmjrender: frame %d: %s\n", frame,
                         encoded.error().message.c_str());
            return 1;
        }
        const double seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const int done = frame + 1 - first;
        progress(o, mj::format("frame {}/{} ({}%), {:.0f} s, about {:.0f} s left", frame + 1, end,
                               100 * done / std::max(end - first, 1), seconds,
                               rendered ? seconds / done * (end - frame - 1) : 0.0));
    }
    if (video)
        if (auto finished = video->finish(); !finished) {
            std::fprintf(stderr, "\nmjrender: %s\n", finished.error().message.c_str());
            return 1;
        }
    if (!o.quiet)
        std::printf("\n%d frames rendered, %d reused%s%s\n", rendered, reused, video ? " -> " : "",
                    video ? o.video.string().c_str() : "");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    auto options = parse(argc, argv);
    if (!options) {
        if (!options.error().message.empty())
            std::fprintf(stderr, "mjrender: %s\n", options.error().message.c_str());
        std::fputs(k_usage, stderr);
        return 2;
    }
    const Options& o = *options;

    auto context = HeadlessContext::create();
    if (!context) {
        std::fprintf(stderr, "mjrender: %s\n", context.error().message.c_str());
        return 1;
    }
    Renderer renderer(ShaderFiles::find(o.shader_dir), (*context)->target());
    if (!o.quiet)
        std::printf("%s; shaders %s\n", (*context)->description().c_str(),
                    renderer.shader_source().description().c_str());

    if (!o.path.empty()) return render_path(renderer, o);

    std::error_code ec;
    if (o.output.empty()) std::filesystem::create_directories(o.out_dir, ec);
    int failures = 0;
    for (const auto& input : o.inputs) {
        const auto start = std::chrono::steady_clock::now();
        auto state = load_view(input);
        for (const auto& setting : o.settings)
            if (state)
                if (auto applied = apply_setting(*state, setting); !applied)
                    state = mj::unexpected(applied.error());
        if (state) {
            prepare(*state, o);
            warn_if_too_deep(*state, input.string());
        }
        const auto output = output_path(o, input);
        std::string note; // what the image leaves out
        TiledOptions tiled;
        tiled.width = o.width;
        tiled.height = o.height;
        tiled.supersample = o.supersample;
        auto written = state ? render_png(renderer, *state, tiled, output, to_json(*state), &note)
                             : Result<void>(mj::unexpected(state.error()));
        if (!note.empty())
            std::fprintf(stderr, "mjrender: %s: %s\n", input.string().c_str(), note.c_str());
        if (!written) {
            std::fprintf(stderr, "mjrender: %s: %s\n", input.string().c_str(),
                         written.error().message.c_str());
            ++failures;
            continue;
        }
        if (!o.quiet)
            std::printf(
                "%s -> %s (%.0f ms)\n", input.string().c_str(), output.string().c_str(),
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                    .count());
    }
    return failures == 0 ? 0 : 1;
}
