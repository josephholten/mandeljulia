#include "core/axes_view.hpp"

#include "core/compat.hpp"
#include "core/coordinates.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace mj {
namespace {

// A point p of the world is drawn at (right . p, up . p), at the depth away . p; hidden . p is
// what the slice leaves out. `forward` is the unit vector the camera looks along.
struct View {
    Vec4 right, up, away, hidden, forward;
};

// As camera_ray in shaders/lens.glsl. Function surfaces are drawn without the lens.
View view_of(const ViewState& state) {
    const Mat4& a = state.frame.axes;
    if (state.formula != Formula::surface) {
        if (state.lens.projection == Projection::isometric) {
            const Vec4 forward = a * Vec4{0.5, 0.5, 0.5, 0.5};
            const double u = 1.0 / std::sqrt(6.0), h = 1.0 / std::sqrt(12.0);
            return {a * Vec4{std::numbers::sqrt2 / 2.0, -std::numbers::sqrt2 / 2.0, 0.0, 0.0},
                    a * Vec4{u, u, -2.0 * u, 0.0}, forward, a * Vec4{h, h, h, -3.0 * h}, forward};
        }
        if (state.lens.projection == Projection::oblique)
            // The rays run along (1/2, 0, 1), so what is farther away shifts to the left.
            return {a[0] - 0.5 * a[2], a[1], a[2], a[3],
                    (1.0 / std::sqrt(1.25)) * (0.5 * a[0] + a[2])};
    }
    return {a[0], a[1], a[2], a[3], a[2]};
}

// The angle between the unit vector `v` and the line of world axis `axis`.
double angle_to_axis(const Vec4& v, size_t axis) {
    double rest = 0.0;
    for (size_t i = 0; i < 4; ++i)
        if (i != axis) rest += v[i] * v[i];
    return std::atan2(std::sqrt(rest), std::abs(v[axis]));
}

} // namespace

double AxisInView::length() const {
    return std::hypot(x, y);
}

double AxisInView::visible() const {
    return std::hypot(x, y, depth);
}

std::array<AxisInView, 4> axes_in_view(const ViewState& state) {
    const View view = view_of(state);
    std::array<AxisInView, 4> axes;
    for (size_t i = 0; i < 4; ++i)
        axes[i] = {static_cast<int>(i), view.right[i], view.up[i], view.away[i], view.hidden[i]};
    std::ranges::stable_sort(axes, std::ranges::greater{}, &AxisInView::depth);
    return axes;
}

Facing facing(const ViewState& state, std::optional<int> previous) {
    const Vec4 forward = view_of(state).forward;
    size_t best = 0;
    for (size_t i = 1; i < 4; ++i)
        if (angle_to_axis(forward, i) < angle_to_axis(forward, best)) best = i;
    if (previous) {
        const auto last = static_cast<size_t>(*previous);
        if (angle_to_axis(forward, last) < angle_to_axis(forward, best) + k_facing_margin)
            best = last;
    }
    return {static_cast<int>(best), forward[best] < 0.0 ? -1.0 : 1.0, angle_to_axis(forward, best)};
}

std::string facing_text(Formula formula, const Facing& facing) {
    const long degrees = std::lround(facing.angle * 180.0 / std::numbers::pi);
    return mj::format("facing {}{}{}", facing.sign < 0.0 ? '-' : '+',
                      axis_label(formula, facing.axis),
                      degrees == 0 ? "" : mj::format(", {}° off", degrees));
}

} // namespace mj
