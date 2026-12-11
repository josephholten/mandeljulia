// Escape-time image of a 2D slice of the (z0, c) set in C^2 = R^4, or with MJ_ORBIT4 of an R^4
// formula such as Jan's quaternions (orbit4.glsl).
// World point p = (Re z0, Im z0, Re c, Im c); the slice is origin + span(axes[0], axes[1]).
// CPU reference: src/core/formulas.cpp. With MJ_OUTPUT_VALUES the output is
// (smooth escape count or -1 if bounded, steps taken, 0, 1) for comparison with it.
//
// With MJ_DOUBLE_FLOAT the same iteration runs in pairs of floats, hi + lo with
// |lo| <= ulp(hi) / 2 (~44 bits; core/perturbation.hpp, slice_path, for the scales it serves).
// The origin arrives as u_origin + u_origin_low. The escape test and the smooth count use the
// hi parts only: a relative error of 2^-24 there is far below a pixel's worth. Like the
// perturbation shader it leaves the interior black in the period colouring, which would need
// the cycle in pairs of floats too.

#include "complex.glsl"
#include "palette.glsl"
#include "period.glsl"

uniform vec4 u_origin;
uniform mat4 u_axes;     // columns: frame axes in world coordinates
uniform float u_scale;   // half the view height, world units
uniform vec2 u_resolution;
uniform vec2 u_jitter; // sub-pixel sample offset, pixels (viewer accumulation)
uniform vec2 u_tile;   // the image pixel at this framebuffer's (0, 0) (tiled exports)
uniform int u_max_iterations;
uniform float u_bailout2;
uniform vec2 u_palette;  // (frequency, phase)
uniform int u_color_mode; // surface.color_mode; 4 (period): the interior by its period

layout(location = 0) out vec4 frag_color;

#ifdef MJ_DOUBLE_FLOAT
uniform vec4 u_origin_low; // origin - u_origin, rounded to floats

// Error-free transformations (Knuth, Dekker). `precise` keeps the compiler from simplifying
// (a + b) - a to b and the like, which would drop exactly the error terms. OpenGL ES 3.0 has
// neither `precise` nor fma: there the code compiles, but the renderer never uses it
// (k_have_double_float).
#ifdef MJ_GLES
#define MJ_PRECISE
#else
#define MJ_PRECISE precise
#endif

vec2 two_sum(float a, float b) {
    MJ_PRECISE float s = a + b;
    MJ_PRECISE float v = s - a;
    MJ_PRECISE float e = (a - (s - v)) + (b - v);
    return vec2(s, e);
}

vec2 quick_two_sum(float a, float b) { // |a| >= |b|
    MJ_PRECISE float s = a + b;
    MJ_PRECISE float e = b - (s - a);
    return vec2(s, e);
}

// a b exactly, as p + e.
vec2 two_product(float a, float b) {
    MJ_PRECISE float p = a * b;
#ifdef MJ_GLES
    MJ_PRECISE float ta = 4097.0 * a, tb = 4097.0 * b; // Dekker's split into 12-bit halves
    MJ_PRECISE float ah = ta - (ta - a), bh = tb - (tb - b);
    MJ_PRECISE float al = a - ah, bl = b - bh;
    MJ_PRECISE float e = ((ah * bh - p) + ah * bl + al * bh) + al * bl;
#else
    MJ_PRECISE float e = fma(a, b, -p);
#endif
    return vec2(p, e);
}

// The "sloppy" sum: the lo parts are added without their own error term, which costs a few
// bits when hi parts cancel but halves the work.
vec2 df_add(vec2 a, vec2 b) {
    vec2 s = two_sum(a.x, b.x);
    MJ_PRECISE float e = s.y + (a.y + b.y);
    return quick_two_sum(s.x, e);
}

vec2 df_mul(vec2 a, vec2 b) {
    vec2 p = two_product(a.x, b.x);
    MJ_PRECISE float e = p.y + (a.x * b.y + a.y * b.x);
    return quick_two_sum(p.x, e);
}

vec2 df_sqr(vec2 a) {
    vec2 p = two_product(a.x, a.x);
    MJ_PRECISE float e = p.y + 2.0 * a.x * a.y;
    return quick_two_sum(p.x, e);
}
#endif

#ifdef MJ_ORBIT4
#include "algebra.glsl"
float bailout2_at(ZVEC c) {
    return u_bailout2;
}
#include "orbit4.glsl"
#endif

