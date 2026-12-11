// Mathematical colourings of the 3D surface, for raymarch3d.frag: orbit traps and the
// period of the attracting cycle (surface.color_mode trap, period), and grid lines of world
// coordinates on the surface (surface.lines), over Jan's colouring (jan_surface_color).

#include "period.glsl"

uniform ivec3 u_trap_mode;   // surface.trap: (shape, iteration: 1, iterations)
uniform vec4 u_trap;         // (centre re, centre im, radius, scale)
uniform float u_trap_mix;    // share of the trap colour over Jan's palette
uniform int u_lines;         // bit k: lines of world coordinate k; 0: no lines
uniform vec2 u_lines_params; // (spacing, width in pixels of a 1080-line image)
uniform vec3 u_lines_color;

// The camera ray of this pixel and the world size of a pixel at depth d along the view
// axis, g_pixel_spread.x + g_pixel_spread.y * d; set by main() or the lens.
vec4 g_ray_direction = vec4(0.0, 0.0, 1.0, 0.0);
vec2 g_pixel_spread = vec2(0.0);

// The surface palette as a ramp of three of its colours (Classic for the data palettes),
// x in [0, 1], for scalar colourings.
vec3 palette_ramp(float x) {
    x = clamp(x, 0.0, 1.0);
    if (u_palette_style == 4) // prismatic
        return 0.5 + 0.5 * cos(6.2831853 * x + vec3(0.0, 2.0943951, 4.1887902));
    vec3 a = vec3(0.12, 0.55, 1.0), b = vec3(0.95, 0.18, 0.65), c = vec3(1.0, 0.72, 0.24);
    if (u_palette_style == 1) { // electric
        a = vec3(0.015, 0.035, 0.22); b = vec3(0.10, 0.95, 1.0); c = vec3(0.78, 0.05, 1.0);
    } else if (u_palette_style == 2) { // fire
        a = vec3(0.07, 0.002, 0.0); b = vec3(1.0, 0.13, 0.005); c = vec3(1.0, 0.64, 0.10);
    } else if (u_palette_style == 3) { // ocean
        a = vec3(0.005, 0.035, 0.15); b = vec3(0.02, 0.92, 0.78); c = vec3(0.23, 0.44, 1.0);
    } else if (u_palette_style == 5) { // ice
        a = vec3(0.012, 0.032, 0.15); b = vec3(0.055, 0.34, 0.78); c = vec3(0.66, 0.92, 1.0);
    } else if (u_palette_style == 6) { // icebox
        a = vec3(0.008, 0.025, 0.11); b = vec3(0.06, 0.42, 0.78); c = vec3(0.36, 0.83, 0.99);
    }
    return x < 0.5 ? mix(a, b, smoothstep(0.0, 0.5, x)) : mix(b, c, smoothstep(0.5, 1.0, x));
}

// Orbit trap: the closest approach of the orbit z_1, ..., z_n of p (until it escapes) to the
// trap, as 1 / (1 + d / scale) along the palette ramp (1 on the trap); with trap.iteration
// the iteration of that approach picks the colour and the distance its brightness.
// R^4 formulas: the trap is the algebra's number for the complex centre, and Re and Im are those
// of the algebra's complex stand-in for z - trap (quaternions: real part, length of the rest).
vec3 trap_color(vec4 p) {
#ifdef MJ_ORBIT4
    ZVEC z = orbit_start(p), c = orbit_parameter(p);
    ZVEC trap = a_from_complex(u_trap.xy);
#else
    vec2 z = p.xy, c = p.zw;
#endif
    float bailout2 = bailout2_at(c);
    float closest = 1e20;
    int closest_step = 0;
    int iterations = clamp(u_trap_mode.z, 1, 4096);
    for (int i = 1; i <= iterations; ++i) {
#ifdef MJ_ORBIT4
        z = a_f(z) + c;
        if (!(dot(z, z) <= bailout2)) break;
        vec2 w = a_complex(z - trap);
#else
        z = cmul(z, z) + c;
        if (!(dot(z, z) <= bailout2)) break;
        vec2 w = z - u_trap.xy;
#endif
        float d = u_trap_mode.x == 0 ? length(w)
                : u_trap_mode.x == 1 ? abs(length(w) - u_trap.z)
                : u_trap_mode.x == 2 ? abs(w.y)
                                     : min(abs(w.x), abs(w.y));
        if (d < closest) {
            closest = d;
            closest_step = i;
        }
    }
    float near = 1.0 / (1.0 + closest / u_trap.w);
    if (u_trap_mode.y == 0) return palette_ramp(near);
    return palette_ramp(0.5 - 0.5 * cos(1.3 * float(closest_step))) * (0.2 + 0.8 * near);
}

