#include "core/image.hpp"
#include "core/embedded.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>

using namespace mj;

TEST_CASE("PNG round-trips pixels and the state text") {
    Image image{3, 2, {}};
    for (int i = 0; i < 3 * 2 * 4; ++i) image.rgba.push_back(static_cast<std::uint8_t>(i * 10));
    const auto path = std::filesystem::temp_directory_path() / "mj_image_test.png";
    const std::string state = "{\n  \"slice\": 2,\n  \"note\": \"ünïcode\"\n}\n";
    REQUIRE(write_png(path, image, state));

    auto read = read_png(path);
    REQUIRE(read);
    CHECK(read->width == 3);
    CHECK(read->height == 2);
    CHECK(read->rgba == image.rgba);
    auto text = read_png_state(path);
    REQUIRE(text);
    CHECK(*text == state);
    std::filesystem::remove(path);
}

TEST_CASE("PNGs without state and non-PNGs are reported") {
    const auto path = std::filesystem::temp_directory_path() / "mj_image_test.txt";
    std::ofstream(path) << "not a png";
    CHECK_FALSE(read_png_state(path));
    CHECK_FALSE(read_png(path));
    std::filesystem::remove(path);
    CHECK_FALSE(read_png_state(path)); // missing
}

TEST_CASE("downsampling averages in linear light") {
    // Black and white average to 50% linear grey, which is sRGB 188, not 128.
    Image image{2, 1, {0, 0, 0, 255, 255, 255, 255, 255}};
    const Image half = downsample(image, 2); // 2x1 -> 1x0: height must divide
    CHECK(half.height == 0);
    Image square{2, 2, {0, 0, 0, 255, 255, 255, 255, 255, 0, 0, 0, 255, 255, 255, 255, 255}};
    const Image one = downsample(square, 2);
    REQUIRE(one.rgba.size() == 4);
    CHECK(one.rgba[0] == 188);
    CHECK(one.rgba[3] == 255);
    CHECK(downsample(square, 1).rgba == square.rgba);
}

TEST_CASE("every built-in example state loads, by name and by its path in the source tree") {
    CHECK(embedded_states().size() >= 40);
    for (const EmbeddedFile& example : embedded_states()) {
        CAPTURE(example.name);
        CHECK(load_example(example.name).has_value());
    }
    CHECK(example_json("states/deep_spiral.json") == example_json("deep_spiral"));
    CHECK(example_json("docs/tour/seahorse.json") == example_json("tour/seahorse"));
    CHECK_FALSE(example_json("no_such_example"));
}
