#include "gpu/accumulator.hpp"

#include "gpu/function_renderer.hpp"

#include <algorithm>
#include <cmath>

namespace mj {
namespace {

// The radical inverse of i in `base`: the Halton sequence, evenly spread in [0, 1).
float halton(int i, int base) {
    float f = 1.0f, r = 0.0f;
    for (; i > 0; i /= base) {
        f /= static_cast<float>(base);
        r += f * static_cast<float>(i % base);
    }
    return r;
}

} // namespace

Accumulator::~Accumulator() {
    if (framebuffer_) glDeleteFramebuffers(1, &framebuffer_);
    if (texture_) glDeleteTextures(1, &texture_);
    if (depth_) glDeleteRenderbuffers(1, &depth_);
}

void Accumulator::attach_depth() {
    if (depth_ && depth_width_ == width_ && depth_height_ == height_) return;
    if (!depth_) glGenRenderbuffers(1, &depth_);
    depth_width_ = width_;
    depth_height_ = height_;
    glBindRenderbuffer(GL_RENDERBUFFER, depth_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width_, height_);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_);
}

bool Accumulator::resize(int width, int height) {
    if (width == width_ && height == height_ && texture_) return complete_;
    GLuint texture = 0, framebuffer = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);
    GLint target = 0; // the caller's framebuffer, bound again below
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &target);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    // The old mean, stretched, is shown where the first sample has not been drawn yet.
    if (complete && complete_ && (samples_ > 0 || row_ > 0)) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer_);
        glBlitFramebuffer(0, 0, width_, height_, 0, 0, width, height, GL_COLOR_BUFFER_BIT,
                          GL_LINEAR);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(target));
    if (framebuffer_) glDeleteFramebuffers(1, &framebuffer_);
    if (texture_) glDeleteTextures(1, &texture_);
    texture_ = texture;
    framebuffer_ = framebuffer;
    width_ = width;
    height_ = height;
    depth_width_ = depth_height_ = 0; // attached to the new framebuffer when needed
    samples_ = 0;
    row_ = 0;
    complete_ = complete;
    return complete_;
}

bool Accumulator::draw(Renderer& renderer, const ViewState& state, int window_width,
                       int window_height, double scale, bool preview, double slice) {
    const int width = std::max(1, static_cast<int>(std::lround(window_width * scale)));
    const int height = std::max(1, static_cast<int>(std::lround(window_height * scale)));
    drawn_ = 0.0;
    if (!resize(width, height)) {
        renderer.draw(state, window_width, window_height);
        drawn_ = 1.0;
        return true;
    }
    if (state != state_ || renderer.reference().get() != reference_ ||
        renderer.build_generation() != build_generation_ || preview != preview_) {
        preview_ = preview;
        state_ = state;
        reference_ = renderer.reference().get();
        build_generation_ = renderer.build_generation();
        samples_ = 0;
        row_ = 0;
        bloom_current_ = false;
    }
    const bool drawing = samples_ < k_max_samples && !(hold_ && samples_ > 0 && row_ == 0);
    if (drawing) {
        GLint target = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &target);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
        if (needs_depth(state)) attach_depth(); // only for the views that use it
        // mean_{n+1} = mean_n + (sample - mean_n) / (n + 1); the first sample, at the pixel
        // centre, replaces whatever was there. Every slice of a sample blends with the same
        // weight, jitter and lens sample.
        glEnable(GL_BLEND);
        glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
        glBlendColor(0.0f, 0.0f, 0.0f, 1.0f / static_cast<float>(samples_ + 1));
        // A rest of less than a quarter slice comes along rather than taking a frame alone.
        int rows = std::max(1, static_cast<int>(std::ceil(slice * height)));
        if (height - row_ < rows + rows / 4) rows = height - row_;
        Renderer::DrawOptions options;
        options.clear = false;
        options.lens_first = samples_; // depth of field: one lens sample more per frame
        options.lens_count = 1;
        options.lens_total = k_max_samples;
        options.preview_first = true; // global illumination: sample 0 is drawn cheaply
        options.preview = preview;
        options.row_begin = row_;
        options.row_end = row_ + rows;
        if (samples_ > 0) {
            options.jitter_x = halton(samples_, 2) - 0.5f;
            options.jitter_y = halton(samples_, 3) - 0.5f;
        }
        renderer.draw(state, width, height, options);
        glDisable(GL_BLEND);
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(target));
        // A change of arithmetic (a reference arrived) restarts with the next frame. A draw
        // without a program yet does not count.
        if (!renderer.last_draw_empty()) {
            drawn_ = static_cast<double>(rows) / height;
            if (renderer.last_draw_mode() != mode_) {
                mode_ = renderer.last_draw_mode();
                samples_ = 0;
                row_ = 0;
            } else if ((row_ += rows) == height) {
                row_ = 0;
                ++samples_;
            }
        }
    }
    if (uses_bloom(state)) {
        if (drawing || !bloom_current_)
            bloom_current_ = bloom_.update(renderer, texture_, width, height, state.atmosphere);
        bloom_.present(renderer, texture_, window_width, window_height, state.atmosphere);
        return drawing;
    }
    renderer.present(texture_, window_width, window_height);
    return drawing;
}

} // namespace mj
