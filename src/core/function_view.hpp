#pragma once

// The complex function view (ViewState::formula == Formula::surface): a parametric surface
//   u -> (z(u), w(u)) in C^2 = R^4,   world point (Re z, Im z, t1, t2),
// u in a rectangle of C, where (t1, t2) are the `target` coordinates of w. The graph of f is
// z = "u", w = "f(u)". Expressions are core/expression.hpp's.
//
// 3D (slice 3): the surface is projected along frame axis 3 and drawn as a mesh with the
// perspective camera of the 3D view; the dropped coordinate is
//   s = <p - origin, axes[3]>,
// which can colour the surface and select the slice band. 2D: a phase portrait of w over the
// u-plane, u = (<origin, axes[0]>, <origin, axes[1]>) + scale * (screen x, screen y), screen
// coordinates in [-1, 1] vertically, so panning and zooming work as in the fractal view.

#include "core/so4.hpp"

#include <string>

namespace mj {

enum class FunctionTarget {
    cartesian, // (Re w, Im w)
    polar,     // (|w|, arg w)
    log_polar, // (log |w|, arg w): with axes (Re z, Im z, log |w|) the analytic landscape
};

enum class FunctionColor {
    phase,  // hue = arg w, an enhanced phase portrait (Wegert)
    fourth, // the dropped view coordinate s (3D; 2D falls back to phase)
};

// Points of the surface by the dropped coordinate s (3D): all; all, with the band
// |s - band_center| <= band_width / 2 lit and the rest dimmed; only the band (Jan's slice
// of the thickened graph).
enum class SliceBand { off, highlight, only };

struct ComplexFunction {
    std::string z = "u";
    std::string w = "u^2";
    Vec4 domain{-2.0, 2.0, -2.0, 2.0}; // u: re_min, re_max, im_min, im_max
    int resolution = 512;              // grid cells along the longer side of the domain
    FunctionTarget target = FunctionTarget::cartesian;
    // Clamps the target coordinates (Re w, Im w), |w| or log |w| to [-clip, clip]; the angle
    // is never clipped. 0: off. Flattens the spikes at poles.
    double clip = 0.0;
    FunctionColor color = FunctionColor::phase;
    bool modulus_bands = true; // brightness bands, one per doubling of |w|
    int phase_bands = 0;       // brightness bands around the colour circle (0: none)
    SliceBand band = SliceBand::off;
    double band_center = 0.0;
    double band_width = 0.1;

    bool operator==(const ComplexFunction&) const = default;
};

} // namespace mj
