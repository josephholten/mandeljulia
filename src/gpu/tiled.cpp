#include "gpu/tiled.hpp"

#include "core/compat.hpp"
#include "core/perturbation.hpp"
#include "gpu/bloom.hpp"
#include "gpu/function_renderer.hpp"
#include "gpu/offscreen.hpp"

#include <algorithm>
#include <cmath>

namespace mj {
namespace {

// The first part, before anything has been timed, has this many pixels per side; later ones
// at most k_max_tile (or the GPU's maximum texture size).
constexpr int k_first_part = 64;
#ifdef __EMSCRIPTEN__
constexpr int k_max_tile = 1024;
#else
constexpr int k_max_tile = 2048;
#endif
// Supersampled pixels per side at most: the shaders take positions as floats, which still
// resolve 1/64 of a pixel there.
constexpr int k_max_side = 1 << 17;
// Rows waiting to be taken stop the drawing once they hold this many bytes.
constexpr double k_max_ready_bytes = 16e6;

GLint max_texture_size() {
    GLint size = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &size);
    return size;
}

// A framebuffer with one colour texture and a depth buffer if asked for.
class Target {
public:
    Target(int width, int height, GLenum internal_format, GLenum format, GLenum type,
           bool with_depth) {
        glGenTextures(1, &texture_);
        glBindTexture(GL_TEXTURE_2D, texture_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); // read by bloom
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(internal_format), width, height, 0,
                     format, type, nullptr);
        glBindTexture(GL_TEXTURE_2D, 0);
        glGenFramebuffers(1, &framebuffer_);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture_, 0);
        if (with_depth) {
            glGenRenderbuffers(1, &depth_);
            glBindRenderbuffer(GL_RENDERBUFFER, depth_);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_);
        }
        complete_ = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    Target(const Target&) = delete;
    Target& operator=(const Target&) = delete;
    ~Target() {
        glDeleteFramebuffers(1, &framebuffer_);
        glDeleteTextures(1, &texture_);
        if (depth_) glDeleteRenderbuffers(1, &depth_);
    }
    bool complete() const { return complete_; }
    GLuint texture() const { return texture_; }
    void bind() const { glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_); }

private:
    GLuint texture_ = 0, framebuffer_ = 0, depth_ = 0;
    bool complete_ = false;
};

// Reads width x height pixels at (0, y) of the bound framebuffer, rows top to bottom.
Image read_pixels(int y, int width, int height) {
    Image image{width, height, std::vector<std::uint8_t>(4 * static_cast<size_t>(width) * height)};
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, image.rgba.data());
    const size_t row = 4 * static_cast<size_t>(width);
    for (int r = 0; r < height / 2; ++r)
        std::swap_ranges(image.rgba.begin() + static_cast<std::ptrdiff_t>(r * row),
                         image.rgba.begin() + static_cast<std::ptrdiff_t>((r + 1) * row),
                         image.rgba.begin() + static_cast<std::ptrdiff_t>((height - 1 - r) * row));
    return image;
}

Result<void> gl_ok(std::string_view what) {
    if (const GLenum error = glGetError(); error != GL_NO_ERROR)
        return mj::unexpected(Error{mj::format("GL error 0x{:x} while {}", error, what)});
    return {};
}

double seconds_since(TiledRender::Clock::time_point start) {
    return std::chrono::duration<double>(TiledRender::Clock::now() - start).count();
}

} // namespace

struct TiledRender::Targets {
    std::unique_ptr<Target> tile;   // a part of the image, max_tile_ per side, RGBA8
    std::unique_ptr<Target> image;  // with bloom: the whole image, RGBA16F
    std::unique_ptr<Target> output; // and with its bloom, RGBA8
    Bloom bloom;
};

TiledRender::~TiledRender() = default;

