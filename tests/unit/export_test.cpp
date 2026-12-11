// The image export's framing and quality overrides (core/export_settings.hpp) and the
// streaming PNG writer (core/image.hpp).

#include "core/export_settings.hpp"
#include "core/image.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>

using namespace mj;

TEST_CASE("an image of the window's shape frames the view exactly") {
    for (const Framing framing : {Framing::fit, Framing::fill}) {
        CHECK(frame_image(1280, 800, 1280, 800, framing) == ImageFrame{1280, 800, 0, 0});
        CHECK(frame_image(1280, 800, 2560, 1600, framing) == ImageFrame{2560, 1600, 0, 0});
        CHECK(frame_image(1280, 800, 640, 400, framing) == ImageFrame{640, 400, 0, 0});
    }
}

TEST_CASE("fit shows all of the view, and more beside or above it") {
    // Wider than the window: the view's height is the image's, the image extends sideways.
    ImageFrame f = frame_image(1000, 500, 3000, 1000, Framing::fit);
    CHECK(f == ImageFrame{2000, 1000, -500, 0});
    // Taller: the view's width is the image's, the image extends above and below (Jan's
    // screenshot_framing: his ray frame scale is 1000 / 500 = 2 here).
    f = frame_image(1000, 500, 1000, 1000, Framing::fit);
    CHECK(f == ImageFrame{1000, 500, 0, -250});
    CHECK(1000 / f.view_height == doctest::Approx(2.0));
    // Jan's 8000 x 6000 from a 1280 x 800 window: fitted by width.
    f = frame_image(1280, 800, 8000, 6000, Framing::fit);
    CHECK(f.view_width == doctest::Approx(8000));
    CHECK(f.view_height == doctest::Approx(5000));
    CHECK(f.x == doctest::Approx(0));
    CHECK(f.y == doctest::Approx(-500));
    // The view lies within the image, centred.
    CHECK(f.x <= 0.0);
    CHECK(f.y <= 0.0);
    CHECK(f.x + f.view_width <= 8000 + 1e-9);
    CHECK(f.y + f.view_height <= 6000 + 1e-9);
}

TEST_CASE("fill covers the image with the middle of the view") {
    ImageFrame f = frame_image(1000, 500, 3000, 1000, Framing::fill);
    CHECK(f == ImageFrame{3000, 1500, 0, 250});
    f = frame_image(1000, 500, 1000, 1000, Framing::fill);
    CHECK(f == ImageFrame{2000, 1000, 500, 0});
    // The image lies within the view.
    f = frame_image(1280, 800, 8000, 6000, Framing::fill);
    CHECK(f.view_height == doctest::Approx(6000));
    CHECK(f.view_width == doctest::Approx(9600));
    CHECK(f.x == doctest::Approx(800));
    CHECK(f.y == doctest::Approx(0));
}

TEST_CASE("framing scales with supersampling, and sizes with the window") {
    const ImageFrame f = supersampled(frame_image(1000, 500, 1000, 1000, Framing::fit), 3);
    CHECK(f == ImageFrame{3000, 1500, 0, -750});
    CHECK(scaled_size(1280, 800, 2.0) == std::pair{2560, 1600});
    CHECK(scaled_size(1280, 801, 0.5) == std::pair{640, 401}); // 400.5 rounds up
    CHECK(scaled_size(0, 0, 4.0) == std::pair{4, 4});
    CHECK(scaled_size(3, 3, 0.01) == std::pair{1, 1});
}

