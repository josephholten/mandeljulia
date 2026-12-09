// Escape-time image of a 2D slice by perturbation, for deep zoom: the same image as
// slice2d.frag, with the pixel iterated as an offset delta from a reference orbit computed on
// the CPU in high precision. The mathematics, including the rebasing rule for planes in C^2,
// is in src/core/perturbation.hpp; escape_perturbed there is this shader's CPU twin.
//
// fp32 alone ends at 1e-38 and views go to 1e-300, so numbers carry separate exponents:
//   - deltas are rescaled, delta = 2^e w with a float vector w and an int e per pixel, and
//     |w| is kept in [2^-16, 2^16] by moving powers of two into e;
//   - reference points Z come as floats when |Z| >= 2^-60 or Z = 0 (the texture's third
//     channel is 0), else as a mantissa and exponent, Z = Zm 2^kZ.
// Each step is w <- (2 Z + delta) w + dc 2^-e. While Z is a plain float this is plain float
// work ("fast"): a delta below 2^-126 is then negligible next to Z (>= 2^-60) and is dropped
// where it would underflow, and rebasing is not needed while |delta| < 2^-100, since it would
// take |Z| < 2 |delta|. Near the critical point, where the reference itself passes within
// 2^-60 of 0 (a reference next to a nucleus, deep in a minibrot), and at W_0 = 0 right after
// a rebase, the step works in units of 2^e instead ("tiny Z"), so that neither Z, delta nor
// delta^2 underflows. dc 2^-e is recomputed from dc whenever e changes: kept as a float it
// would flush to 0 while |delta| is large and be missing when a rebase makes it small again.

#include "complex.glsl"
#include "palette.glsl"

uniform mat4 u_axes;        // columns: frame axes in world coordinates
uniform float u_scale;      // scale = u_scale * 2^u_scale_exp, u_scale in [1, 2)
uniform int u_scale_exp;
uniform vec4 u_offset;      // (origin - reference point) / scale
uniform vec2 u_resolution;
uniform vec2 u_jitter; // sub-pixel sample offset, pixels (viewer accumulation)
uniform int u_max_iterations;
uniform float u_bailout2;
uniform vec2 u_palette;     // (frequency, phase)
uniform highp sampler2D u_orbit; // RGBA32F, row-major, 2^u_orbit_shift texels per row
uniform int u_orbit_shift;
uniform ivec3 u_orbit_layout; // primary length, critical offset, critical length

layout(location = 0) out vec4 frag_color;

// 2^k, exactly, for -126 <= k <= 127.
float pow2(int k) {
    return intBitsToFloat((k + 127) << 23);
}

// v 2^k for any k; 0 below the float range. Callers make sure the result is finite.
vec2 scale2(vec2 v, int k) {
    if (k < -252) return vec2(0.0);
    if (k < -126) return v * pow2(-126) * pow2(k + 126);
    if (k > 126) return v * pow2(126) * pow2(k - 126);
    return v * pow2(k);
}

// floor(log2(max(|w.x|, |w.y|))) for normal w != 0.
int exponent_of(vec2 w) {
    return ((floatBitsToInt(max(abs(w.x), abs(w.y))) >> 23) & 255) - 127;
}

// (Z or its mantissa, kZ): kZ = 0 for a plain float.
vec3 orbit_point(int i) {
    int mask = (1 << u_orbit_shift) - 1;
    return texelFetch(u_orbit, ivec2(i & mask, i >> u_orbit_shift), 0).xyz;
}