Result<std::unique_ptr<TiledRender>> TiledRender::create(const ViewState& state,
                                                         const TiledOptions& options) {
    const int w = options.width, h = options.height, ss = options.supersample;
    if (w < 1 || h < 1 || ss < 1 || static_cast<double>(w) * ss > k_max_side ||
        static_cast<double>(h) * ss > k_max_side)
        return mj::unexpected(Error{mj::format(
            "image size {}x{} at {}x{} supersampling not supported (up to {} pixels per side "
            "with supersampling)",
            w, h, ss, ss, k_max_side)});
    std::unique_ptr<TiledRender> tiled(new TiledRender);
    TiledRender& t = *tiled;
    t.state_ = state;
    t.options_ = options;
    t.ss_width_ = w * ss;
    t.ss_height_ = h * ss;
    t.frame_ = supersampled(options.frame.value_or(ImageFrame{static_cast<double>(w),
                                                              static_cast<double>(h), 0.0, 0.0}),
                            ss);
    t.targets_ = std::make_unique<Targets>();
    const GLint max_size = max_texture_size();
    const bool depth = needs_depth(state);
    if (uses_bloom(state)) {
        const double pixels = static_cast<double>(t.ss_width_) * t.ss_height_;
        if (pixels <= k_max_bloom_pixels && t.ss_width_ <= max_size && t.ss_height_ <= max_size) {
            t.targets_->image = std::make_unique<Target>(t.ss_width_, t.ss_height_, GL_RGBA16F,
                                                         GL_RGBA, GL_HALF_FLOAT, depth);
            t.targets_->output = std::make_unique<Target>(t.ss_width_, t.ss_height_, GL_RGBA8,
                                                          GL_RGBA, GL_UNSIGNED_BYTE, false);
            t.whole_ = t.targets_->image->complete() && t.targets_->output->complete();
            if (!t.whole_) {
                t.targets_->image.reset();
                t.targets_->output.reset();
                t.note_ = "bloom left out: no half-float render targets";
            }
        } else {
            t.note_ = mj::format("bloom left out: it blurs the whole image, which must fit on "
                                 "the GPU at once (at most {:.0f} megapixels with "
                                 "supersampling, {} per side); this one has {:.0f}",
                                 k_max_bloom_pixels / 1e6, max_size, pixels / 1e6);
        }
        if (!t.whole_) t.state_.atmosphere.bloom = false;
    }
    if (!t.whole_) {
        t.max_tile_ = std::min<int>(max_size, k_max_tile);
        if (options.max_part > 0) t.max_tile_ = std::min(t.max_tile_, options.max_part);
        t.max_tile_ = std::max(t.max_tile_ / ss * ss, ss);
        t.targets_->tile = std::make_unique<Target>(t.max_tile_, t.max_tile_, GL_RGBA8, GL_RGBA,
                                                    GL_UNSIGNED_BYTE, depth);
        if (!t.targets_->tile->complete())
            return mj::unexpected(Error{"offscreen framebuffer incomplete"});
    }
    if (auto ok = gl_ok("making the targets"); !ok) return mj::unexpected(ok.error());
    return tiled;
}

double TiledRender::part_pixels() const {
    const double most = whole_ ? static_cast<double>(ss_width_) * ss_height_
                               : static_cast<double>(max_tile_) * max_tile_;
    if (seconds_per_pixel_ <= 0.0) return std::min<double>(k_first_part * k_first_part, most);
    return std::clamp(options_.part_seconds / seconds_per_pixel_, 1.0, most);
}

void TiledRender::timed(double seconds, double pixels) {
    const double rate = seconds / std::max(pixels, 1.0);
    seconds_per_pixel_ = seconds_per_pixel_ > 0.0 ? 0.5 * (seconds_per_pixel_ + rate) : rate;
}