TEST_CASE("quality overrides change only the export's fields") {
    ViewState view;
    view.max_iterations = 300;
    CHECK(with_quality(view, {}) == view);
    const ViewState jan = with_quality(view, ExportQuality::jan());
    CHECK(jan.max_iterations == 5000);
    CHECK(jan.raymarch.max_steps == 5000);
    CHECK(jan.raymarch.step == 0.0005);
    CHECK(jan.raymarch.shadow_steps == 1000);
    CHECK(jan.raymarch.shading_iterations == view.raymarch.shading_iterations);
    ExportQuality some;
    some.iterations = 2000;
    ViewState expected = view;
    expected.max_iterations = 2000;
    CHECK(with_quality(view, some) == expected);
    some.step = -1.0; // clamped to the field's range
    some.shadow_steps = 0;
    CHECK(with_quality(view, some).raymarch.step == 1e-9);
    CHECK(with_quality(view, some).raymarch.shadow_steps == 1);
}

namespace {

// Smooth gradients, noise and repeats: every filter and kinds of match get used.
Image test_image(int width, int height) {
    Image image{width, height, std::vector<std::uint8_t>(4 * static_cast<size_t>(width) * height)};
    std::mt19937 random(7);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            std::uint8_t* p = &image.rgba[4 * (static_cast<size_t>(y) * width + x)];
            const bool noisy = (x / 37 + y / 23) % 3 == 0;
            p[0] = static_cast<std::uint8_t>(noisy ? random() : x * 3 + y);
            p[1] = static_cast<std::uint8_t>(noisy ? random() : (x / 8) * 16);
            p[2] = static_cast<std::uint8_t>(y % 7 == 0 ? 255 : x ^ y);
            p[3] = 255;
        }
    return image;
}

} // namespace

TEST_CASE("the streaming PNG writer round-trips pixels and the state") {
    const auto path = std::filesystem::temp_directory_path() / "mj_png_writer_test.png";
    const std::string state = "{\"slice\": 3, \"note\": \"ünïcode\"}";
    for (const auto& [width, height] : {std::pair{1, 1}, {5, 3}, {301, 207}, {2000, 40}}) {
        CAPTURE(width);
        CAPTURE(height);
        const Image image = test_image(width, height);
        auto writer = PngWriter::create(path, width, height, state);
        REQUIRE(writer);
        // In uneven pieces, as the export's frames hand them over.
        const size_t row = 4 * static_cast<size_t>(width);
        int y = 0;
        for (int piece = 1; y < height; ++piece) {
            const int rows = std::min(piece % 5, height - y);
            REQUIRE((*writer)->write_rows(std::span(image.rgba).subspan(y * row, rows * row)));
            y += rows;
        }
        CHECK((*writer)->rows_written() == height);
        REQUIRE((*writer)->finish());
        writer->reset();
        auto read = read_png(path);
        REQUIRE(read);
        CHECK(read->width == width);
        CHECK(read->height == height);
        CHECK(read->rgba == image.rgba);
        auto text = read_png_state(path);
        REQUIRE(text);
        CHECK(*text == state);
    }
    // Long runs: matches up to 258 bytes and distances up to the window.
    const Image flat{4000, 30, std::vector<std::uint8_t>(4 * 4000 * 30, 200)};
    auto writer = PngWriter::create(path, flat.width, flat.height, "{}");
    REQUIRE(writer);
    REQUIRE((*writer)->write_rows(flat.rgba));
    REQUIRE((*writer)->finish());
    writer->reset();
    CHECK(std::filesystem::file_size(path) < 10000);
    auto read = read_png(path);
    REQUIRE(read);
    CHECK(read->rgba == flat.rgba);
    std::filesystem::remove(path);
}

TEST_CASE("a PNG writer refuses to finish before the last row") {
    const auto path = std::filesystem::temp_directory_path() / "mj_png_writer_short.png";
    auto writer = PngWriter::create(path, 4, 4, "{}");
    REQUIRE(writer);
    const std::vector<std::uint8_t> row(16, 1);
    REQUIRE((*writer)->write_rows(row));
    CHECK_FALSE((*writer)->finish());
    writer->reset();
    std::filesystem::remove(path);
    CHECK_FALSE(PngWriter::create(path, 0, 4, "{}"));
}
