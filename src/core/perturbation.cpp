#include "core/perturbation.hpp"

#include "core/compat.hpp"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>

#ifdef MJ_HAVE_MPFR
#include <mpfr.h>
#endif

namespace mj {
namespace {

constexpr int k_margin_bits = 24;   // below the scale: log2 of ~1000 lines plus ~14 bits
constexpr int k_headroom_bits = 16; // a fresh reference stays exact for 2^16 more zoom
constexpr int k_double_bits = 50, k_double_double_bits = 100;
constexpr int k_usable_shortfall_bits = 8; // pixel errors stay ~2^-6 pixel
constexpr double k_exact_offset = 4.0;     // reference within this many scales of the origin
constexpr double k_usable_offset = 100.0;

// --- double-double: unevaluated sums hi + lo with |lo| <= ulp(hi) / 2 ----------------------

struct DoubleDouble {
    double hi = 0.0, lo = 0.0;
};

DoubleDouble quick_two_sum(double a, double b) {
    const double s = a + b;
    return {s, b - (s - a)};
}

DoubleDouble two_sum(double a, double b) {
    const double s = a + b, v = s - a;
    return {s, (a - (s - v)) + (b - v)};
}

DoubleDouble two_product(double a, double b) {
    const double p = a * b;
#ifdef FP_FAST_FMA
    return {p, std::fma(a, b, -p)};
#else
    // Dekker: split each factor into 26-bit halves, whose products are exact.
    auto split = [](double x) {
        const double t = 134217729.0 * x; // 2^27 + 1
        const double hi = t - (t - x);
        return DoubleDouble{hi, x - hi};
    };
    const DoubleDouble x = split(a), y = split(b);
    return {p, ((x.hi * y.hi - p) + x.hi * y.lo + x.lo * y.hi) + x.lo * y.lo};
#endif
}

DoubleDouble operator+(DoubleDouble a, DoubleDouble b) {
    DoubleDouble s = two_sum(a.hi, b.hi);
    const DoubleDouble t = two_sum(a.lo, b.lo);
    s = quick_two_sum(s.hi, s.lo + t.hi);
    return quick_two_sum(s.hi, s.lo + t.lo);
}

DoubleDouble operator-(DoubleDouble a) {
    return {-a.hi, -a.lo};
}
DoubleDouble operator-(DoubleDouble a, DoubleDouble b) {
    return a + (-b);
}

DoubleDouble operator*(DoubleDouble a, DoubleDouble b) {
    const DoubleDouble p = two_product(a.hi, b.hi);
    return quick_two_sum(p.hi, p.lo + (a.hi * b.lo + a.lo * b.hi));
}

DoubleDouble twice(DoubleDouble a) {
    return {2.0 * a.hi, 2.0 * a.lo};
}
double twice(double a) {
    return 2.0 * a;
}
double to_double(DoubleDouble a) {
    return a.hi;
}
double to_double(double a) {
    return a;
}

DoubleDouble to_double_double(const Decimal& x) {
    const double hi = x.to_double();
    return {hi, (x - Decimal::exact(hi)).to_double()};
}

template <class T> T from_decimal(const Decimal& x) {
    if constexpr (std::is_same_v<T, double>)
        return x.to_double();
    else
        return to_double_double(x);
}

// --- orbits in double or double-double -------------------------------------------------------

// Appends z_0 = (zr, zi), z_1, ... under z -> z^2 + (cr, ci), up to the first point beyond the
// bailout or index max_iterations, at least two points. Returns false if cancelled.
template <class T>
bool append_orbit(T zr, T zi, T cr, T ci, int max_iterations, double bailout2,
                  std::vector<double>& out, const std::atomic<bool>* cancel) {
    out.push_back(to_double(zr));
    out.push_back(to_double(zi));
    for (int n = 1; n <= max_iterations; ++n) {
        const T next_r = (zr + zi) * (zr - zi) + cr;
        zi = twice(zr * zi) + ci;
        zr = next_r;
        const double x = to_double(zr), y = to_double(zi);
        out.push_back(x);
        out.push_back(y);
        if (x * x + y * y > bailout2) break;
        if ((n & 4095) == 0 && cancel && cancel->load(std::memory_order_relaxed)) return false;
    }
    return true;
}

template <class T> Escape escape_in(const Point4& p, int max_iterations, double bailout2) {
    T zr = from_decimal<T>(p[0]), zi = from_decimal<T>(p[1]);
    const T cr = from_decimal<T>(p[2]), ci = from_decimal<T>(p[3]);
    Escape e;
    e.r2 = to_double(zr) * to_double(zr) + to_double(zi) * to_double(zi);
    for (; e.iterations < max_iterations && e.r2 <= bailout2; ++e.iterations) {
        const T next_r = (zr + zi) * (zr - zi) + cr;
        zi = twice(zr * zi) + ci;
        zr = next_r;
        e.r2 = to_double(zr) * to_double(zr) + to_double(zi) * to_double(zi);
    }
    e.escaped = e.r2 > bailout2;
    return e;
}

// --- the same in MPFR ------------------------------------------------------------------------

#ifdef MJ_HAVE_MPFR
class MpfrComplexOrbit {
public:
    MpfrComplexOrbit(const Decimal& z_re, const Decimal& z_im, const Decimal& c_re,
                     const Decimal& c_im, int bits) {
        for (mpfr_ptr x : {zr_, zi_, cr_, ci_, t_, u_}) mpfr_init2(x, bits);
        set(zr_, z_re);
        set(zi_, z_im);
        set(cr_, c_re);
        set(ci_, c_im);
    }
    MpfrComplexOrbit(const MpfrComplexOrbit&) = delete;
    MpfrComplexOrbit& operator=(const MpfrComplexOrbit&) = delete;
    ~MpfrComplexOrbit() {
        for (mpfr_ptr x : {zr_, zi_, cr_, ci_, t_, u_}) mpfr_clear(x);
    }

