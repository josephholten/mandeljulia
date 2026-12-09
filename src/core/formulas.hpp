#pragma once

// CPU reference ("oracle") for the shaders, in double precision. It mirrors the shader
// arithmetic step for step, so GPU results can be checked against it, and it states the
// mathematics in one readable place.

#include "core/so4.hpp"
#include "core/state.hpp"

namespace mj {

struct Escape {
    int iterations = 0; // steps taken
    double r2 = 0.0;    // |z|^2 after the last step
    bool escaped = false;

    // Continuous escape count n + 1 - log2(ln|z_n|) (shader: slice2d.frag). Only if escaped.
    double smooth() const;
};

// Orbit of z0 under z -> z^2 + c, for the world point p = (Re z0, Im z0, Re c, Im c).
// Stops once |z| > bailout or after max_iterations steps.
Escape escape_complex_pair(const Vec4& p, int max_iterations, double bailout);

// The world point at the centre of pixel (x, y) of a width x height image, x right and y down
// from the top row, as in a PNG. Matches the fragment shader's gl_FragCoord mapping.
Vec4 pixel_point(const Frame& frame, int width, int height, int x, int y);

} // namespace mj
