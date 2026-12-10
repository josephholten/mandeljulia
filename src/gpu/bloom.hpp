#pragma once

// atmosphere.bloom: the bright parts of a finished 3D image bleed into their surroundings.
// What exceeds bloom_threshold (with a soft knee) is blurred by a chain of half-size levels
// (the dual filter of Bjørge 2015: 5 taps down, 8 up), each level adding the blurs of all
// coarser ones, and bloom_strength of that, normalised, is added to the image when it is
// presented. The coarsest level spans bloom_radius of the image height, so the look does
// not depend on the resolution (adaptive resolution, supersampling).
//
// It works on the image as the raymarch shader leaves it, after Jan's camera pipeline: with
// tone mapping off (his default) that is linear and unclamped in a half-float target, so the
// light and the brightest highlights exceed 1; with tone mapping, the threshold applies to
// the tone-mapped values. The levels are RGBA16F render targets, as the viewer's accumulator
// (WebGL 2: EXT_color_buffer_float); without them the image is shown without bloom.

#include "gpu/renderer.hpp"

#include <vector>

namespace mj {

bool uses_bloom(const ViewState& state);

class Bloom {
public:
    Bloom() = default;
    Bloom(const Bloom&) = delete;
    Bloom& operator=(const Bloom&) = delete;
    ~Bloom();

    // Blurs the bright parts of `image` (width x height, linearly filtered) down the chain.
    // Returns false if that is not possible (no half-float targets, programs still building);
    // present() then shows the image alone. Keeps the framebuffer binding.
    bool update(const Renderer& renderer, GLuint image, int width, int height,
                const Atmosphere& atmosphere);
    // Draws `image` plus the last update's bloom into the current framebuffer, stretched over
    // width x height.
    void present(Renderer& renderer, GLuint image, int width, int height,
                 const Atmosphere& atmosphere) const;

private:
    struct Level {
        GLuint texture = 0, framebuffer = 0;
        int width = 0, height = 0;
    };
    bool resize(int width, int height);

    std::vector<Level> levels_; // levels_[k] has the image's size / 2^(k + 1)
    int width_ = 0, height_ = 0;
    bool complete_ = false;
    bool valid_ = false; // update() succeeded
    float total_weight_ = 1.0f;
};

} // namespace mj
