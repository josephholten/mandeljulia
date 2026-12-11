// mjrender's path rendering and the viewer's video export make the same video (video/
// path_video.hpp): mjrender draws each frame at once (render_next_frame) and computes deep
// references on the spot; the viewer's job draws a sliver of a frame per call, computes them on
// a thread, and encodes on another. Both on Mesa llvmpipe, each with a renderer of its own, as
// in the programs. The frames are compared bit for bit, and so are the files, encoded with
// FFmpeg's own mpeg4 encoder (deterministic, in every FFmpeg) into MP4 (no time stamps).

#include "core/compat.hpp"
#include "gpu/headless.hpp"
#include "video/path_video.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <thread>
#include <vector>

using namespace mj;

namespace {

const std::filesystem::path k_out = MJ_VIDEO_TEST_OUT;

HeadlessContext& context() {
    static auto created = HeadlessContext::create();
    REQUIRE_MESSAGE(created, (created ? "" : created.error().message));
    return **created;
}

std::unique_ptr<Renderer> new_renderer() {
    return std::make_unique<Renderer>(ShaderFiles::directory(MJ_SOURCE_SHADER_DIR),
                                      context().target());
}

Path path_of(std::string_view json) {
    auto path = parse_path(json, MJ_STATES_DIR);
    REQUIRE_MESSAGE(path, (path ? "" : path.error().message));
    return *path;
}

// Keeps every frame it is given, and encodes it too if this build has FFmpeg.
struct Recorder final : VideoWriter {
    std::vector<Image>* frames;
    std::unique_ptr<VideoWriter> video;
    Result<void> write(const Image& frame) override {
        frames->push_back(frame);
        return video ? video->write(frame) : Result<void>{};
    }
    Result<void> finish() override { return video ? video->finish() : Result<void>{}; }
    std::string description() const override { return video ? video->description() : "frames"; }
};

FrameQueue::Open recorder(std::vector<Image>& frames, const std::filesystem::path& file,
                          const PathVideo& video) {
    VideoOptions encoding;
    encoding.output = file;
    encoding.width = video.options().width;
    encoding.height = video.options().height;
    encoding.fps = video.path().fps;
    encoding.encoder = "mpeg4";
    return [&frames, encoding]() -> Result<std::unique_ptr<VideoWriter>> {
        auto writer = std::make_unique<Recorder>();
        writer->frames = &frames;
        if (video_libraries_linked()) {
            auto opened = open_video(encoding);
            if (!opened) return mj::unexpected(opened.error());
            writer->video = std::move(*opened);
        }
        return std::unique_ptr<VideoWriter>(std::move(writer));
    };
}

std::vector<char> bytes(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// mjrender's loop (tools/mjrender.cpp, render_path).
std::vector<Image> as_mjrender(const Path& path, const PathVideoOptions& options,
                               const std::filesystem::path& file) {
    auto renderer = new_renderer();
    auto video = PathVideo::create(path, options);
    REQUIRE(video);
    std::vector<Image> frames;
    FrameQueue queue(recorder(frames, file, **video), 2);
    while (!(*video)->done()) {
        auto frame = render_next_frame(*renderer, **video);
        REQUIRE_MESSAGE(frame, (frame ? "" : frame.error().message));
        REQUIRE(queue.push(std::move(*frame), {}, true));
    }
    queue.close();
    auto finished = queue.wait();
    REQUIRE_MESSAGE(finished, (finished ? "" : finished.error().message));
    return frames;
}

// How often the viewer's job waited for a reference orbit, in the last as_viewer.
int reference_waits = 0;

// The viewer's job (app/video_export.cpp), a slice of `slice` per call.
std::vector<Image> as_viewer(const Path& path, PathVideoOptions options,
                             const std::filesystem::path& file, double slice = 2e-3) {
    reference_waits = 0;
    auto renderer = new_renderer();
    options.part_seconds = slice / 4; // many small parts
    auto probe = PathVideo::create(path, options);
    REQUIRE(probe);
    std::vector<Image> frames;
    auto job = PathVideoJob::create(path, options, recorder(frames, file, **probe), {}, 1);
    REQUIRE(job);
    int calls = 0;
    while (true) {
        const auto deadline =
            PathVideoJob::Clock::now() + std::chrono::duration_cast<PathVideoJob::Clock::duration>(
                                             std::chrono::duration<double>(slice));
        auto done = (*job)->update(*renderer, deadline);
        REQUIRE_MESSAGE(done, (done ? "" : done.error().message));
        ++calls;
        if (*done) break;
        if ((*job)->stage() == PathVideoJob::Stage::reference) ++reference_waits;
    }
    CHECK((*job)->stage() == PathVideoJob::Stage::finished);
    CHECK(calls > static_cast<int>(frames.size())); // it did work in slices
    MESSAGE(mj::format("{} frames in {} calls", frames.size(), calls));
    job->reset();
    return frames;
}

void check_same(const Path& path, const PathVideoOptions& options, std::string_view name) {
    std::filesystem::create_directories(k_out);
    const auto a = k_out / mj::format("{}_mjrender.mp4", name);
    const auto b = k_out / mj::format("{}_viewer.mp4", name);
    const std::vector<Image> expected = as_mjrender(path, options, a);
    const std::vector<Image> got = as_viewer(path, options, b);
    auto video = PathVideo::create(path, options);
    REQUIRE(video);
    REQUIRE(expected.size() == static_cast<size_t>((*video)->end() - (*video)->first()));
    REQUIRE(got.size() == expected.size());
    for (size_t i = 0; i < got.size(); ++i) {
        CAPTURE(i);
        CHECK(got[i].width == options.width);
        CHECK(got[i].rgba == expected[i].rgba);
    }
    // Frames that differ from each other: the path moves.
    CHECK(expected.front().rgba != expected.back().rgba);
    if (video_libraries_linked()) {
        CHECK(std::filesystem::file_size(a) > 0);
        CHECK(bytes(a) == bytes(b));
    }
}

} // namespace

TEST_CASE("path video: mjrender and the viewer's export make the same 2D video") {
    const Path path = path_of(R"({"schema": 1, "fps": 10, "base": "mandelbrot.json",
        "keys": [{"t": 0}, {"t": 0.4, "rotate": [[0, 1, 30]], "zoom": 3, "ease": "in_out"}]})");
    PathVideoOptions options;
    options.width = 64;
    options.height = 36;
    options.supersample = 2;
    options.shutter = 2;
    check_same(path, options, "2d");
}

