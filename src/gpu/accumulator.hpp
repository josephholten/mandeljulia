#pragma once

// The viewer's progressive anti-aliasing, as in Jan's MandelJulia: while the view rests, each
// frame adds one sample per pixel, jittered by a Halton(2, 3) offset, to a running mean in a
// half-float texture, up to k_max_samples; any change to the image restarts it. Once the
// mean is complete the fractal is not drawn again, only copied, so a resting view costs
// almost nothing.
//
// The mean may have fewer pixels than the window (adaptive resolution in the viewer); it is
// then stretched over it, filtered. Bloom (gpu/bloom) blurs the mean after each sample and
// is added when it is shown.

#include "gpu/bloom.hpp"
#include "gpu/renderer.hpp"

namespace mj {

class Accumulator {
public:
    static constexpr int k_max_samples = 64;

    Accumulator() = default;
    Accumulator(const Accumulator&) = delete;
    Accumulator& operator=(const Accumulator&) = delete;
    ~Accumulator();

    // Draws `state` into the current framebuffer (width x height pixels): one more sample if
    // the mean is not complete, at `scale` times the resolution, then the mean. Returns
    // whether it drew the fractal. `preview` (the view moves) draws coarser 3D samples
    // (Renderer::DrawOptions::preview); the mean restarts when it changes. Falls back to
    // drawing directly at full resolution if half-float render targets are not available.
    bool draw(Renderer& renderer, const ViewState& state, int width, int height, double scale = 1.0,
              bool preview = false);
    int samples() const { return samples_; }

private:
    bool resize(int width, int height);
    void attach_depth(); // to the bound framebuffer_, at its size

    GLuint texture_ = 0, framebuffer_ = 0;
    GLuint depth_ = 0; // a depth buffer, created when a view needs one (the function mesh)
    int width_ = 0, height_ = 0;
    int depth_width_ = 0, depth_height_ = 0;
    bool complete_ = false;
    int samples_ = 0;
    // What the mean was drawn from; it restarts when any of these changes.
    ViewState state_;
    const ReferenceOrbit* reference_ = nullptr;
    DrawMode mode_ = DrawMode::float32;
    bool preview_ = false; // drawn with Renderer::DrawOptions::preview
    int build_generation_ = -1;
    Bloom bloom_;
    bool bloom_current_ = false; // bloom_ was updated from the current mean
};

} // namespace mj
