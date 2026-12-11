// The viewer's video export settings (video/video_settings.hpp), the encoder queue and PNG
// frames (video/frame_queue.hpp, video/video.hpp); no GPU needed.

#include "video/frame_queue.hpp"
#include "video/video_settings.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace mj;

namespace {

Path path_of(std::string_view json) {
    auto path = parse_path(json, ".");
    REQUIRE_MESSAGE(path, (path ? "" : path.error().message));
    return *path;
}

Image solid(int width, int height, std::uint8_t value) {
    return {width, height, std::vector<std::uint8_t>(4 * size_t(width) * height, value)};
}

// Records what it is given; slow on purpose, so that the queue fills.
struct FakeWriter final : VideoWriter {
    std::atomic<int>* written;
    std::atomic<bool>* finished;
    int fail_at = -1;
    FakeWriter(std::atomic<int>* w, std::atomic<bool>* f) : written(w), finished(f) {}
    Result<void> write(const Image&) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (*written == fail_at) return mj::unexpected(Error{"broken"});
        ++*written;
        return {};
    }
    Result<void> finish() override {
        *finished = true;
        return {};
    }
    std::string description() const override { return "fake"; }
};

} // namespace

TEST_CASE("video timing: frames from start to end at the frame rate, the last at or before the "
          "end") {
    const Path path = path_of(R"({"schema": 1, "fps": 30, "keys": [{"t": 0}, {"t": 2}]})");
    VideoTiming t = video_timing(path);
    CHECK(t.fps == 30.0);
    CHECK(t.frames == 61); // 0, 1/30, ..., 2
    CHECK(t.frames == path.frame_count());
    CHECK(t.seconds == doctest::Approx(61.0 / 30.0));
    t = video_timing(path, 24);
    CHECK(t.frames == 49);
    CHECK(t.seconds == doctest::Approx(49.0 / 24.0));
    t = video_timing(path, 60);
    CHECK(t.frames == 121);

    // Times that are not multiples of the frame interval; a start after 0.
    const Path odd = path_of(R"({"schema": 1, "fps": 30, "keys": [{"t": 1}, {"t": 1.99}]})");
    CHECK(video_timing(odd).frames == 30); // 1 + 29/30 <= 1.99 < 1 + 30/30
    CHECK(video_timing(odd).frames == odd.frame_count());
    const Path single = path_of(R"({"schema": 1, "fps": 25, "keys": [{"t": 0}]})");
    CHECK(video_timing(single).frames == 1);
    CHECK(video_timing(single).seconds == doctest::Approx(0.04));
    // Rounding: 0.1 s at 30 fps is three intervals.
    const Path short_path = path_of(R"({"schema": 1, "fps": 30, "keys": [{"t": 0}, {"t": 0.1}]})");
    CHECK(video_timing(short_path).frames == 4);
}

TEST_CASE("video timing: durations are written as seconds or minutes") {
    CHECK(format_duration(2.0) == "2.0 s");
    CHECK(format_duration(59.94) == "59.9 s");
    CHECK(format_duration(125.0) == "2:05");
    CHECK(format_duration(3723.0) == "1:02:03");
}

TEST_CASE("video settings: sizes are even, presets fixed") {
    VideoExportSettings s;
    s.size = VideoSize::window;
    CHECK(video_size(s, 1001, 667) == std::pair{1000, 666});
    s.size = VideoSize::window2;
    CHECK(video_size(s, 1001, 667) == std::pair{2002, 1334});
    s.size = VideoSize::hd720;
    CHECK(video_size(s, 1, 1) == std::pair{1280, 720});
    s.size = VideoSize::uhd4k;
    CHECK(video_size(s, 1, 1) == std::pair{3840, 2160});
    s.size = VideoSize::custom;
    s.width = 640;
    s.height = 360;
    CHECK(video_size(s, 1, 1) == std::pair{640, 360});
}

