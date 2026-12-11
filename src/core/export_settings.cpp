#include "core/export_settings.hpp"

#include <algorithm>
#include <cmath>

namespace mj {

ImageFrame frame_image(int window_width, int window_height, int width, int height,
                       Framing framing) {
    const double w = std::max(window_width, 1), h = std::max(window_height, 1);
    // The view scaled to touch the image's sides (fit) or to cover it (fill), centred.
    const double sx = width / w, sy = height / h;
    const double s = framing == Framing::fit ? std::min(sx, sy) : std::max(sx, sy);
    ImageFrame frame{w * s, h * s, 0.0, 0.0};
    frame.x = 0.5 * (frame.view_width - width);
    frame.y = 0.5 * (frame.view_height - height);
    return frame;
}

ImageFrame supersampled(const ImageFrame& frame, int supersample) {
    const double k = supersample;
    return {k * frame.view_width, k * frame.view_height, k * frame.x, k * frame.y};
}

std::pair<int, int> scaled_size(int window_width, int window_height, double scale) {
    const auto side = [&](int n) {
        return std::max(1, static_cast<int>(std::lround(std::max(n, 1) * scale)));
    };
    return {side(window_width), side(window_height)};
}

ExportQuality ExportQuality::jan() {
    return {5000, 5000, 0.0005, 1000};
}

ViewState with_quality(ViewState state, const ExportQuality& quality) {
    // The ranges of the fields (core/state_fields.hpp).
    if (quality.iterations) state.max_iterations = std::clamp(*quality.iterations, 1, 100'000'000);
    if (quality.max_steps) state.raymarch.max_steps = std::clamp(*quality.max_steps, 1, 1'000'000);
    if (quality.step) state.raymarch.step = std::clamp(*quality.step, 1e-9, 10.0);
    if (quality.shadow_steps)
        state.raymarch.shadow_steps = std::clamp(*quality.shadow_steps, 1, 100'000);
    return state;
}

} // namespace mj