    void step() {
        mpfr_add(t_, zr_, zi_, MPFR_RNDN);
        mpfr_sub(u_, zr_, zi_, MPFR_RNDN);
        mpfr_mul(t_, t_, u_, MPFR_RNDN); // zr^2 - zi^2
        mpfr_mul(zi_, zr_, zi_, MPFR_RNDN);
        mpfr_mul_2ui(zi_, zi_, 1, MPFR_RNDN);
        mpfr_add(zi_, zi_, ci_, MPFR_RNDN);
        mpfr_add(zr_, t_, cr_, MPFR_RNDN);
    }
    double re() const { return mpfr_get_d(zr_, MPFR_RNDN); }
    double im() const { return mpfr_get_d(zi_, MPFR_RNDN); }

private:
    static void set(mpfr_ptr x, const Decimal& value) {
        mpfr_set_str(x, value.to_string().c_str(), 10, MPFR_RNDN);
    }
    mpfr_t zr_, zi_, cr_, ci_, t_, u_;
};

bool append_orbit_mpfr(const Decimal& z_re, const Decimal& z_im, const Point4& point, int bits,
                       int max_iterations, double bailout2, std::vector<double>& out,
                       const std::atomic<bool>* cancel) {
    MpfrComplexOrbit z(z_re, z_im, point[2], point[3], bits);
    out.push_back(z.re());
    out.push_back(z.im());
    for (int n = 1; n <= max_iterations; ++n) {
        z.step();
        const double x = z.re(), y = z.im();
        out.push_back(x);
        out.push_back(y);
        if (x * x + y * y > bailout2) break;
        if ((n & 1023) == 0 && cancel && cancel->load(std::memory_order_relaxed)) return false;
    }
    return true;
}
#endif

} // namespace

SlicePath slice_path(const ViewState& state, bool have_double_float) {
    // z^2 + c only, the map perturbation covers; the other formulas stay in fp32.
    if (state.slice_dim != 2 || state.formula != Formula::complex_pair || state.power != 2)
        return SlicePath::float32;
    const SlicePath double_float =
        have_double_float ? SlicePath::double_float : SlicePath::perturbation;
    switch (state.precision) {
    case Precision::float32:
        return SlicePath::float32;
    case Precision::double_float:
        return double_float;
    case Precision::perturbation:
        return SlicePath::perturbation;
    case Precision::automatic:
        break;
    }
    const double scale = state.frame.scale;
    if (scale >= k_perturbation_scale) return SlicePath::float32;
    return scale >= k_double_float_scale ? double_float : SlicePath::perturbation;
}

bool use_perturbation(const ViewState& state) {
    return slice_path(state) == SlicePath::perturbation;
}

int reference_bits(double scale) {
    return std::max(1, static_cast<int>(std::ceil(-std::log2(scale)))) + k_margin_bits;
}

namespace {
bool mpfr_failed = false; // mpfr_unavailable() was called
} // namespace

bool have_mpfr() {
#if defined(MJ_HAVE_MPFR) || defined(MJ_MPFR_WORKER)
    return !mpfr_failed;
#else
    return false;
#endif
}

void mpfr_unavailable() {
    mpfr_failed = true;
}

int supported_bits() {
    return have_mpfr() ? INT_MAX : k_double_double_bits;
}

namespace {

// The precision compute_reference works with for a view at `scale`.
int computed_bits(double scale) {
    const int needed = reference_bits(scale);
    if (needed + k_headroom_bits <= k_double_bits) return k_double_bits;
    if (needed <= k_double_double_bits || !have_mpfr()) return k_double_double_bits;
    return needed + k_headroom_bits;
}

} // namespace

bool uses_mpfr(double scale) {
    return computed_bits(scale) > k_double_double_bits;
}

bool computes_reference_here(double scale) {
#ifdef MJ_HAVE_MPFR
    (void)scale;
    return true;
#else
    return !uses_mpfr(scale);
#endif
}

bool too_deep_for_build(const ViewState& state) {
    return use_perturbation(state) && reference_bits(state.frame.scale) > supported_bits();
}

ReferenceOrbit compute_reference(const Point4& point, double scale, int max_iterations,
                                 double bailout, const std::atomic<bool>* cancel) {
    const auto start = std::chrono::steady_clock::now();
    ReferenceOrbit r;
    r.point = point;
    r.max_iterations = max_iterations;
    r.bailout = bailout;
    const int needed = reference_bits(scale);
    const double bailout2 = bailout * bailout;
    r.bits = computed_bits(scale);

    // Fills the orbit from z0 = (z_re, z_im) with the chosen arithmetic.
    std::function<bool(const Decimal&, const Decimal&)> append;
    const auto in_double_double = [&](const Decimal& re, const Decimal& im) {
        return append_orbit(to_double_double(re), to_double_double(im), to_double_double(point[2]),
                            to_double_double(point[3]), max_iterations, bailout2, r.orbit, cancel);
    };
    if (r.bits == k_double_bits) {
        r.arithmetic = "double";
        append = [&](const Decimal& re, const Decimal& im) {
            return append_orbit(re.to_double(), im.to_double(), point[2].to_double(),
                                point[3].to_double(), max_iterations, bailout2, r.orbit, cancel);
        };
    } else if (r.bits == k_double_double_bits) {
        r.arithmetic = needed <= k_double_double_bits ? "double-double" : "double-double, too deep";
        append = in_double_double;
    } else {
#ifdef MJ_HAVE_MPFR
        r.arithmetic = mj::format("MPFR {} bits", r.bits);
        append = [&](const Decimal& re, const Decimal& im) {
            return append_orbit_mpfr(re, im, point, r.bits, max_iterations, bailout2, r.orbit,
                                     cancel);
        };
#else
        // The web page's module (MJ_MPFR_WORKER), asked directly instead of the worker.
        r.bits = k_double_double_bits;
        r.arithmetic = "double-double, too deep";
        append = in_double_double;
#endif
    }

    bool done = append(point[0], point[1]);
    r.primary_length = r.length();
    if (done && (point[0].is_zero() && point[1].is_zero())) {
        r.critical_offset = 0;
        r.critical_length = r.primary_length;
    } else if (done) {
        r.critical_offset = r.primary_length;
        done = append(Decimal(), Decimal());
        r.critical_length = r.length() - r.critical_offset;
    }
    r.cancelled = !done;
    r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    return r;
}

ReferenceOrbit compute_reference(const ViewState& state, const std::atomic<bool>* cancel) {
    return compute_reference(state.frame.origin, state.frame.scale, state.max_iterations,
                             state.bailout, cancel);
}

ReferenceFit reference_fit(const ReferenceOrbit& reference, const ViewState& state) {
    if (reference.orbit.empty() || reference.cancelled) return ReferenceFit::none;
    const double scale = state.frame.scale;
    double offset = 0.0;
    for (double x : difference(state.frame.origin, reference.point))
        offset = std::max(offset, std::abs(x) / scale);
    const int needed = std::min(reference_bits(scale), supported_bits());
    if (offset <= k_exact_offset && reference.bits >= needed &&
        reference.max_iterations >= state.max_iterations && reference.bailout == state.bailout)
        return ReferenceFit::exact;
    if (offset <= k_usable_offset && reference.bits >= needed - k_usable_shortfall_bits)
        return ReferenceFit::usable;
    return ReferenceFit::none;
}

ReferenceFit planned_fit(const ViewState& target, const ViewState& state) {
    ReferenceOrbit planned;
    planned.point = target.frame.origin;
    planned.bits = computed_bits(target.frame.scale);
    planned.max_iterations = target.max_iterations;
    planned.bailout = target.bailout;
    planned.orbit = {0.0, 0.0};
    return reference_fit(planned, state);
}

namespace {

// --- BLA: complex numbers with an exponent, m 2^exp, max(|m.re|, |m.im|) in [1, 2) or 0 ---

struct ScaledComplex {
    double re = 0.0, im = 0.0;
    int exp = 0;
};

ScaledComplex normalized(double re, double im, int exp) {
    const double magnitude = std::max(std::abs(re), std::abs(im));
    if (magnitude == 0.0) return {};
    const int k = std::ilogb(magnitude);
    return {std::ldexp(re, -k), std::ldexp(im, -k), exp + k};
}

ScaledComplex operator*(const ScaledComplex& a, const ScaledComplex& b) {
    return normalized(a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re, a.exp + b.exp);
}

ScaledComplex operator+(const ScaledComplex& a, const ScaledComplex& b) {
    if (a.re == 0.0 && a.im == 0.0) return b;
    if (b.re == 0.0 && b.im == 0.0) return a;
    const int e = std::max(a.exp, b.exp);
    return normalized(std::ldexp(a.re, a.exp - e) + std::ldexp(b.re, b.exp - e),
                      std::ldexp(a.im, a.exp - e) + std::ldexp(b.im, b.exp - e), e);
}

constexpr double k_no_radius = -1e30; // log2 r of a step that is never valid

double log2_abs(const ScaledComplex& a) {
    if (a.re == 0.0 && a.im == 0.0) return -std::numeric_limits<double>::infinity();
    return a.exp + 0.5 * std::log2(a.re * a.re + a.im * a.im);
}

struct BlaStep {
    ScaledComplex a, b;
    double log2_r = k_no_radius;
};

// x, then y.
BlaStep merge(const BlaStep& x, const BlaStep& y, double log2_c) {
    BlaStep z;
    z.a = y.a * x.a;
    z.b = y.a * x.b + y.b;
    if (x.log2_r <= k_no_radius || y.log2_r <= k_no_radius) return z;
    // (ry - |Bx| c) / |Ax|, in logarithms
    const double shrink = log2_abs(x.b) + log2_c;
    if (shrink >= y.log2_r) return z;
    const double rest = y.log2_r + std::log1p(-std::exp2(shrink - y.log2_r)) / std::numbers::ln2;
    z.log2_r = std::max(std::min(x.log2_r, rest - log2_abs(x.a)), k_no_radius);
    return z;
}

// Appends the stored levels of one orbit's tree; returns its number of level-0 steps.
int append_bla(const std::vector<double>& orbit, int offset, int length, double log2_c,
               std::vector<float>& texels) {
    const int steps = std::max(0, length - 2); // from m = 1 to length - 2, onto m + 1
    std::vector<BlaStep> level(static_cast<size_t>(steps));
    for (int j = 0; j < steps; ++j) {
        const double re = orbit[2 * (offset + 1 + j)], im = orbit[2 * (offset + 1 + j) + 1];
        BlaStep& step = level[static_cast<size_t>(j)];
        step.a = normalized(2.0 * re, 2.0 * im, 0);
        step.b = {1.0, 0.0, 0};
        const double z = std::hypot(re, im);
        step.log2_r = z > 0.0 ? std::log2(k_bla_epsilon * z) : k_no_radius;
    }
    for (int k = 0; !level.empty(); ++k) {
        if (k >= k_bla_min_level)
            for (const BlaStep& step : level)
                texels.insert(texels.end(),
                              {static_cast<float>(step.log2_r), static_cast<float>(step.a.exp),
                               static_cast<float>(step.b.exp), 0.0f, static_cast<float>(step.a.re),
                               static_cast<float>(step.a.im), static_cast<float>(step.b.re),
                               static_cast<float>(step.b.im)});
        std::vector<BlaStep> next(level.size() / 2);
        for (size_t j = 0; j < next.size(); ++j)
            next[j] = merge(level[2 * j], level[2 * j + 1], log2_c);
        level = std::move(next);
    }
    return steps;
}

} // namespace

double max_dc(const ReferenceOrbit& reference, const ViewState& state, int width, int height) {
    return max_dc(reference, state, (width + 1.0) / height, (height + 1.0) / height);
}

double max_dc(const ReferenceOrbit& reference, const ViewState& state, double u, double v) {
    const Frame& f = state.frame;
    const Vec4 offset = difference(f.origin, reference.point);
    return std::hypot(offset[2], offset[3]) +
           f.scale * (u * std::hypot(f.axes[0][2], f.axes[0][3]) +
                      v * std::hypot(f.axes[1][2], f.axes[1][3]));
}

BlaTable build_bla(const ReferenceOrbit& reference, double max_dc) {
    BlaTable table;
    table.max_dc = max_dc;
    if (reference.orbit.empty() || reference.cancelled) return table;
    const double log2_c =
        max_dc > 0.0 ? std::log2(max_dc) : -std::numeric_limits<double>::infinity();
    table.steps[0] = append_bla(reference.orbit, 0, reference.primary_length, log2_c, table.texels);
    if (reference.critical_offset == 0) {
        table.steps[1] = table.steps[0];
    } else {
        table.first_entry[1] = table.entries();
        table.steps[1] = append_bla(reference.orbit, reference.critical_offset,
                                    reference.critical_length, log2_c, table.texels);
    }
    return table;
}

Escape escape_perturbed(const ReferenceOrbit& reference, const Vec4& delta, int max_iterations,
                        double bailout, const BlaTable* bla) {
    const double bailout2 = bailout * bailout;
    const double* orbit = reference.orbit.data();
    int base = 0, length = reference.primary_length, m = 0;
    double dr = delta[0], di = delta[1];
    const double dcr = delta[2], dci = delta[3];
    double zr = orbit[0] + dr, zi = orbit[1] + di;
    Escape e;
    e.r2 = zr * zr + zi * zi;
    for (; e.iterations < max_iterations && e.r2 <= bailout2; ++e.iterations) {
        if (bla && m >= 1) { // the longest valid step from m, if any
            const int orbit_index = base == 0 ? 0 : 1, k = m - 1;
            const int steps = bla->steps[orbit_index];
            const double log2_delta = 0.5 * std::log2(dr * dr + di * di);
            int entry = bla->first_entry[orbit_index], found = -1, found_length = 0;
            for (int level = k_bla_min_level; level < 31; ++level) {
                const int count = steps >> level, j = k >> level;
                if (count == 0 || (k & ((1 << level) - 1)) != 0 || j >= count ||
                    e.iterations + (1 << level) > max_iterations ||
                    !(log2_delta < bla->texels[8 * static_cast<size_t>(entry + j)]))
                    break;
                found = entry + j;
                found_length = 1 << level;
                entry += count;
            }
            if (found >= 0) {
                const float* t = &bla->texels[8 * static_cast<size_t>(found)];
                const int a_exp = static_cast<int>(t[1]), b_exp = static_cast<int>(t[2]);
                const double ar = std::ldexp(t[4], a_exp), ai = std::ldexp(t[5], a_exp);
                const double br = std::ldexp(t[6], b_exp), bi = std::ldexp(t[7], b_exp);
                const double next_r = ar * dr - ai * di + br * dcr - bi * dci;
                di = ar * di + ai * dr + br * dci + bi * dcr;
                dr = next_r;
                m += found_length;
                e.iterations += found_length - 1;
                zr = orbit[2 * (base + m)] + dr;
                zi = orbit[2 * (base + m) + 1] + di;
                e.r2 = zr * zr + zi * zi;
                continue;
            }
        }
        if (e.r2 < dr * dr + di * di || m == length - 1) { // rebase onto W_0 = 0
            dr = zr;
            di = zi;
            base = reference.critical_offset;
            length = reference.critical_length;
            m = 0;
        }
        // delta <- (2 Z + delta) delta + dc
        const double tr = 2.0 * orbit[2 * (base + m)] + dr,
                     ti = 2.0 * orbit[2 * (base + m) + 1] + di;
        const double next_r = tr * dr - ti * di + dcr;
        di = tr * di + ti * dr + dci;
        dr = next_r;
        ++m;
        zr = orbit[2 * (base + m)] + dr;
        zi = orbit[2 * (base + m) + 1] + di;
        e.r2 = zr * zr + zi * zi;
    }
    e.escaped = e.r2 > bailout2;
    return e;
}

Escape escape_exact(const Point4& point, int bits, int max_iterations, double bailout) {
    const double bailout2 = bailout * bailout;
#ifdef MJ_HAVE_MPFR
    if (bits > k_double_double_bits) {
        MpfrComplexOrbit z(point[0], point[1], point[2], point[3], bits);
        Escape e;
        e.r2 = z.re() * z.re() + z.im() * z.im();
        for (; e.iterations < max_iterations && e.r2 <= bailout2; ++e.iterations) {
            z.step();
            e.r2 = z.re() * z.re() + z.im() * z.im();
        }
        e.escaped = e.r2 > bailout2;
        return e;
    }
#endif
    (void)bits;
    return escape_in<DoubleDouble>(point, max_iterations, bailout2);
}

} // namespace mj