TEST_CASE("video settings: what cannot be made") {
    VideoExportSettings s;
    CHECK(video_settings_problem(s, 1920, 1080).empty());
    CHECK_FALSE(video_settings_problem(s, 641, 360).empty()); // odd: no YUV 4:2:0
    s.png_frames = true;
    CHECK(video_settings_problem(s, 641, 360).empty()); // PNG frames may be odd
    s.png_frames = false;
    CHECK_FALSE(video_settings_problem(s, 20000, 360).empty());
    s.supersample = 5;
    CHECK_FALSE(video_settings_problem(s, 640, 360).empty());
    s.supersample = 2;
    s.container = ".webm";
    CHECK(video_settings_problem(s, 640, 360).find("WebM") != std::string::npos);
    s.codec = VideoCodec::av1;
    CHECK(video_settings_problem(s, 640, 360).empty());
    s.container = ".mov";
    CHECK_FALSE(video_settings_problem(s, 640, 360).empty()); // no AV1 in QuickTime
    s.codec = VideoCodec::hevc;
    CHECK(video_settings_problem(s, 640, 360).empty());
    s.container = ".avi";
    CHECK_FALSE(video_settings_problem(s, 640, 360).empty());
}

TEST_CASE("video settings: the console's export video") {
    VideoExportSettings s;
    CHECK(parse_video_command("640x360 60 ss1 av1 webm", s).empty());
    CHECK(s.size == VideoSize::custom);
    CHECK(s.width == 640);
    CHECK(s.height == 360);
    CHECK(s.fps == 60);
    CHECK(s.supersample == 1);
    CHECK(s.codec == VideoCodec::av1);
    CHECK(s.container == ".webm");

    CHECK(parse_video_command("720p 24fps shutter4 hevc mkv encoder=hevc_vaapi jan", s).empty());
    CHECK(s.size == VideoSize::hd720);
    CHECK(s.fps == 24);
    CHECK(s.shutter == 4);
    CHECK(s.codec == VideoCodec::hevc);
    CHECK(s.container == ".mkv");
    CHECK(s.encoder == "hevc_vaapi");
    CHECK(s.quality == ExportQuality::jan());

    CHECK(parse_video_command("encoder=auto path x2 frames", s).empty());
    CHECK(s.encoder.empty());
    CHECK(s.fps == 0);
    CHECK(s.size == VideoSize::window2);
    CHECK(s.png_frames);
    CHECK(parse_video_command("fps=30 4k window h264", s).empty());
    CHECK(s.fps == 30);
    CHECK(s.size == VideoSize::window); // the last size wins
    CHECK_FALSE(s.png_frames);          // a codec means a video again

    // Errors leave the settings as they were.
    const VideoExportSettings before = s;
    CHECK_FALSE(parse_video_command("1080p bogus", s).empty());
    CHECK_FALSE(parse_video_command("ssx", s).empty());
    CHECK_FALSE(parse_video_command("1000", s).empty()); // no such frame rate
    CHECK(s == before);
    CHECK(parse_video_command("", s).empty());
    CHECK(s == before);
}

TEST_CASE("frame queue: frames are written in order on the thread, and the file finished") {
    std::atomic<int> written{0};
    std::atomic<bool> finished{false}, cleaned{false};
    FrameQueue queue(
        [&]() -> Result<std::unique_ptr<VideoWriter>> {
            return std::unique_ptr<VideoWriter>(std::make_unique<FakeWriter>(&written, &finished));
        },
        2, [&] { cleaned = true; });
    for (int i = 0; i < 10; ++i) REQUIRE(queue.push(solid(4, 4, 0), {}, true));
    CHECK(queue.queued() <= 2);
    queue.close();
    CHECK_FALSE(queue.push(solid(4, 4, 0))); // closed
    REQUIRE(queue.wait());
    CHECK(written == 10);
    CHECK(finished);
    CHECK_FALSE(cleaned);
    CHECK(queue.description() == "fake");
}