void main() {
    vec2 uv = (2.0 * (gl_FragCoord.xy + u_jitter) - u_resolution) / u_resolution.y;
    vec4 d = u_scale * (u_offset + uv.x * u_axes[0] + uv.y * u_axes[1]); // delta / 2^e
    int e = u_scale_exp;
    vec2 w = d.xy;   // delta_0 = dz0
    vec2 dcm = d.zw; // dc / 2^u_scale_exp
    vec2 wc = dcm;   // dc / 2^e
    float s = e >= -126 ? pow2(e) : 0.0;
    float inv_s = e >= -100 ? pow2(-e) : 0.0;

    int base = 0;
    int last = u_orbit_layout.x - 1;
    int m = 0;
    vec3 Z = orbit_point(0);
    vec2 z = (Z.z == 0.0 ? Z.xy : scale2(Z.xy, int(Z.z))) + s * w;
    float r2 = dot(z, z);
    float w2 = dot(w, w);
    int n = 0;
    for (; n < u_max_iterations && r2 <= u_bailout2; ++n) {
        if (Z.z == 0.0 && (e >= -96 || Z.x != 0.0 || Z.y != 0.0)) {
            if (e >= -100) {
                // Rebase onto the critical orbit W (W_0 = 0) if |z| < |delta|, or at the end
                // of the current orbit. |w| < 2^26, so a larger |z / 2^e| never rebases.
                vec2 zs = Z.xy * inv_s + w; // z / 2^e
                if ((max(abs(zs.x), abs(zs.y)) < 67108864.0 && dot(zs, zs) < w2) || m == last) {
                    w = zs;
                    base = u_orbit_layout.y;
                    last = u_orbit_layout.z - 1;
                    m = 0;
                    Z = vec3(0.0);
                }
            } else if (m == last) {
                break; // only with a reference shorter than the iteration limit (while it updates)
            }
            w = cmul(2.0 * Z.xy + s * w, w) + wc;
        } else {
            // Tiny Z = Zm 2^kZ. In units of 2^e: zeta = Z / 2^e, z / 2^e = zeta + w, and
            // w <- (2 zeta + w) w 2^e + wc.
            int q = Z.z == 0.0 ? 0 : int(Z.z) - e; // Z = 0: zeta = 0
            vec2 a_term;
            int a;
            if (q <= 52) {
                vec2 zeta = scale2(Z.xy, q);
                vec2 zs = zeta + w;
                if (dot(zs, zs) < w2 || m == last) {
                    w = zs;
                    base = u_orbit_layout.y;
                    last = u_orbit_layout.z - 1;
                    m = 0;
                    zeta = vec2(0.0);
                }
                a_term = cmul(2.0 * zeta + w, w);
                a = e;
            } else { // |Z| > 2^25 |delta|: delta is negligible in 2 Z + delta, no rebase
                if (m == last) break;
                a_term = cmul(2.0 * Z.xy, w);
                a = int(Z.z);
            }
            // w <- a_term 2^a + wc, rescaled if a_term 2^a dominates and is too small for floats.
            if (a >= -96) {
                w = a_term * pow2(a) + wc;
            } else if (dot(a_term, a_term) == 0.0 ||
                       (dot(wc, wc) > 0.0 && a + exponent_of(a_term) < exponent_of(wc) - 26)) {
                w = wc;
            } else {
                e += a;
                wc = scale2(dcm, min(u_scale_exp - e, 250));
                w = a_term + wc;
                s = e >= -126 ? pow2(e) : 0.0;
                inv_s = e >= -100 ? pow2(-e) : 0.0;
            }
        }
        ++m;
        Z = orbit_point(base + m);
        w2 = dot(w, w);
        if (w2 > 4294967296.0 || (w2 < 2.3283064e-10 && w2 > 0.0)) {
            int k = clamp(exponent_of(w), -126, 126);
            float f = pow2(-k);
            w *= f;
            e += k;
            wc = scale2(dcm, min(u_scale_exp - e, 250));
            s = e >= -126 ? pow2(e) : 0.0;
            inv_s = e >= -100 ? pow2(-e) : 0.0;
            w2 = dot(w, w);
        }
        z = (Z.z == 0.0 ? Z.xy : vec2(0.0)) + s * w; // a tiny Z cannot decide an escape
        r2 = dot(z, z);
    }
    bool escaped = r2 > u_bailout2;
    float smooth_n = escaped ? float(n) + 1.0 - log2(0.5 * log(r2)) : -1.0;
#ifdef MJ_OUTPUT_VALUES
    frag_color = vec4(smooth_n, float(n), 0.0, 1.0);
#else
    frag_color = escaped ? vec4(palette(u_palette.x * smooth_n + u_palette.y), 1.0)
                         : vec4(0.0, 0.0, 0.0, 1.0);
#endif
}
