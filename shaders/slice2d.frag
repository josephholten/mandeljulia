// Escape-time image of a 2D slice of the (z0, c) set in C^2 = R^4, or with MJ_ORBIT4 of an R^4
// formula such as Jan's quaternions (orbit4.glsl).
// World point p = (Re z0, Im z0, Re c, Im c); the slice is origin + span(axes[0], axes[1]).
// CPU reference: src/core/formulas.cpp. With MJ_OUTPUT_VALUES the output is
// (smooth escape count or -1 if bounded, steps taken, 0, 1) for comparison with it.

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

#ifdef MJ_ORBIT4
#include "algebra.glsl"
float bailout2_at(ZVEC c) {
    return u_bailout2;
}
#include "orbit4.glsl"
#endif

void main() {
    vec2 uv = (2.0 * (gl_FragCoord.xy + u_tile + u_jitter) - u_resolution) / u_resolution.y;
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
}
