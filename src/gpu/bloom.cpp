#include "gpu/bloom.hpp"

#include <algorithm>
#include <cmath>

namespace mj {
namespace {

constexpr int k_down = program_index("bloom_down"), k_up = program_index("bloom_up"),
              k_present = program_index("bloom_present");
static_assert(k_down >= 0 && k_up >= 0 && k_present >= 0);

constexpr int k_max_levels = 12;

float inverse(int n) {
    return 1.0f / static_cast<float>(n);
}

} // namespace

bool uses_bloom(const ViewState& state) {
    return state.slice_dim == 3 && state.atmosphere.bloom && state.atmosphere.bloom_strength > 0.0;
}

Bloom::~Bloom() {
    for (const Level& level : levels_) {
        glDeleteFramebuffers(1, &level.framebuffer);
        glDeleteTextures(1, &level.texture);
    }
}

bool Bloom::resize(int width, int height) {
    if (width == width_ && height == height_ && !levels_.empty()) return complete_;
    for (const Level& level : levels_) {
        glDeleteFramebuffers(1, &level.framebuffer);
        glDeleteTextures(1, &level.texture);
    }
    levels_.clear();
    width_ = width;
    height_ = height;
    complete_ = true;
    int w = width, h = height;
    while (static_cast<int>(levels_.size()) < k_max_levels) {
        w = (w + 1) / 2;
        h = (h + 1) / 2;
        if (std::min(w, h) < 2 && !levels_.empty()) break;
        Level level{0, 0, w, h};
        glGenTextures(1, &level.texture);
        glBindTexture(GL_TEXTURE_2D, level.texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
        glGenFramebuffers(1, &level.framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, level.framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, level.texture,
                               0);
        complete_ =
            complete_ && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        levels_.push_back(level);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    return complete_;
}

bool Bloom::update(const Renderer& renderer, GLuint image, int width, int height,
                   const Atmosphere& atmosphere) {
    valid_ = false;
    const GLuint down = renderer.program(k_down), up = renderer.program(k_up);
    if (!down || !up || !renderer.program(k_present)) return false;
    GLint previous = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous);
    if (!resize(width, height)) {
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previous));
        return false;
    }
    // Level k is blurred over about 2^(k + 1) pixels: as many levels as reach the radius,
    // the coarsest weighted by how far into it the radius goes, so the look changes smoothly.
    const double span = std::log2(std::max(atmosphere.bloom_radius * height, 2.0));
    const int count =
        std::clamp(static_cast<int>(std::ceil(span)), 1, static_cast<int>(levels_.size()));
    const float coarsest =
        count == 1 ? 1.0f : static_cast<float>(std::clamp(span - (count - 1), 0.05, 1.0));
    total_weight_ = static_cast<float>(count - 1) + coarsest;
    const float threshold = static_cast<float>(atmosphere.bloom_threshold);

    glDisable(GL_BLEND);
    glActiveTexture(GL_TEXTURE0);
    glUseProgram(down);
    glUniform1i(renderer.location(k_down, Renderer::u_image), 0);
    GLuint source = image;
    int source_width = width, source_height = height;
    for (int k = 0; k < count; ++k) {
        const Level& level = levels_[k];
        glBindFramebuffer(GL_FRAMEBUFFER, level.framebuffer);
        glViewport(0, 0, level.width, level.height);
        glBindTexture(GL_TEXTURE_2D, source);
        glUniform2f(renderer.location(k_down, Renderer::u_resolution),
                    static_cast<float>(level.width), static_cast<float>(level.height));
        glUniform2f(renderer.location(k_down, Renderer::u_texel), inverse(source_width),
                    inverse(source_height));
        glUniform4f(renderer.location(k_down, Renderer::u_bloom), threshold, 0.5f * threshold, 0.0f,
                    k == 0 ? 1.0f : 0.0f);
        renderer.draw_fullscreen();
        source = level.texture;
        source_width = level.width;
        source_height = level.height;
    }

    glUseProgram(up);
    glUniform1i(renderer.location(k_up, Renderer::u_image), 0);
    glEnable(GL_BLEND);
    for (int k = count - 2; k >= 0; --k) {
        const Level& level = levels_[k];
        const Level& below = levels_[k + 1];
        if (k == count - 2) {
            glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE);
            glBlendColor(0.0f, 0.0f, 0.0f, coarsest);
        } else {
            glBlendFunc(GL_ONE, GL_ONE);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, level.framebuffer);
        glViewport(0, 0, level.width, level.height);
        glBindTexture(GL_TEXTURE_2D, below.texture);
        glUniform2f(renderer.location(k_up, Renderer::u_resolution),
                    static_cast<float>(level.width), static_cast<float>(level.height));
        glUniform2f(renderer.location(k_up, Renderer::u_texel), inverse(below.width),
                    inverse(below.height));
        renderer.draw_fullscreen();
    }
    glDisable(GL_BLEND);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previous));
    valid_ = true;
    return true;
}

void Bloom::present(Renderer& renderer, GLuint image, int width, int height,
                    const Atmosphere& atmosphere) const {
    const GLuint program = renderer.program(k_present);
    if (!valid_ || !program) {
        renderer.present(image, width, height);
        return;
    }
    const Level& finest = levels_[0];
    glViewport(0, 0, width, height);
    glUseProgram(program);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, finest.texture);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, image);
    glUniform1i(renderer.location(k_present, Renderer::u_image), 0);
    glUniform1i(renderer.location(k_present, Renderer::u_bloom_image), 1);
    glUniform2f(renderer.location(k_present, Renderer::u_resolution), static_cast<float>(width),
                static_cast<float>(height));
    glUniform2f(renderer.location(k_present, Renderer::u_texel), inverse(finest.width),
                inverse(finest.height));
    glUniform4f(renderer.location(k_present, Renderer::u_bloom), 0.0f, 0.0f,
                static_cast<float>(atmosphere.bloom_strength) / total_weight_, 0.0f);
    renderer.draw_fullscreen();
}

} // namespace mj
