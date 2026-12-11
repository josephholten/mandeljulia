#pragma once

// Images of any size, drawn a part at a time: the viewer's image export (app/image_export)
// and mjrender. Each part is drawn into a small target as a part of the whole image
// (Renderer::DrawOptions::Region), read back, averaged down in linear light as render_image
// does, and comes out as rows of the image, top to bottom, ready for a PngWriter. Only a band
// of rows is held, so neither the GPU's texture size nor memory limits the size; a part takes
// about TiledOptions::part_seconds, so a caller with a time budget per frame stays responsive.
//
// The pixels are those of render_image at the same size: the shaders take every pixel's
// position, sample jitter, lens and bounce samples from its place in the whole image. Bloom
// is the exception, a blur over the finished image: with bloom the whole image is drawn into
// one target, in bands of rows, then blurred and read back in bands. That needs the whole
// supersampled image on the GPU at once (k_max_bloom_pixels, the maximum texture size); a
// larger image is drawn without bloom, and note() says so.

#include "core/export_settings.hpp"
#include "core/image.hpp"
#include "gpu/renderer.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace mj {

// Supersampled pixels an image with bloom may have: its RGBA16F image, RGBA8 copy and blur
// levels take about 15 bytes each on the GPU.
#ifdef __EMSCRIPTEN__
inline constexpr double k_max_bloom_pixels = 16e6;
#else
inline constexpr double k_max_bloom_pixels = 50e6;
#endif

struct TiledOptions {
    int width = 0, height = 0; // the image
    int supersample = 1;       // per axis
    // Where the image lies on the view's pixel grid (core/export_settings.hpp); none: the
    // image is the view, as in render_image.
    std::optional<ImageFrame> frame;
    // What one part should take: short in the viewer, which draws within a frame's budget;
    // the parts adapt to the time the last ones took.
    double part_seconds = 0.25;
    int max_part = 0; // pixels per side of a part at most, supersampled (tests); 0: no limit
};

class TiledRender {
public:
    using Clock = std::chrono::steady_clock;

    // Checks the size and makes the targets. `state` is drawn as given: place_section and
    // the autofocus lock have been applied.
    static Result<std::unique_ptr<TiledRender>> create(const ViewState& state,
                                                       const TiledOptions& options);
    ~TiledRender();
    TiledRender(const TiledRender&) = delete;
    TiledRender& operator=(const TiledRender&) = delete;

    // Draws parts of the image until `deadline` has passed, at least one, unless the rows
    // ready are many (take them first). The renderer must be ready() for the state, and a
    // deep view's reference in place (prepare_reference); a part drawn otherwise fails.
    // Returns whether the whole image has been drawn.
    Result<bool> step(Renderer& renderer, Clock::time_point deadline);

    // Rows drawn and not taken yet, top to bottom, 4 * width bytes each.
    std::span<const std::uint8_t> rows() const;
    int rows_ready() const;
    void take(int rows);
    bool finished() const; // every row drawn and taken

    double progress() const; // the share of the image drawn
    void set_part_seconds(double seconds) { options_.part_seconds = seconds; }
    const ViewState& state() const { return state_; } // as drawn (bloom may be left out)
    const std::string& note() const { return note_; } // what the image leaves out, if anything

    struct Targets; // GL objects

private:
    TiledRender() = default;
    Result<void> draw_tile(Renderer& renderer);
    Result<void> draw_rows(Renderer& renderer);
    Result<void> blur(Renderer& renderer);
    Result<void> read_rows();
    void timed(double seconds, double pixels);
    double part_pixels() const;

    ViewState state_;
    TiledOptions options_;
    ImageFrame frame_; // supersampled
    int ss_width_ = 0, ss_height_ = 0;
    int max_tile_ = 0;   // per side, supersampled
    bool whole_ = false; // bloom: the whole image in one target
    std::unique_ptr<Targets> targets_;
    std::string note_;
    double seconds_per_pixel_ = 0.0; // of the last parts, supersampled pixels; 0: not yet
    // Tiles: the band of image rows being drawn and the column it has reached.
    int band_top_ = 0, band_rows_ = 0, column_ = 0;
    std::vector<std::uint8_t> band_; // its finished columns
    // Whole image: the supersampled rows drawn (from the bottom), blurred, rows read.
    int drawn_rows_ = 0;
    bool blurred_ = false;
    int read_rows_ = 0;
    std::vector<std::uint8_t> ready_; // rows ready, from ready_first_ on
    size_t ready_first_ = 0;
    int rows_out_ = 0; // rows that came out so far (ready or taken)
};

// Draws `state` with TiledRender straight through, into a PNG carrying `state_json`
// (mjrender), or into an image (tests).
Result<void> render_png(Renderer& renderer, const ViewState& state, const TiledOptions& options,
                        const std::filesystem::path& path, std::string_view state_json,
                        std::string* note = nullptr);
Result<Image> render_tiled(Renderer& renderer, const ViewState& state, const TiledOptions& options);

} // namespace mj