void main() {
    vec2 uv = (2.0 * (gl_FragCoord.xy + u_tile + u_jitter) - u_resolution) / u_resolution.y;
#ifdef MJ_DOUBLE_FLOAT
    // origin + offset: the offset is a float, exact enough relative to the pixel.
    vec4 offset = u_scale * (uv.x * u_axes[0] + uv.y * u_axes[1]);
    vec2 zx = df_add(vec2(u_origin.x, u_origin_low.x), vec2(offset.x, 0.0));
    vec2 zy = df_add(vec2(u_origin.y, u_origin_low.y), vec2(offset.y, 0.0));
    vec2 cx = df_add(vec2(u_origin.z, u_origin_low.z), vec2(offset.z, 0.0));
    vec2 cy = df_add(vec2(u_origin.w, u_origin_low.w), vec2(offset.w, 0.0));
    float r2 = zx.x * zx.x + zy.x * zy.x;
    int n = 0;
    vec4 saved = vec4(1e30);
    int save_at = 64;
    while (true) {
        for (int stop = min(n + 16, u_max_iterations); n < stop && r2 <= u_bailout2; ++n) {
            vec2 x2 = df_sqr(zx), y2 = df_sqr(zy), xy = df_mul(zx, zy);
            zx = df_add(df_add(x2, -y2), cx);
            zy = df_add(2.0 * xy, cy);
            r2 = zx.x * zx.x + zy.x * zy.x;
        }
        if (n >= u_max_iterations || r2 > u_bailout2) break;
        vec4 z = vec4(zx, zy);
        if (z == saved) { // as below
            n = u_max_iterations;
            break;
        }
        if (n >= save_at) {
            saved = z;
            save_at *= 2;
        }
    }
#else
    vec4 p = u_origin + u_scale * (uv.x * u_axes[0] + uv.y * u_axes[1]);

#ifdef MJ_ORBIT4
    ZVEC z = orbit_start(p), c = orbit_parameter(p), saved = ZVEC(1e30);
#else
    vec2 z = p.xy, c = p.zw, saved = vec2(1e30);
#endif
    float r2 = dot(z, z);
    int n = 0;
    // Periodicity check (Brent): an fp32 orbit that comes back exactly to an earlier point
    // repeats forever and never escapes, so it ends here with the result of running all
    // iterations. Attracting cycles get there within a few dozen periods. The check runs
    // between blocks of 16 plain iterations, from the 64th on, so that the inner loop stays
    // as short as without it (a check every iteration made boundary-heavy views 50% slower).
    int save_at = 64;
    while (true) {
        for (int stop = min(n + 16, u_max_iterations); n < stop && r2 <= u_bailout2; ++n) {
#ifdef MJ_ORBIT4
            z = a_f(z) + c;
#else
            z = cmul(z, z) + c;
#endif
            r2 = dot(z, z);
        }
        if (n >= u_max_iterations || r2 > u_bailout2) break;
        if (z == saved) {
            n = u_max_iterations;
            break;
        }
        if (n >= save_at) {
            saved = z;
            save_at *= 2;
        }
    }
#endif
    bool escaped = r2 > u_bailout2;
    // Continuous escape count: n + 1 - log2(ln|z_n|), exact in the limit of large bailout
    // (log_n for z^n + c).
#ifdef MJ_ORBIT4
    float smooth_n = escaped ? float(n) + 1.0 - log_degree(0.5 * log(r2)) : -1.0;
#else
    float smooth_n = escaped ? float(n) + 1.0 - log2(0.5 * log(r2)) : -1.0;
#endif
#ifdef MJ_OUTPUT_VALUES
    frag_color = vec4(smooth_n, float(n), 0.0, 1.0);
#else
    frag_color = escaped ? vec4(palette(u_palette.x * smooth_n + u_palette.y), 1.0)
                         : vec4(0.0, 0.0, 0.0, 1.0);
#ifndef MJ_DOUBLE_FLOAT
    if (!escaped && u_color_mode == 4) { // the period of c's attracting cycle, as in 3D
        float multiplier;
#if defined(MJ_ORBIT4) && defined(MJ_A_PERIOD)
        int period = attracting_period(a_complex(c), multiplier);
#elif defined(MJ_ORBIT4)
        int period = 0; // none for this formula (orbit4.glsl)
        multiplier = 0.0;
#else
        int period = attracting_period(c, multiplier);
#endif
        if (period > 0)
            frag_color.rgb = period_color(period, multiplier);
        else if (u_period.w != 0)
            frag_color.rgb = vec3(period == 0 ? 0.55 : 0.28);
    }
#endif
#endif
}
