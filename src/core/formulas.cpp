#include "core/formulas.hpp"

#include <cmath>

namespace mj {

double Escape::smooth() const {
    return iterations + 1.0 - std::log2(0.5 * std::log(r2));
}

Escape escape_complex_pair(const Vec4& p, int max_iterations, double bailout) {
    const double bailout2 = bailout * bailout;
    double x = p[0], y = p[1];
    const double cx = p[2], cy = p[3];
    Escape e;
    e.r2 = x * x + y * y;
    for (; e.iterations < max_iterations && e.r2 <= bailout2; ++e.iterations) {
        const double next_x = x * x - y * y + cx;
        y = 2.0 * x * y + cy;
        x = next_x;
        e.r2 = x * x + y * y;
    }
    e.escaped = e.r2 > bailout2;
    return e;
}

Vec4 pixel_point(const Frame& frame, int width, int height, int x, int y) {
    const double u = (2.0 * (x + 0.5) - width) / height;
    const double v = (height - 2.0 * (y + 0.5)) / height;
    return frame.origin + (frame.scale * u) * frame.axes[0] + (frame.scale * v) * frame.axes[1];
}

} // namespace mj
