#pragma once

// The viewer's progressive anti-aliasing, as in Jan's MandelJulia: while the view rests, each
// frame adds one sample per pixel, jittered by a Halton(2, 3) offset, to a running mean in a
// half-float texture, up to k_max_samples; any change to the image restarts it. Once the
// mean is complete the fractal is not drawn again, only copied, so a resting view costs
// almost nothing.
//
// The mean may have fewer pixels than the window (adaptive resolution in the viewer); it is
// then stretched over it, filtered. A sample may also be drawn in slices of rows over several
// frames, so that a slow one does not hold up input; the mean then shows the new sample's
// rows next to the previous mean's. When the resolution changes, the new mean starts as the
// old one stretched, until the first sample has covered it. Bloom (gpu/bloom) blurs the mean
// after each sample and is added when it is shown.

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

    // Draws `state` into the current framebuffer (width x height pixels): more of the next
    // sample if the mean is not complete, at `scale` times the resolution, then the mean.
    // `slice` is the share of the sample's rows to draw at most, continuing where the last
    // call stopped (1: the rest of it). Returns whether it drew the fractal. `preview` (the
    // view moves) draws 3D samples without bisection (Renderer::DrawOptions::preview); the mean
    // restarts when it changes. Falls back to drawing directly at full resolution if
    // half-float render targets are not available.
    bool draw(Renderer& renderer, const ViewState& state, int width, int height, double scale = 1.0,
              bool preview = false, double slice = 1.0);
    int samples() const { return samples_; } // complete ones
    // Holding, a resting view gets no samples beyond its first (while an export draws).
    void hold(bool on) { hold_ = on; }
    // The share of the next sample drawn so far, and the share of a sample the last draw()
    // drew (0 if none).
    double progress() const { return height_ > 0 ? static_cast<double>(row_) / height_ : 0.0; }
    double drawn() const { return drawn_; }

private:
    bool resize(int width, int height);
    void attach_depth(); // to the bound framebuffer_, at its size

    GLuint texture_ = 0, framebuffer_ = 0;
    GLuint depth_ = 0; // a depth buffer, created when a view needs one (the function mesh)
    int width_ = 0, height_ = 0;
    int depth_width_ = 0, depth_height_ = 0;
    bool complete_ = false;
    int samples_ = 0;
    int row_ = 0; // the next sample's rows below this one are drawn
    bool hold_ = false;
    double drawn_ = 0.0; // see drawn()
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
