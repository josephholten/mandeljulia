#pragma once

// 8-bit RGBA images and PNG files that carry the state they were rendered from, in an iTXt
// chunk with keyword "mj-state". Such a PNG can be dropped onto mj or passed to mjrender to
// get the view back.

#include "core/state.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mj {

struct Image {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba; // rows top to bottom, 4 bytes per pixel
};

// Average factor×factor blocks in linear light (sRGB decoded, averaged, encoded).
Image downsample(const Image& image, int factor);
// The per-pixel mean of equally sized images in linear light (motion blur).
Image average(std::span<const Image> images);

Result<void> write_png(const std::filesystem::path& path, const Image& image,
                       std::string_view state_json);
Result<Image> read_png(const std::filesystem::path& path);
// The "mj-state" text of a PNG, without decoding the pixels.
Result<std::string> read_png_state(const std::filesystem::path& path);

// The text of a built-in example state by name: "deep_spiral", "tour/seahorse"
// (core/embedded.hpp), also as its path in the source tree, "states/deep_spiral.json".
std::optional<std::string_view> example_json(std::string_view name);
Result<ViewState> load_example(std::string_view name);
// What a tool's input names: the state a PNG carries, a state file, or, where no such file
// exists, a built-in example.
Result<ViewState> load_view(const std::filesystem::path& input);

} // namespace mj