Result<void> TiledRender::draw_tile(Renderer& renderer) {
    const int w = options_.width, h = options_.height, ss = options_.supersample;
    const int most = max_tile_ / ss; // image pixels per side of a part
    const double pixels = part_pixels() / (ss * ss);
    if (band_rows_ == 0) { // a new band: as tall as a square part, at most
        band_rows_ = std::clamp(static_cast<int>(std::sqrt(pixels)), 1, most);
        band_rows_ = std::min(band_rows_, h - band_top_);
        band_.assign(4 * static_cast<size_t>(w) * band_rows_, 0);
    }
    const int columns =
        std::min(std::clamp(static_cast<int>(pixels / band_rows_), 1, most), w - column_);
    const int x = column_ * ss, y = (h - band_top_ - band_rows_) * ss; // from the bottom left
    const int tile_width = columns * ss, tile_height = band_rows_ * ss;

    const auto start = Clock::now();
    targets_->tile->bind();
    Renderer::DrawOptions options;
    options.region = Renderer::DrawOptions::Region{
        frame_.view_width,
        frame_.view_height,
        frame_.x + x,
        frame_.y + y,
        {frame_.x, frame_.y, frame_.x + ss_width_, frame_.y + ss_height_}};
    renderer.draw(state_, tile_width, tile_height, options);
    if (renderer.last_draw_empty())
        return mj::unexpected(Error{"the shaders for this view are not built yet"});
    if (use_perturbation(state_) && renderer.last_draw_mode() != DrawMode::perturbation)
        return mj::unexpected(Error{"no reference orbit for this deep view"});
    const Image part = downsample(read_pixels(0, tile_width, tile_height), ss);
    if (auto ok = gl_ok("drawing a tile"); !ok) return ok;
    timed(seconds_since(start), static_cast<double>(tile_width) * tile_height);

    const size_t stride = 4 * static_cast<size_t>(w),
                 part_stride = 4 * static_cast<size_t>(columns);
    for (int r = 0; r < band_rows_; ++r)
        std::copy_n(part.rgba.begin() + static_cast<std::ptrdiff_t>(r * part_stride), part_stride,
                    band_.begin() + static_cast<std::ptrdiff_t>(r * stride + 4 * column_));
    column_ += columns;
    if (column_ == w) { // the band is complete
        ready_.insert(ready_.end(), band_.begin(), band_.end());
        rows_out_ += band_rows_;
        band_top_ += band_rows_;
        band_rows_ = 0;
        column_ = 0;
    }
    return {};
}

Result<void> TiledRender::draw_rows(Renderer& renderer) {
    const int rows =
        std::clamp(static_cast<int>(part_pixels() / ss_width_), 1, ss_height_ - drawn_rows_);
    const auto start = Clock::now();
    targets_->image->bind();
    Renderer::DrawOptions options;
    options.clear = drawn_rows_ == 0; // the rows drawn before stay
    options.row_begin = drawn_rows_;
    options.row_end = drawn_rows_ + rows;
    options.region = Renderer::DrawOptions::Region{
        frame_.view_width,
        frame_.view_height,
        frame_.x,
        frame_.y,
        {frame_.x, frame_.y, frame_.x + ss_width_, frame_.y + ss_height_}};
    renderer.draw(state_, ss_width_, ss_height_, options);
    if (renderer.last_draw_empty())
        return mj::unexpected(Error{"the shaders for this view are not built yet"});
    glFinish(); // to time it
    if (auto ok = gl_ok("drawing rows"); !ok) return ok;
    timed(seconds_since(start), static_cast<double>(ss_width_) * rows);
    drawn_rows_ += rows;
    return {};
}

Result<void> TiledRender::blur(Renderer& renderer) {
    const Atmosphere& atmosphere = state_.atmosphere;
    if (!targets_->bloom.update(renderer, targets_->image->texture(), ss_width_, ss_height_,
                                atmosphere))
        note_ = "bloom left out: its passes could not run";
    targets_->output->bind();
    targets_->bloom.present(renderer, targets_->image->texture(), ss_width_, ss_height_,
                            atmosphere);
    blurred_ = true;
    targets_->image.reset(); // no longer needed
    return gl_ok("blurring");
}

Result<void> TiledRender::read_rows() {
    const int h = options_.height, ss = options_.supersample;
    // Bands of a few megabytes.
    const int rows = std::clamp(static_cast<int>(4e6 / (4.0 * ss_width_ * ss)), 1, h - read_rows_);
    targets_->output->bind();
    const Image band =
        downsample(read_pixels((h - read_rows_ - rows) * ss, ss_width_, rows * ss), ss);
    if (auto ok = gl_ok("reading the image"); !ok) return ok;
    ready_.insert(ready_.end(), band.rgba.begin(), band.rgba.end());
    read_rows_ += rows;
    rows_out_ += rows;
    return {};
}

