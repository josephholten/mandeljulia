#pragma once

// What an image export makes of a view (the viewer's export dialog; mjrender is the command
// line's equivalent): its size, how it frames the view when its shape differs from the
// window's, and quality settings for the export alone. After Jan's high-resolution screenshot
// (MandelJulia.py: SCREENSHOT_* settings, screenshot_layout, screenshot_framing).

#include "core/state.hpp"

#include <optional>
#include <utility>

namespace mj {

// An image of another shape than the window either shows all of the window's view and more
// of the scene beside or above it (fit, Jan's "without cropping": his screenshot widens the
// rays beyond the window's), or fills the image with the middle of the view and leaves out
// what does not fit (fill: cropped).
enum class Framing { fit, fill };

// Where an image lies on the pixel grid of the view: the view's screen spans view_width x
// view_height pixels at the image's resolution, and the image's lower left corner is at
// (x, y) on it. Fit: the view lies within the image, so x or y is negative; fill: the image
// lies within the view. Pixels outside the view continue its rays, as Jan's do.
struct ImageFrame {
    double view_width = 0.0, view_height = 0.0;
    double x = 0.0, y = 0.0;

    bool operator==(const ImageFrame&) const = default;
};

// The frame of a width x height image of a window_width x window_height view.
ImageFrame frame_image(int window_width, int window_height, int width, int height, Framing framing);
// The same at `supersample` times the resolution per axis.
ImageFrame supersampled(const ImageFrame& frame, int supersample);

// The window's size times `scale` (Jan's relative size), rounded, at least 1 x 1.
std::pair<int, int> scaled_size(int window_width, int window_height, double scale);

// Quality for the export only, overriding the view's fields where set: Jan's
// SCREENSHOT_ITERATIONS, SCREENSHOT_MAX_STEPS, SCREENSHOT_STEP_SIZE and
// SCREENSHOT_SHADOW_STEPS. The step is also mj's distance-estimate hit threshold (Jan keeps
// a separate one, DISTANCE_ESTIMATION_HIT_THRESHOLD, which his screenshot leaves alone).
struct ExportQuality {
    std::optional<int> iterations;   // max_iterations (2D and 3D)
    std::optional<int> max_steps;    // raymarch.max_steps
    std::optional<double> step;      // raymarch.step
    std::optional<int> shadow_steps; // raymarch.shadow_steps

    // Jan's defaults: 5000 iterations, 5000 steps, step 0.0005, 1000 shadow steps.
    static ExportQuality jan();
    bool operator==(const ExportQuality&) const = default;
};

// `state` with the overrides, clamped to the ranges the state fields allow.
ViewState with_quality(ViewState state, const ExportQuality& quality);

} // namespace mj