TEST_CASE("path video: the same with deep zoom, a reference orbit per frame") {
    // Into the deep_zoom path's spiral, from 1e-5 to 1e-12: perturbation all the way.
    const Path path = path_of(R"({"schema": 1, "fps": 10, "base": "mandelbrot.json",
        "keys": [{"t": 0, "state": {"frame": {"origin": ["0", "0",
                   "-0.743291890852430202931624325972510757176348558",
                   "0.131240552308797604770845906581473143077114158"], "scale": "1e-5"},
                  "iterations": 1500}},
                 {"t": 0.3, "zoom": 1e7}]})");
    PathVideoOptions options;
    options.width = 48;
    options.height = 32;
    options.supersample = 1;
    // Each frame needs a reference of its own: the zoom is 10^(7/3) per frame.
    check_same(path, options, "deep");
    CHECK(reference_waits >= 4);
}

TEST_CASE("path video: the same in 3D, with quality overrides") {
    const Path path = path_of(R"({"schema": 1, "fps": 10, "base": "jan_default.json",
        "keys": [{"t": 0}, {"t": 0.2, "rotate": [[0, 2, 20]]}]})");
    PathVideoOptions options;
    options.width = 40;
    options.height = 24;
    options.supersample = 1;
    options.quality.iterations = 64;
    options.quality.max_steps = 200;
    check_same(path, options, "3d");
}

TEST_CASE("path video: a cancelled export removes its file") {
    if (!video_libraries_linked()) return;
    const Path path = path_of(R"({"schema": 1, "fps": 30, "base": "mandelbrot.json",
        "keys": [{"t": 0}, {"t": 2, "zoom": 10}]})");
    PathVideoOptions options;
    options.width = 64;
    options.height = 36;
    options.supersample = 1;
    std::filesystem::create_directories(k_out);
    const auto file = k_out / "cancelled.mp4";
    std::filesystem::remove(file);
    auto renderer = new_renderer();
    VideoOptions encoding;
    encoding.output = file;
    encoding.width = options.width;
    encoding.height = options.height;
    encoding.encoder = "mpeg4";
    auto job = PathVideoJob::create(
        path, options, [encoding] { return open_video(encoding); },
        [file] {
            std::error_code ec;
            std::filesystem::remove(file, ec);
        });
    REQUIRE(job);
    while ((*job)->frames_encoded() < 5) {
        auto done =
            (*job)->update(*renderer, PathVideoJob::Clock::now() + std::chrono::milliseconds(5));
        REQUIRE(done);
        REQUIRE_FALSE(*done);
    }
    // Wait until the encoder has written something.
    for (int i = 0; i < 2000 && !std::filesystem::exists(file); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(std::filesystem::exists(file));
    (*job)->cancel();
    for (int i = 0; i < 5000 && !(*job)->idle(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK((*job)->idle());
    CHECK_FALSE(std::filesystem::exists(file));
    auto after = (*job)->update(*renderer, PathVideoJob::Clock::now());
    CHECK(after);
    CHECK(*after); // it has ended
}