Result<bool> TiledRender::step(Renderer& renderer, Clock::time_point deadline) {
    GLint previous = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous);
    const double max_ready_rows = std::max(1.0, k_max_ready_bytes / (4.0 * options_.width));
    Result<void> ok;
    do {
        if (rows_out_ == options_.height || rows_ready() >= max_ready_rows) break;
        ok = !whole_                    ? draw_tile(renderer)
             : drawn_rows_ < ss_height_ ? draw_rows(renderer)
             : !blurred_                ? blur(renderer)
                                        : read_rows();
    } while (ok && Clock::now() < deadline);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previous));
    if (!ok) return mj::unexpected(ok.error());
    return rows_out_ == options_.height;
}

std::span<const std::uint8_t> TiledRender::rows() const {
    return std::span<const std::uint8_t>(ready_).subspan(ready_first_);
}

int TiledRender::rows_ready() const {
    return static_cast<int>((ready_.size() - ready_first_) /
                            (4 * static_cast<size_t>(options_.width)));
}

void TiledRender::take(int rows) {
    ready_first_ += 4 * static_cast<size_t>(options_.width) * std::clamp(rows, 0, rows_ready());
    if (ready_first_ == ready_.size()) {
        ready_.clear();
        ready_first_ = 0;
    } else if (ready_first_ > ready_.size() / 2) {
        ready_.erase(ready_.begin(), ready_.begin() + static_cast<std::ptrdiff_t>(ready_first_));
        ready_first_ = 0;
    }
}

bool TiledRender::finished() const {
    return rows_out_ == options_.height && rows_ready() == 0;
}

double TiledRender::progress() const {
    const double w = options_.width, h = options_.height;
    if (whole_) // drawing is most of the work
        return 0.9 * drawn_rows_ / ss_height_ + 0.1 * read_rows_ / h;
    return (band_top_ * w + column_ * static_cast<double>(band_rows_)) / (w * h);
}

Result<void> render_png(Renderer& renderer, const ViewState& state, const TiledOptions& options,
                        const std::filesystem::path& path, std::string_view state_json,
                        std::string* note) {
    auto tiled = TiledRender::create(state, options);
    if (!tiled) return mj::unexpected(tiled.error());
    renderer.prepare((*tiled)->state()); // without bloom, if it is left out
    if (std::string error = renderer.wait_for_shaders(); !error.empty())
        return mj::unexpected(Error{error});
    prepare_reference(renderer, state);
    if (note) *note = (*tiled)->note();
    auto writer = PngWriter::create(path, options.width, options.height, state_json);
    if (!writer) return mj::unexpected(writer.error());
    Result<void> ok;
    while (ok && !(*tiled)->finished()) {
        auto stepped = (*tiled)->step(renderer, TiledRender::Clock::now());
        if (!stepped) ok = mj::unexpected(stepped.error());
        if (ok) ok = (*writer)->write_rows((*tiled)->rows());
        (*tiled)->take((*tiled)->rows_ready());
    }
    if (ok) ok = (*writer)->finish();
    if (!ok) {
        writer->reset();
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
    return ok;
}

Result<Image> render_tiled(Renderer& renderer, const ViewState& state,
                           const TiledOptions& options) {
    auto tiled = TiledRender::create(state, options);
    if (!tiled) return mj::unexpected(tiled.error());
    renderer.prepare((*tiled)->state()); // without bloom, if it is left out
    if (std::string error = renderer.wait_for_shaders(); !error.empty())
        return mj::unexpected(Error{error});
    prepare_reference(renderer, state);
    Image image{options.width, options.height, {}};
    while (!(*tiled)->finished()) {
        auto stepped = (*tiled)->step(renderer, TiledRender::Clock::now());
        if (!stepped) return mj::unexpected(stepped.error());
        const auto rows = (*tiled)->rows();
        image.rgba.insert(image.rgba.end(), rows.begin(), rows.end());
        (*tiled)->take((*tiled)->rows_ready());
    }
    return image;
}

} // namespace mj