TEST_CASE("frame queue: a full queue refuses without waiting; abort cleans up") {
    std::atomic<int> written{0};
    std::atomic<bool> finished{false}, cleaned{false};
    auto queue = std::make_unique<FrameQueue>(
        [&]() -> Result<std::unique_ptr<VideoWriter>> {
            return std::unique_ptr<VideoWriter>(std::make_unique<FakeWriter>(&written, &finished));
        },
        1, [&] { cleaned = true; });
    int refused = 0;
    for (int i = 0; i < 20; ++i) {
        if (!queue->has_room()) {
            ++refused;
            continue;
        }
        REQUIRE(queue->push(solid(4, 4, 0)));
    }
    CHECK(refused > 0);
    queue->abort();
    queue.reset(); // waits for the thread
    CHECK_FALSE(finished);
    CHECK(cleaned);
}

TEST_CASE("frame queue: a writer that fails to open or to write is reported") {
    FrameQueue broken(
        []() -> Result<std::unique_ptr<VideoWriter>> {
            return mj::unexpected(Error{"no encoder"});
        },
        2);
    auto result = broken.wait();
    REQUIRE_FALSE(result);
    CHECK(result.error().message == "no encoder");
    CHECK_FALSE(broken.push(solid(4, 4, 0)));

    std::atomic<int> written{0};
    std::atomic<bool> finished{false}, cleaned{false};
    FrameQueue failing(
        [&]() -> Result<std::unique_ptr<VideoWriter>> {
            auto writer = std::make_unique<FakeWriter>(&written, &finished);
            writer->fail_at = 3;
            return std::unique_ptr<VideoWriter>(std::move(writer));
        },
        8, [&] { cleaned = true; });
    for (int i = 0; i < 8; ++i) (void)failing.push(solid(4, 4, 0), {}, true);
    failing.close();
    result = failing.wait();
    REQUIRE_FALSE(result);
    CHECK(result.error().message == "broken");
    CHECK(written == 3);
    CHECK(cleaned);
}

TEST_CASE("PNG frames: numbered files with their state, removed again") {
    const auto dir = std::filesystem::temp_directory_path() / "mj_png_frames_test";
    std::filesystem::remove_all(dir);
    auto writer = open_png_frames(dir, 7);
    REQUIRE(writer);
    REQUIRE((*writer)->write_frame(solid(6, 4, 128), R"({"schema": 1})"));
    REQUIRE((*writer)->write(solid(6, 4, 64)));
    REQUIRE((*writer)->finish());
    CHECK(std::filesystem::exists(png_frame_file(dir, 7)));
    CHECK(std::filesystem::exists(png_frame_file(dir, 8)));
    const auto image = read_png(png_frame_file(dir, 7));
    REQUIRE(image);
    CHECK(image->width == 6);
    CHECK(image->rgba[0] == 128);

    // Only frames are removed, and the directory once it is empty.
    std::filesystem::path other = dir / "notes.txt";
    {
        std::ofstream(other) << "keep";
    }
    remove_png_frames(dir);
    CHECK_FALSE(std::filesystem::exists(png_frame_file(dir, 7)));
    CHECK(std::filesystem::exists(other));
    std::filesystem::remove(other);
    remove_png_frames(dir);
    CHECK_FALSE(std::filesystem::exists(dir));
}

TEST_CASE("encoders: the codecs' names, and what this FFmpeg has") {
    CHECK(codec_name(VideoCodec::av1) == "av1");
    CHECK(*parse_codec(codec_name(VideoCodec::hevc)) == VideoCodec::hevc);
    if (!video_libraries_linked()) {
        CHECK(available_encoders(VideoCodec::h264).empty());
        return;
    }
    for (const auto& name : available_encoders(VideoCodec::av1))
        CHECK((name.find("av1") != std::string::npos));
}
