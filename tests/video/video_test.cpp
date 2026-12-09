#include "video/video.hpp"

#include <doctest/doctest.h>

#include <filesystem>

using namespace mj;

namespace {

Image gradient(int width, int height, int frame) {
    Image image{width, height, std::vector<std::uint8_t>(4 * size_t(width) * height)};
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const size_t i = 4 * (size_t(y) * width + x);
            image.rgba[i] = static_cast<std::uint8_t>(4 * x + frame);
            image.rgba[i + 1] = static_cast<std::uint8_t>(4 * y);
            image.rgba[i + 2] = static_cast<std::uint8_t>(frame * 8);
            image.rgba[i + 3] = 255;
        }
    return image;
}

} // namespace

TEST_CASE("video: odd sizes are refused before anything is opened") {
    VideoOptions o;
    o.output = std::filesystem::temp_directory_path() / "mj_video_test_odd.mp4";
    o.width = 65;
    o.height = 48;
    auto writer = open_video(o);
    REQUIRE_FALSE(writer);
    CHECK(writer.error().message.find("even") != std::string::npos);
}

TEST_CASE("video: frames are encoded into a file") {
    if (!video_libraries_linked()) {
        VideoOptions o;
        o.output = "unused.mp4";
        o.width = o.height = 64;
        CHECK_FALSE(open_video(o)); // explains PNG frames instead
        return;
    }
    const auto file = std::filesystem::temp_directory_path() / "mj_video_test.mkv";
    std::filesystem::remove(file);
    VideoOptions o;
    o.output = file;
    o.width = 64;
    o.height = 48;
    o.fps = 24;
    o.encoder = "mpeg4"; // FFmpeg's own: in every build, so the test runs everywhere
    auto writer = open_video(o);
    REQUIRE_MESSAGE(writer, (writer ? "" : writer.error().message));
    CHECK((*writer)->description().starts_with("mpeg4"));
    for (int frame = 0; frame < 24; ++frame) REQUIRE((*writer)->write(gradient(64, 48, frame)));
    CHECK_FALSE((*writer)->write(gradient(32, 48, 0))); // wrong size
    REQUIRE((*writer)->finish());
    writer->reset();
    CHECK(std::filesystem::file_size(file) > 1000);
    std::filesystem::remove(file);

    o.encoder = "no_such_encoder";
    CHECK_FALSE(open_video(o));
}
