#pragma once

// Deep zoom of the 2D slice by perturbation, CPU side: reference orbits in high precision and
// a double-precision twin of the shader (slice2d_perturb.frag) as its oracle.
//
// The slice is a plane in C^2 = {(z0, c)}, so a pixel is p = (z0, c) = R + d with the
// reference point R = (Z0, C) and the offset d = (dz0, dc). With the reference orbit
// Z_{n+1} = Z_n^2 + C and z_n = Z_n + delta_n:
//
//   delta_0 = dz0,   delta_{n+1} = 2 Z_n delta_n + delta_n^2 + dc.
//
// This holds for any two orbits of z -> z^2 + c, whatever their starting points, which is
// what makes rebasing possible (Zhuoran): the pixel may switch to another reference orbit
// whenever that gives a smaller delta. Glitches come from the critical point 0, where 2z
// vanishes: when z_n passes much closer to 0 than Z_n, z_n = Z_n + delta_n cancels and the
// pixel's own z_n^2 drowns in rounding. Hence the rule, for every plane in C^2:
//
//   if |z_n| < |delta_n|, or the current orbit has no next point:
//       delta <- z_n - W_0 = z_n, and continue along W from index 0,
//
// where W is the critical orbit W_0 = 0, W_{k+1} = W_k^2 + C, with the reference's C. In the
// c-plane through z0 = 0 (the Mandelbrot set), Z0 = 0 and W is the reference orbit itself:
// this is Zhuoran's rule. Elsewhere (Julia planes, the diagonal, tilted planes) Z0 != 0 and
// restarting the primary orbit at index 0 would compare z_n with Z0 instead of the critical
// point, so W is computed alongside it. After a rebase the pixel stays on W.
//
// Precision: the reference orbit has to resolve the pixels, about -log2(scale) + 24 bits;
// double up to 50 bits, double-double up to 100, MPFR beyond (when built with it; otherwise
// double-double, and the view is reported as deeper than the build supports). The web build
// keeps MPFR out of the page's module (MJ_MPFR_WORKER): app/reference_job.* has MPFR orbits
// computed by a separate module in a Web Worker, and compute_reference there stops at
// double-double. The orbit is rounded to the GPU's fp32 afterwards: that is harmless, since
// Z_n only enters the deltas as a coefficient (relative error) and z_n = Z_n + delta_n is
// never fed back except at a rebase.

#include "core/formulas.hpp"
#include "core/state.hpp"

#include <atomic>
#include <string>
#include <vector>

namespace mj {

// How the GPU computes a 2D slice of z^2 + c (complex_pair, power 2), by scale
// (Precision::automatic). Every other formula stays in fp32 at any scale and precision.
//
//   scale >= 1e-3          float32       slice2d.frag, plain fp32
//   1e-9 <= scale < 1e-3   double_float  slice2d.frag with MJ_DOUBLE_FLOAT: the same direct
//                                        iteration in pairs of floats (hi + lo, ~44 bits)
//   scale < 1e-9           perturbation  slice2d_perturb.frag and a reference orbit (CPU)
//
// Only perturbation needs a reference orbit, so shallower views never start one. WebGL has
// neither fma nor `precise`, without which the compiler may simplify the pair arithmetic
// away, so there (k_have_double_float false) perturbation starts at 1e-3 as before.
enum class SlicePath { float32, double_float, perturbation };

// Below this scale fp32 no longer suffices. At 1e-3 a pixel of a 1080-line view spans ~30
// fp32 ulps of a coordinate near 1 (u = 2^-24 relative); at 1e-4 it would be 3.
inline constexpr double k_perturbation_scale = 1e-3;
// Below this scale pairs of floats no longer suffice. Their sum carries ~44 bits (relative
// error u_df ~ 2^-44 with the sloppy addition, 20 bits more than fp32), so pixels at 1e-3
// u_df / u = 1e-3 * 2^-20 ~ 1e-9 have as many ulps as fp32 pixels at 1e-3 do. Measured
// against perturbation (docs/flags.md), they match the fp32 image's agreement at 1e-3 only at
// 1e-10: 1e-9 keeps a decade of margin.
inline constexpr double k_double_float_scale = 1e-9;
#ifdef __EMSCRIPTEN__
inline constexpr bool k_have_double_float = false;
#else
inline constexpr bool k_have_double_float = true;
#endif

SlicePath slice_path(const ViewState& state, bool have_double_float = k_have_double_float);
// slice_path(state) == SlicePath::perturbation: the view needs a reference orbit.
bool use_perturbation(const ViewState& state);

// Bits the reference orbit needs for a view at `scale`.
int reference_bits(double scale);
// The most this build can compute: unlimited with MPFR, double-double's 100 without.
int supported_bits();
bool have_mpfr();
// True if the reference for a view at `scale` is computed with MPFR (on the web: in the worker).
bool uses_mpfr(double scale);
// False if compute_reference in this module falls short of that: the web page's module, whose
// MPFR is in the worker (app/reference_job), computes in double-double.
bool computes_reference_here(double scale);
// Web build: the MPFR worker could not be loaded, so from now on this build behaves as one
// without MPFR. Nothing else calls it.
void mpfr_unavailable();
// True if the view needs more precision than this build has (no MPFR).
bool too_deep_for_build(const ViewState& state);

struct ReferenceOrbit {
    Point4 point;           // (Z0, C), where the orbits start
    int bits = 0;           // the precision they were computed with
    std::string arithmetic; // "double", "double-double", "MPFR 160 bits"
    int max_iterations = 0;
    double bailout = 0.0;
    // Z_0, Z_1, ... (primary, from Z0) then W_0, W_1, ... (critical, from 0), as (re, im).
    // Each runs to its first point beyond the bailout or to index max_iterations, and has at
    // least two points. If Z0 = 0 both are the same orbit (critical_offset = 0).
    std::vector<double> orbit;
    int primary_length = 0;
    int critical_offset = 0;
    int critical_length = 0;
    double seconds = 0.0; // to compute
    bool cancelled = false;

