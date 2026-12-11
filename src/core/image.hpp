#pragma once

// 8-bit RGBA images and PNG files that carry the state they were rendered from, in an iTXt
// chunk with keyword "mj-state". Such a PNG can be dropped onto mj or passed to mjrender to
// get the view back.

#include "core/state.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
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

// A PNG written a few rows at a time, for images too large to hold at once (gpu/tiled.hpp):
// each call filters its rows, compresses them (deflate with fixed codes, as write_png's) and
// writes what is complete to the file, so memory stays at a row and the 32 KB window. Rows go
// top to bottom, 8-bit RGBA; the state goes in as with write_png. A writer that is destroyed
// before finish() leaves a truncated file, which the caller removes.
class PngWriter {
public:
    static Result<std::unique_ptr<PngWriter>> create(const std::filesystem::path& path, int width,
                                                     int height, std::string_view state_json);
    ~PngWriter();
    PngWriter(const PngWriter&) = delete;
    PngWriter& operator=(const PngWriter&) = delete;

    // Appends whole rows: 4 * width bytes each.
    Result<void> write_rows(std::span<const std::uint8_t> rgba);
    // After the last row: ends the stream and closes the file.
    Result<void> finish();
    int rows_written() const;

    struct Stream; // the file and the deflate state

private:
    explicit PngWriter(std::unique_ptr<Stream> stream);
    std::unique_ptr<Stream> stream_;
};

// The text of a built-in example state by name: "deep_spiral", "tour/seahorse"
// (core/embedded.hpp).
std::optional<std::string_view> example_json(std::string_view name);
Result<ViewState> load_example(std::string_view name);
// What a tool's input names: the state a PNG carries, a state file, or, where no such file
// exists, a built-in example.
Result<ViewState> load_view(const std::filesystem::path& input);

} // namespace mj
