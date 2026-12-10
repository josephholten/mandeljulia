#include "gpu/offscreen.hpp"

#include "gpu/function_renderer.hpp"

#include <algorithm>
#include <format>

namespace mj {
namespace {

// A framebuffer with one colour texture, and a depth buffer if asked for, bound while alive.
class Target {
public:
    Target(int width, int height, GLenum internal_format, GLenum format, GLenum type,
           bool with_depth = false) {
        glGenTextures(1, &texture_);
        glBindTexture(GL_TEXTURE_2D, texture_);
        glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(internal_format), width, height, 0,
                     format, type, nullptr);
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
    }
    Target(const Target&) = delete;
    Target& operator=(const Target&) = delete;
    ~Target() {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &framebuffer_);
        glDeleteTextures(1, &texture_);
        if (depth_) glDeleteRenderbuffers(1, &depth_);
    }
    bool complete() const { return complete_; }

private:
    GLuint texture_ = 0, framebuffer_ = 0, depth_ = 0;
    bool complete_ = false;
};

Result<void> check_size(int width, int height) {
    GLint max_size = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_size);
    if (width < 1 || height < 1 || width > max_size || height > max_size)
        return std::unexpected(Error{std::format(
            "image size {}x{} not supported (1 to {} per side)", width, height, max_size)});
    return {};
}

Result<void> draw(Renderer& renderer, const ViewState& state, int width, int height) {
    renderer.prepare(state);
    if (std::string error = renderer.wait_for_shaders(); !error.empty())
        return std::unexpected(Error{error});
    prepare_reference(renderer, state);
    renderer.draw(state, width, height);
    if (GLenum error = glGetError(); error != GL_NO_ERROR)
        return std::unexpected(Error{std::format("GL error 0x{:x} while rendering", error)});
    return {};
}

// glReadPixels returns rows bottom to top.
template <class T> void flip_rows(std::vector<T>& pixels, size_t row_length, int height) {
    for (int y = 0; y < height / 2; ++y)
        std::swap_ranges(pixels.begin() + static_cast<std::ptrdiff_t>(y * row_length),
                         pixels.begin() + static_cast<std::ptrdiff_t>((y + 1) * row_length),
                         pixels.begin() +
                             static_cast<std::ptrdiff_t>((height - 1 - y) * row_length));
}

} // namespace

double prepare_reference(Renderer& renderer, const ViewState& state) {
    if (!use_perturbation(state)) return 0.0;
    if (renderer.reference() && reference_fit(*renderer.reference(), state) == ReferenceFit::exact)
        return 0.0;
    auto reference = std::make_shared<const ReferenceOrbit>(compute_reference(state));
    renderer.set_reference(reference);
    return reference->seconds;
}

Result<Image> render_image(Renderer& renderer, const ViewState& state, int width, int height,
                           int supersample) {
    const int w = width * supersample, h = height * supersample;
    if (auto ok = check_size(w, h); !ok) return std::unexpected(ok.error());
    Target target(w, h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, needs_depth(state));
    if (!target.complete()) return std::unexpected(Error{"offscreen framebuffer incomplete"});
    if (auto ok = draw(renderer, state, w, h); !ok) return std::unexpected(ok.error());

    Image image{w, h, std::vector<std::uint8_t>(4 * static_cast<size_t>(w) * h)};
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, image.rgba.data());
    flip_rows(image.rgba, 4 * static_cast<size_t>(w), h);
    return downsample(image, supersample);
}

Result<std::vector<double>> time_frames(Renderer& renderer, const ViewState& state, int width,
                                        int height, int frames, int warmup) {
    if (auto ok = check_size(width, height); !ok) return std::unexpected(ok.error());
    Target target(width, height, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, needs_depth(state));
    if (!target.complete()) return std::unexpected(Error{"offscreen framebuffer incomplete"});
    prepare_reference(renderer, state);
    for (int i = 0; i < warmup; ++i)
        if (auto ok = draw(renderer, state, width, height); !ok) return std::unexpected(ok.error());
    glFinish();

#ifdef __EMSCRIPTEN__
    (void)frames;
    return std::unexpected(Error{"no GPU timer queries in WebGL"});
#else
    GLuint query = 0;
    glGenQueries(1, &query);
    std::vector<double> milliseconds;
    for (int i = 0; i < frames; ++i) {
        glBeginQuery(GL_TIME_ELAPSED, query);
        renderer.draw(state, width, height);
        glEndQuery(GL_TIME_ELAPSED);
        GLuint64 nanoseconds = 0;
        glGetQueryObjectui64v(query, GL_QUERY_RESULT, &nanoseconds); // waits for the GPU
        milliseconds.push_back(static_cast<double>(nanoseconds) * 1e-6);
    }
    glDeleteQueries(1, &query);
    if (GLenum error = glGetError(); error != GL_NO_ERROR)
        return std::unexpected(Error{std::format("GL error 0x{:x} while timing", error)});
    return milliseconds;
#endif
}

Result<std::vector<float>> render_values(Renderer& renderer, const ViewState& state, int width,
                                         int height) {
    if (auto ok = check_size(width, height); !ok) return std::unexpected(ok.error());
    Target target(width, height, GL_RGBA32F, GL_RGBA, GL_FLOAT, needs_depth(state));
    if (!target.complete()) return std::unexpected(Error{"RGBA32F framebuffer incomplete"});
    if (auto ok = draw(renderer, state, width, height); !ok) return std::unexpected(ok.error());

    std::vector<float> values(4 * static_cast<size_t>(width) * height);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_FLOAT, values.data());
    flip_rows(values, 4 * static_cast<size_t>(width), height);
    return values;
}

} // namespace mj