    int length() const { return static_cast<int>(orbit.size() / 2); }
};

// The orbits from `point` for a view at `scale` (which sets the precision). `cancel`, if
// given, is polled; a cancelled result is marked as such and must not be used.
ReferenceOrbit compute_reference(const Point4& point, double scale, int max_iterations,
                                 double bailout, const std::atomic<bool>* cancel = nullptr);
ReferenceOrbit compute_reference(const ViewState& state, const std::atomic<bool>* cancel = nullptr);

// How well a reference serves a view: `exact` if it is as good as a fresh one (precision,
// iterations, bailout, and close to the view), `usable` if it gives a correct image anyway,
// only slower or less precise (the viewer draws with it while computing a new one).
enum class ReferenceFit { none, usable, exact };
ReferenceFit reference_fit(const ReferenceOrbit& reference, const ViewState& state);
// How well compute_reference(target) will fit `state`, without computing it.
ReferenceFit planned_fit(const ViewState& target, const ViewState& state);

// Bilinear approximation (BLA; Zhuoran, and Claude Heiland-Allen's construction in
// Fraktaler 3): while delta is small next to Z, the step delta <- 2 Z delta + delta^2 + dc is
// linear in (delta, dc), and so are l of them in a row:
//
//   delta_{m+l} = A delta_m + B dc,   valid while |delta_m| < r.
//
// One step from m: A = 2 Z_m, B = 1, r = eps |Z_m| (delta^2 below eps of 2 Z delta). Steps x
// then y merge into A = Ay Ax, B = Ay Bx + By, r = min(rx, (ry - |Bx| c) / |Ax|), with c the
// largest |dc| in the image, so a table only serves views whose |dc| stays below its c.
// Each orbit of the reference (primary, critical) gets a binary tree of steps: level k has the
// steps of 2^k iterations from m = 1 + j 2^k, levels below k_bla_min_level are left out
// (a step that short costs more than the iterations it skips on the GPU). r decreases up the
// tree, so the longest valid step is found by climbing until the first invalid level.
//
// A valid step never needs a rebase (|z| = |Z + delta| > |delta|) and never crosses the end
// of its orbit, so step counts, escapes and smooth values stay those of plain iteration up
// to the approximation, a relative error of about eps per step.
inline constexpr int k_bla_min_level = 3;
inline constexpr double k_bla_epsilon = 0x1p-24; // fp32 deltas on the GPU

struct BlaTable {
    double max_dc = 0.0; // the c it was built for: valid for views with |dc| <= max_dc
    // Per orbit (0 primary, 1 critical; the same orbit twice if critical_offset is 0): the
    // number of level-0 steps (level k has count >> k of them) and the entry index of its
    // first stored level. Entries are ordered by orbit, then level, then m.
    int steps[2] = {0, 0};
    int first_entry[2] = {0, 0};
    // Two RGBA texels per entry, as uploaded: (log2 r, exponent of A, exponent of B, 0) and
    // (A, B) as mantissas, A = (re, im) 2^exponent with max(|re|, |im|) in [1, 2).
    std::vector<float> texels;

    int entries() const { return static_cast<int>(texels.size() / 8); }
};

// The largest |dc| over a view of width x height pixels (the jittered samples included).
double max_dc(const ReferenceOrbit& reference, const ViewState& state, int width, int height);
// The same over the screen [-u, u] x [-v, v] (in units of frame.scale; the view above is
// u = (width + 1) / height, v = (height + 1) / height).
double max_dc(const ReferenceOrbit& reference, const ViewState& state, double u, double v);
BlaTable build_bla(const ReferenceOrbit& reference, double max_dc);

// The pixel at reference.point + delta, iterated by perturbation with the rebasing rule
// above, in double (deltas down to ~1e-300 need no extra exponent on the CPU). Matches
// escape_complex_pair's step count and smooth value. With `bla`, built for a max_dc at least
// |dc|, it skips iterations as slice2d_perturb.frag does.
Escape escape_perturbed(const ReferenceOrbit& reference, const Vec4& delta, int max_iterations,
                        double bailout, const BlaTable* bla = nullptr);

// Direct iteration of `point` in `bits` of precision (MPFR, or double-double if this build
// has no MPFR): the slow, unambiguous oracle for deep pixels.
Escape escape_exact(const Point4& point, int bits, int max_iterations, double bailout);

} // namespace mj