// The default march (escape_count, no bisection) stops at the first bounded sample, up to
// `reach` = max(step, 1/75) behind the surface, so across the screen the hit point jumps
// between the shells of samples, and lines drawn there break into dashes. Bisected to the
// surface along the camera ray, to 1/64 of that.
vec4 surface_point(vec4 p, float reach) {
    vec4 outside = p - reach * g_ray_direction;
    if (escape_step(outside, u_max_iterations) < 0) return p;
    vec4 inside = p;
    for (int i = 0; i < 6; ++i) {
        vec4 middle = 0.5 * (inside + outside);
        if (escape_step(middle, u_max_iterations) < 0)
            inside = middle;
        else
            outside = middle;
    }
    return inside;
}

// Lines on the surface where the world coordinates of u_lines cross multiples of the
// spacing, a given width in screen space. The coordinates' screen derivatives come from the
// tangent plane (a step of one pixel along a screen axis s moves the hit point by
// pixel (s - (s.n / d.n) d)), not from fwidth: derivatives are undefined in the divergent
// branches the hit is shaded in, and wrong across silhouettes. Lines closer than a few
// pixels fade out instead of turning into moire.
vec3 draw_lines(vec3 color, vec4 p, float t, vec4 normal) {
    vec4 d = g_ray_direction;
    float facing = dot(d, normal);
    facing = facing < 0.0 ? min(facing, -1e-3) : max(facing, 1e-3);
    float pixel = g_pixel_spread.x + g_pixel_spread.y * t * max(dot(d, u_axes[2]), 0.05);
    vec4 step_x = pixel * (u_axes[0] - clamp(dot(u_axes[0], normal) / facing, -4.0, 4.0) * d);
    vec4 step_y = pixel * (u_axes[1] - clamp(dot(u_axes[1], normal) / facing, -4.0, 4.0) * d);
    // Per pixel, as fwidth. At least half of what a surface facing the camera would give:
    // Jan's normal (raymarch.normal: shading_limit) often points along c, which would make
    // the c-coordinates constant on the surface.
    vec4 facing_footprint = pixel * (abs(u_axes[0]) + abs(u_axes[1]));
    vec4 footprint = max(max(abs(step_x) + abs(step_y), 0.5 * facing_footprint), vec4(1e-20));
    float spacing = u_lines_params.x;
    float width = u_lines_params.y * u_resolution.y / 1080.0;
    vec4 mask = vec4(notEqual(ivec4(u_lines) & ivec4(1, 2, 4, 8), ivec4(0)));
    vec4 offset = abs(fract(p / spacing + 0.5) - 0.5) * spacing; // world units
    // Only hits that the refinement could move onto a line are refined.
    float reach = flag(MJ_FLAG_DISTANCE) || flag(MJ_FLAG_BISECT) ? 0.0 : max(u_step, 1.0 / 75.0);
    vec4 near = mask * step(offset, reach * abs(d) + (0.5 * width + 0.5) * footprint);
    if (reach > 0.0 && max(max(near.x, near.y), max(near.z, near.w)) > 0.0)
        offset = abs(fract(surface_point(p, reach) / spacing + 0.5) - 0.5) * spacing;
    offset /= footprint; // pixels
    vec4 coverage = clamp(0.5 * width + 0.5 - offset, 0.0, 1.0)
                  * smoothstep(2.0 * width + 1.0, 4.0 * width + 2.0, spacing / footprint);
    coverage *= mask;
    return mix(color, u_lines_color, max(max(coverage.x, coverage.y), max(coverage.z, coverage.w)));
}

// The surface colour before lighting: Jan's, or a trap or period colouring with his depth
// falloff, then the lines.
vec3 surface_color(vec4 p, float t, vec4 normal) {
    vec3 color;
    if (u_color_mode == 3) {
        color = trap_color(p) * exp(-0.10 * t);
        if (u_trap_mix < 1.0) color = mix(jan_surface_color(p, t, normal), color, u_trap_mix);
    } else if (u_color_mode == 4) {
        float multiplier;
#if defined(MJ_ORBIT4) && defined(MJ_A_PERIOD)
        int period = attracting_period(a_complex(orbit_parameter(p)), multiplier);
#elif defined(MJ_ORBIT4)
        int period = 0; // none for this formula (orbit4.glsl)
        multiplier = 0.0;
#else
        int period = attracting_period(p.zw, multiplier);
#endif
        if (period > 0)
            color = period_color(period, multiplier) * exp(-0.10 * t);
        else if (u_period.w == 0)
            color = jan_surface_color(p, t, normal);
        else
            color = vec3(period == 0 ? 0.55 : 0.28) * exp(-0.10 * t);
    } else {
        color = jan_surface_color(p, t, normal);
    }
    if (u_lines != 0) color = draw_lines(color, p, t, normal);
    return color;
}
