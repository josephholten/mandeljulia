// 3D view: raymarch the hyperplane origin + span(axes[0], axes[1], axes[2]) of the (z0, c)
// set in C^2 = R^4 (with MJ_ORBIT4: of an R^4 formula such as Jan's quaternions, orbit4.glsl),
// shaded as
// in Jan's MandelJulia (his deferred lighting pass folded into this one). CPU reference:
// camera_ray, march and shadow_visibility in
// src/core/formulas.cpp. With MJ_OUTPUT_VALUES the output is
// (t or -1 on a miss, diffuse, shadow visibility, march steps) for comparison with it.

#include "complex.glsl"

uniform vec4 u_eye;          // frame.origin - scale / tan(fov / 2) * axes[2], from the CPU
uniform mat4 u_axes;         // columns: frame axes in world coordinates
uniform vec2 u_resolution;
uniform vec2 u_jitter;       // sub-pixel sample offset, pixels (viewer accumulation)
uniform vec2 u_tile;         // the image pixel at this framebuffer's (0, 0) (tiled exports)
uniform float u_tan_half_fov;
uniform int u_max_iterations;
uniform float u_bailout2;    // raymarch.bailout squared
uniform float u_max_distance;
uniform float u_bound_radius;
uniform int u_max_steps;
uniform float u_step;
uniform int u_shading_iterations;
uniform int u_shadow_steps;  // 0: no shadows
uniform float u_shadow_bias;
uniform float u_detail_scale;
uniform float u_surface_glow;
uniform int u_flags;         // MJ_FLAG_* below
uniform float u_coarse;      // 1, or how much longer march and shadow steps are while the view
                             // moves (Renderer::DrawOptions::preview)
uniform vec4 u_light;
uniform float u_light_radius;
uniform int u_palette_style; // surface.palette, in k_surface_palette_names order
uniform int u_color_mode;    // surface.color_mode: 0 palette, 1 monochrome, 2 ghost
uniform float u_smooth_scale;
uniform vec3 u_mono_color;
uniform vec4 u_palette_point;
uniform float u_exposure;    // 2^camera.exposure
uniform float u_contrast;
uniform float u_saturation;
uniform int u_tone_mapping;  // 0 off, 1 Reinhard, 2 ACES fit
uniform float u_vignette;
uniform float u_unblocked;      // shadow visibility of an unblocked ray: 1, 0.2 if the
                                // divider cuts the light away
uniform vec4 u_divider;          // divider: unit normal towards the kept side
uniform float u_divider_offset;  // kept: dot(p, u_divider) >= u_divider_offset

#define MJ_FLAG_DISTANCE 1   // march = distance
#define MJ_FLAG_BISECT 2     // refine = bisect
#define MJ_FLAG_MID_GUARD 4  // mid_guard
#define MJ_FLAG_ESCAPE_NORMAL 8 // normal = escape
#define MJ_FLAG_SMOOTH 16    // surface.smooth
#define MJ_FLAG_DIVIDER 32   // divider.enabled
#define MJ_FLAG_ESCAPE_PARAMETER 64 // escape_radius = parameter
#define MJ_FLAG_FLAT_CUT 128 // divider.face = flat

layout(location = 0) out vec4 frag_color;

bool flag(int f) {
    return (u_flags & f) != 0;
}

// --- The orbit -------------------------------------------------------------------------

// The squared escape radius for parameter c: raymarch.bailout, or Jan's parameter-dependent
// sqrt(4|c| + 1) + 1, beyond which every orbit of z^2 + c escapes.
#ifdef MJ_ORBIT4
#include "algebra.glsl"
float bailout2_at(ZVEC c) {
#else
float bailout2_at(vec2 c) {
#endif
    if (!flag(MJ_FLAG_ESCAPE_PARAMETER)) return u_bailout2;
    float r = sqrt(4.0 * length(c) + 1.0) + 1.0;
    return r * r;
}

#ifdef MJ_ORBIT4
#include "orbit4.glsl"
#else

// Steps until |z| first exceeds the bailout (counting from 0), or -1 if bounded for `limit`.
int escape_step(vec4 p, int limit) {
    vec2 z = p.xy;
    float bailout2 = bailout2_at(p.zw);
    for (int i = 0; i < limit; ++i) {
        z = cmul(z, z) + p.zw;
        if (!(dot(z, z) <= bailout2)) return i; // also NaN
    }
    return -1;
}

// The orbit with dz/dz0 and dz/dc. The derivatives grow like |2z|^n and overflow fp32 within
// ~130 steps near the boundary, so they are kept scaled by 2^(-64 scale_exp); powers of two
// scale exactly. (Jan falls back to finite differences there; the CPU uses doubles.)
struct Orbit {
    int escape;
    vec2 z, dz0, dc;
    int scale_exp;
};

// A placeholder orbit: bounded, no derivatives.
Orbit no_orbit() {
    return Orbit(-1, vec2(0.0), vec2(0.0), vec2(0.0), 0);
}

Orbit orbit_with_derivatives(vec4 p, int steps) {
    Orbit o = Orbit(-1, p.xy, vec2(1.0, 0.0), vec2(0.0), 0);
    float one = 1.0; // the "+1" of d/dc, in the scaled units
    float bailout2 = bailout2_at(p.zw);
    for (int i = 0; i < steps; ++i) {
        o.dz0 = 2.0 * cmul(o.z, o.dz0);
        o.dc = 2.0 * cmul(o.z, o.dc) + vec2(one, 0.0);
        o.z = cmul(o.z, o.z) + p.zw;
        if (max(max(abs(o.dz0.x), abs(o.dz0.y)), max(abs(o.dc.x), abs(o.dc.y))) > 1.8446744e19) {
            o.dz0 *= 5.421011e-20; // 2^-64
            o.dc *= 5.421011e-20;
            one *= 5.421011e-20;
            ++o.scale_exp;
        }
        if (!(dot(o.z, o.z) <= bailout2)) {
            o.escape = i;
            break;
        }
    }
    return o;
}

// Distance estimate 0.5 |z| ln|z| / |grad z|, 0 if not escaped or degenerate.
float orbit_distance(Orbit o) {
    if (o.escape < 0) return 0.0;
    float r = length(o.z);
    float gradient2 = dot(o.dz0, o.dz0) + dot(o.dc, o.dc);
    if (!(gradient2 > (o.scale_exp == 0 ? 1e-20 : 0.0)) || isinf(gradient2) || !(r > 1.00001))
        return 0.0;
    float log_estimate =
        log(0.5 * r * log(r)) - 0.5 * log(gradient2) - 44.361419555836 * float(o.scale_exp);
    return max(exp(log_estimate), 1e-30); // tiny, but still a positive estimate
}

// Unit gradient of |z| with respect to the world point: the outward normal; 0 if degenerate.
vec4 orbit_gradient(Orbit o) {
    float r2 = dot(o.z, o.z);
    if (!(r2 > 1e-18) || isinf(r2)) return vec4(0.0);
    vec2 u = o.z * inversesqrt(r2);
    vec4 g = vec4(u.x * o.dz0.x + u.y * o.dz0.y, -u.x * o.dz0.y + u.y * o.dz0.x,
                  u.x * o.dc.x + u.y * o.dc.y, -u.x * o.dc.y + u.y * o.dc.x);
    float g2 = dot(g, g);
    if (!(g2 > (o.scale_exp == 0 ? 1e-18 : 0.0)) || isinf(g2)) return vec4(0.0);
    return g * inversesqrt(g2);
}
#endif // MJ_ORBIT4

// --- The march -------------------------------------------------------------------------

// Jan's divider: a half-space clip, not a surface. Only the kept side is drawn; where a ray
// enters it inside the set, the cut face shows.
bool kept(vec4 p) {
    return !flag(MJ_FLAG_DIVIDER) || dot(p, u_divider) - u_divider_offset >= -1e-5;
}

// Cut [t_start, t_end] to the kept side, nudged off the plane; false if nothing is left.
bool clip_to_divider(vec4 origin, vec4 direction, inout float t_start, inout float t_end) {
    if (!flag(MJ_FLAG_DIVIDER)) return t_start <= t_end;
    float side = dot(origin, u_divider) - u_divider_offset;
    float slope = dot(direction, u_divider);
    if (abs(slope) < 1e-8) return side >= 0.0 && t_start <= t_end;
    float crossing = -side / slope;
    const float nudge = 0.00025;
    if (slope > 0.0) {
        if (crossing >= t_end) return false;
        if (crossing >= t_start) t_start = crossing + nudge;
    } else {
        if (crossing <= t_start) return false;
        if (crossing <= t_end) t_end = crossing - nudge;
    }
    return t_end >= t_start;
}

// The segment of the ray inside Jan's clip sphere |p| = bound_radius, cut at max_distance.
bool clip_to_sphere(vec4 origin, vec4 direction, out float t_start, out float t_end) {
    float b = dot(origin, direction);
    float discriminant = b * b - (dot(origin, origin) - u_bound_radius * u_bound_radius);
    t_start = 0.0;
    t_end = -1.0;
    if (discriminant < 0.0) return false;
    float root = sqrt(discriminant);
    float t_far = -b + root;
    t_start = max(-b - root, 0.0);
    t_end = min(t_far, u_max_distance);
    return t_start <= t_end && t_far >= 0.0;
}

struct Hit {
    bool hit;
    float t;
    vec4 normal; // outward, unit
    int steps;
};

#include "atmosphere.glsl"

#ifdef MJ_GHOST
// Jan's ghost colour mode (the raymarch3d_ghost programs): each march step adds its escape
// count, as s = (n + 1) / (n + 33) with density s^3 over the step's length; the ray is tinted
// by a palette of the density-weighted mean signal pulled towards the peak one.
uniform int u_ghost_palette; // surface.ghost_palette
float g_ghost_integral, g_ghost_weighted, g_ghost_peak_signal;
int g_ghost_peak;

vec3 ghost_palette(float signal) {
    float x = fract(signal * 0.82);
    if (u_ghost_palette == 1) // fire
        return mix(vec3(0.10, 0.005, 0.0), vec3(1.0, 0.18, 0.015), smoothstep(0.05, 0.60, x))
             + vec3(1.0, 0.55, 0.12) * pow(x, 5.0) * 0.35;
    if (u_ghost_palette == 2) // ocean
        return mix(vec3(0.0, 0.025, 0.16), vec3(0.0, 0.85, 0.95), smoothstep(0.0, 0.8, x));
    if (u_ghost_palette == 3) // aurora
        return mix(vec3(0.03, 0.06, 0.18), vec3(0.24, 1.0, 0.56),
                   0.5 + 0.5 * sin(x * 6.2831853 + 0.8));
    if (u_ghost_palette == 4) // monochrome
        return vec3(0.20 + 0.80 * x) * mix(vec3(1.0), u_mono_color, 0.25);
    if (u_ghost_palette == 5) // ice
        return mix(vec3(0.015, 0.035, 0.15), vec3(0.32, 0.82, 1.0), smoothstep(0.0, 0.72, x))
             + vec3(0.70, 0.92, 1.0) * pow(x, 5.0) * 0.55;
    vec3 hue = 0.5 + 0.5 * cos(signal * 18.84955592 + vec3(0.0, 2.09439510, 4.18879020));
    return mix(hue, u_mono_color, 0.18); // neon
}

// The last march's ghost over `color`: Jan's unlit volume tint, up to 36 % opaque, into the
// albedo of a hit, over the background of a miss.
vec3 ghost(vec3 color, bool hit) {
    if (g_ghost_peak < 0) return color;
    float mean = g_ghost_weighted / max(g_ghost_integral, 1e-6);
    float opacity = hit ? 1.0 - exp(-0.85 * g_ghost_integral)
                        : 1.125 - exp(-0.15 * g_ghost_integral);
    return mix(color, ghost_palette(mix(mean, g_ghost_peak_signal, 0.72)), min(0.36, opacity));
}
#endif

Hit march(vec4 origin, vec4 direction, float t, float t_end, int max_steps) {
#ifdef MJ_GHOST
    g_ghost_integral = 0.0;
    g_ghost_weighted = 0.0;
    g_ghost_peak_signal = 0.0;
    g_ghost_peak = -1;
#endif
    bool use_distance = flag(MJ_FLAG_DISTANCE);
    bool glow = g_glow_armed;
    g_glow_armed = false;
    Hit result = Hit(false, 0.0, vec4(0.0), 0);
    float t_outside = -1.0; // last sample known to escape
    Orbit hit_orbit;        // the hit sample's orbit, if it escaped (distance hit)
    bool hit_escaped = false;
    for (int step = 0; step < max_steps; ++step) {
        if (t > t_end) break;
        result.steps = step + 1;
        vec4 p = origin + t * direction;
        Orbit orbit;
        int escape;
        float estimate = 0.0;
        if (use_distance) {
            orbit = orbit_with_derivatives(p, u_max_iterations);
            escape = orbit.escape;
            estimate = orbit_distance(orbit);
        } else {
            escape = escape_step(p, u_max_iterations);
        }
        // u_step may be 0: then a hit where fp32 no longer resolves the step (formulas.cpp).
        bool distance_hit = use_distance && estimate > 0.0 &&
                            estimate <= max(u_step, 1e-7 * max(t, length(p)));
        if (escape < 0 || distance_hit) {
            result.hit = true;
            result.t = t;
            hit_escaped = escape >= 0;
            hit_orbit = orbit;
            break;
        }

        float step_size = max(u_step, 1.0 / (float(escape) + 75.0));
        if (use_distance && estimate > 0.0)
            step_size =
                min(0.9 * estimate, max(1e-7, min(0.35, max(u_step, 0.1 * u_max_distance))));
        step_size *= u_coarse;
        if (flag(MJ_FLAG_MID_GUARD) && step_size > max(0.02, 4.0 * u_step)) {
            float t_mid = t + 0.5 * step_size;
            if (escape_step(origin + t_mid * direction, u_max_iterations) < 0) {
                result.hit = true;
                result.t = t_mid;
                t_outside = t;
                break;
            }
        }
#ifdef MJ_GHOST
        float signal = (float(escape) + 1.0) / (float(escape) + 33.0);
        float weight = signal * signal * signal * step_size;
        g_ghost_integral += weight;
        g_ghost_weighted += signal * weight;
        if (escape > g_ghost_peak) {
            g_ghost_peak = escape;
            g_ghost_peak_signal = signal;
        }
#endif
        if (glow) glow_step(estimate, escape, t, step_size);
        t_outside = t;
        t += step_size;
    }
    if (!result.hit) return result;

    // To half a pixel; the escape normal stays at the march's sample (see formulas.cpp).
    if (flag(MJ_FLAG_BISECT) && t_outside >= 0.0 && !hit_escaped) {
        float inside = result.t, outside = t_outside;
        float half_pixel = u_tan_half_fov / u_resolution.y; // half of 2 tan / height
        for (int i = 0; i < 10 && inside - outside > half_pixel * inside; ++i) {
            float middle = 0.5 * (inside + outside);
            if (escape_step(origin + middle * direction, u_max_iterations) < 0)
                inside = middle;
            else
                outside = middle;
        }
        result.t = inside;
    }

    // divider.face = flat: a hit on the cut face (the first sample, just past the plane) is lit
    // as the plane, not by the chaotic gradient of the interior.
    if (flag(MJ_FLAG_FLAT_CUT) && result.steps == 1 &&
        abs(dot(origin + result.t * direction, u_divider) - u_divider_offset) < 1e-3) {
        result.normal = -u_divider;
        return result;
    }

    vec4 normal;
    if (hit_escaped) {
        normal = orbit_gradient(hit_orbit);
    } else if (flag(MJ_FLAG_ESCAPE_NORMAL) && t_outside >= 0.0) {
        normal = orbit_gradient(
            orbit_with_derivatives(origin + t_outside * direction, u_max_iterations));
    } else {
        int limit = max(1, min(u_max_iterations, u_shading_iterations));
        normal = orbit_gradient(orbit_with_derivatives(origin + result.t * direction, limit));
    }
    result.normal = dot(normal, normal) > 0.0 ? normal : -direction;
    return result;
}

#ifdef MJ_LIGHTING
#include "lighting.glsl"
#endif

// Jan clips shadow rays to the divider's kept side. Hits are kept, so with the light kept
// too all of the ray is; with the light cut away, his clipped ray ends early: shadowed. So an
// unblocked ray returns u_unblocked, 0.2 for a cut-away light (a branch on that here slows
// the march down by a third on radeonsi).
float shadow_visibility(vec4 point, vec4 normal) {
#ifdef MJ_LIGHTING
    if (u_lighting.z > 0.0) return soft_shadow_visibility(point, normal);
#endif
    const float shadowed = 0.2;
    vec4 to_light = u_light - point;
    float light_distance = length(to_light);
    if (light_distance < 1e-5) return 1.0;
    vec4 direction = to_light / light_distance;
    vec4 origin = point + u_shadow_bias * normal;
    float len = max(light_distance - u_shadow_bias, 0.0);
    int limit = min(u_max_iterations, min(u_shading_iterations, 96));
    bool use_distance = flag(MJ_FLAG_DISTANCE);
    int steps = use_distance ? clamp(u_shadow_steps, 64, 192) : u_shadow_steps;
    float base_step = len / float(steps);
    float travel = base_step;
    for (int i = 0; i < steps && travel < len - u_shadow_bias; ++i) {
        vec4 q = origin + travel * direction;
        if (use_distance) {
            Orbit orbit = orbit_with_derivatives(q, limit);
            if (orbit.escape < 0 || orbit_distance(orbit) <= max(0.001, 0.5 * u_shadow_bias))
                return shadowed;
            travel += min(u_coarse * clamp(0.35 * orbit_distance(orbit), 0.00025, 0.25),
                          len - travel);
        } else {
            int escape = escape_step(q, limit);
            if (escape < 0) return shadowed;
            travel += u_coarse * max(base_step, min(0.12, 3.0 / (float(escape) + 75.0)));
        }
    }
    return u_unblocked;
}

// --- Jan's look --------------------------------------------------------------------------

vec3 background(vec2 screen) {
    float g = 0.5 + 0.5 * screen.y;
    return vec3(0.008 + 0.012 * g, 0.012 + 0.016 * g, 0.028 + 0.035 * g);
}

// Glow of the light around the ray's closest approach to it.
vec3 light_glow(vec4 origin, vec4 direction) {
    float glow_start = 0.0;
    float glow_end = max(u_max_distance, length(u_light - origin) + 1.0);
    if (flag(MJ_FLAG_DIVIDER)) {
        if (!kept(u_light) || !clip_to_divider(origin, direction, glow_start, glow_end))
            return vec3(0.0);
        origin += glow_start * direction;
        glow_end -= glow_start;
    }
    vec4 offset = u_light - origin;
    float depth = dot(offset, direction);
    if (!(depth > 0.0) || depth > glow_end) return vec3(0.0);
    vec4 miss = offset - depth * direction;
    float d2 = dot(miss, miss);
    return vec3(1.0, 0.75, 0.25) * exp(-80.0 * d2) + vec3(1.0, 0.95, 0.8) * 3.0 * exp(-1500.0 * d2);
}

float intersect_light(vec4 origin, vec4 direction) {
    vec4 offset = origin - u_light;
    float b = dot(offset, direction);
    float discriminant = b * b - (dot(offset, offset) - u_light_radius * u_light_radius);
    if (discriminant < 0.0 || u_light_radius <= 0.0 || !kept(u_light)) return -1.0;
    float root = sqrt(discriminant);
    if (-b - root >= 0.0 && kept(origin + (-b - root) * direction)) return -b - root;
    if (-b + root >= 0.0 && kept(origin + (-b + root) * direction)) return -b + root;
    return -1.0;
}

vec3 shade_light(vec4 point) {
    vec4 n = normalize(point - u_light);
    float highlight = max(dot(n, normalize(vec4(-0.4, 0.6, -0.2, 0.7))), 0.0);
    return vec3(1.0, 0.72, 0.12) * (0.35 + 0.65 * highlight)
         + vec3(0.8, 0.8, 0.65) * pow(highlight, 16.0);
}

// Jan's smooth orbit value at the hit, over a fixed 96 iterations: the smooth iteration count
// if the orbit escapes, else the mean of min(|z|^2 / R^2, 1), scaled. Continuous in p.
float smooth_orbit_value(vec4 p) {
    const int iterations = 96;
#ifdef MJ_ORBIT4
    ZVEC z = orbit_start(p), c = orbit_parameter(p);
    float log_n = log(a_degree());
#else
    vec2 z = p.xy, c = p.zw;
    float log_n = log(2.0);
#endif
    float magnitude_sum = 0.0;
    float bailout2 = bailout2_at(c);
    for (int i = 0; i < iterations; ++i) {
#ifdef MJ_ORBIT4
        z = a_f(z) + c;
#else
        z = cmul(z, z) + c;
#endif
        float r2 = max(dot(z, z), 1e-12);
        if (!(r2 <= bailout2)) {
            float smooth_i = float(i) + 1.0 - log(max(log(sqrt(r2)), 1e-5)) / log_n;
            return max(smooth_i, 0.0) + 0.075 * magnitude_sum;
        }
        magnitude_sum += min(r2 / bailout2, 1.0);
    }
    return magnitude_sum / float(iterations) * 12.0;
}

// Banded cosine palette of a distance, log-compressed (Jan's scalarDistancePalette).
vec3 distance_palette(float d) {
    float phase = log(1.0 + max(d, 0.0)) * (2.4 + 2.0 * u_detail_scale);
    return 0.5 + 0.5 * cos(phase + vec3(0.0, 2.0943951, 4.1887902));
}

// Jan's artistic palettes from the angles of z0 and c and the radius of c (Classic: 0).
vec3 palette_color(float z_angle, float c_angle, float c_radius, float orbit) {
    float angular = 0.5 + 0.5 * sin((4.0 * z_angle + 3.0 * c_angle) * u_detail_scale);
    float radial = 0.5 + 0.5 * sin(4.0 * c_radius * u_detail_scale);
    if (u_palette_style == 1) // electric
        return mix(vec3(0.015, 0.035, 0.22), vec3(0.10, 0.95, 1.0), angular) * (0.45 + 0.55 * radial)
             + vec3(0.78, 0.05, 1.0) * pow(radial, 3.0) * 0.60;
    if (u_palette_style == 2) // fire
        return mix(vec3(0.07, 0.002, 0.0), vec3(1.0, 0.13, 0.005), angular)
             + vec3(1.0, 0.64, 0.10) * pow(radial, 2.0) * 0.72;
    if (u_palette_style == 3) // ocean
        return mix(vec3(0.005, 0.035, 0.15), vec3(0.02, 0.92, 0.78), angular)
             + vec3(0.23, 0.44, 1.0) * radial * 0.48;
    if (u_palette_style == 4) { // prismatic
        float phase = (angular + radial) * 6.2831853 + orbit * 0.22;
        return 0.5 + 0.5 * cos(phase + vec3(0.0, 2.0943951, 4.1887902));
    }
    if (u_palette_style == 5) { // ice: glacial blue with luminous cyan edges
        float band = smoothstep(0.02, 0.92, angular * 0.74 + radial * 0.26);
        float glint = pow(max(0.0, cos((angular * 5.0 + radial * 3.0 + orbit * 0.11) * 6.2831853)), 8.0);
        return mix(mix(vec3(0.012, 0.032, 0.15), vec3(0.055, 0.34, 0.78), band),
                   vec3(0.66, 0.92, 1.0), 0.32 * pow(radial, 3.0))
             + vec3(0.52, 0.82, 1.0) * glint * 0.35;
    }
    if (u_palette_style == 6) { // icebox crystal: faceted, high-contrast icy bands
        float facet = pow(abs(cos(5.0 * z_angle + 3.0 * c_angle)), 7.0);
        float layers = 0.5 + 0.5 * cos((angular * 3.0 + radial * 2.0 + orbit * 0.04) * 6.2831853);
        vec3 crystal = mix(vec3(0.008, 0.025, 0.11), vec3(0.06, 0.42, 0.78), smoothstep(0.08, 0.90, layers));
        crystal = mix(crystal, vec3(0.36, 0.83, 0.99), 0.40 * radial);
        return crystal + vec3(0.73, 0.91, 1.0) * facet * pow(radial, 2.0) * 0.42;
    }
    return mix(mix(vec3(0.12, 0.55, 1.0), vec3(0.95, 0.18, 0.65), angular),
               vec3(1.0, 0.72, 0.24), radial);
}

// Jan's surface colouring (MandelJulia.py, "Surface coloring"), before lighting.
vec3 jan_surface_color(vec4 p, float t, vec4 normal) {
    bool smooth_on = flag(MJ_FLAG_SMOOTH);
    bool diagnostic = u_color_mode != 1 && u_palette_style >= 7; // unlit-style data palettes
    vec3 color;
    if (diagnostic) {
        if (u_palette_style == 7) // the 4D normal; w folded into all channels
            color = clamp(0.5 + 0.5 * (normal.xyz + vec3(normal.w) * 0.5773503), 0.0, 1.0);
        else if (u_palette_style == 8)
            color = distance_palette(length(p - u_palette_point));
        else
            color = distance_palette(t);
        return color;
    }
    if (u_color_mode == 1) {
        if (smooth_on)
            color = u_mono_color * (0.5 + 0.5 * sin(smooth_orbit_value(p) * u_smooth_scale * 2.0));
        else
            color = u_mono_color * (0.92 + 0.08 * (0.5 + 0.5 * sin(4.0 * length(p.zw) * u_detail_scale)));
    } else {
        float orbit = smooth_on ? smooth_orbit_value(p) : 0.0;
        color = palette_color(atan(p.y, p.x), atan(p.w, p.z), length(p.zw), orbit);
        if (smooth_on) {
            float band = 0.5 + 0.5 * sin(orbit * u_smooth_scale * 2.0);
            vec3 smooth_palette = mix(vec3(0.04, 0.08, 0.22), vec3(0.98, 0.40, 0.12), band);
            smooth_palette = mix(smooth_palette, vec3(0.18, 0.85, 0.95),
                                 0.5 + 0.5 * sin(orbit * u_smooth_scale * 0.63 + 1.2));
            color = mix(color, smooth_palette, 0.78);
        }
    }
    return color * exp(-0.10 * t) * (0.88 + 0.12 * cos(12.0 * length(p.xy) * u_detail_scale));
}

#include "coloring.glsl" // surface_color: Jan's, orbit traps, periods, lines

// Jan's camera pipeline: exposure, saturation, contrast about 0.18, tone mapping, vignette.
vec3 camera_post(vec3 color, vec2 screen) {
    color = max(color, vec3(0.0)) * u_exposure;
    float luminance = dot(color, vec3(0.2126, 0.7152, 0.0722));
    color = mix(vec3(luminance), color, u_saturation);
    color = max((color - vec3(0.18)) * u_contrast + vec3(0.18), vec3(0.0));
    if (u_tone_mapping == 1)
        color = color / (vec3(1.0) + color);
    else if (u_tone_mapping == 2)
        color = clamp((color * (2.51 * color + 0.03)) / (color * (2.43 * color + 0.59) + 0.14),
                      0.0, 1.0);
    if (u_vignette > 1e-6) {
        float aspect = u_resolution.x / u_resolution.y;
        float corner = length(screen) / length(vec2(aspect, 1.0));
        color *= 1.0 - u_vignette * smoothstep(0.25, 1.0, corner);
    }
    return color;
}

// The primary ray's (t or -1 on a miss, diffuse, shadow visibility, march steps), for
// MJ_OUTPUT_VALUES; shade_ray sets it.
vec4 g_values = vec4(-1.0, 0.0, 1.0, 0.0);

#ifdef MJ_OPTICS
#include "optics.glsl"
#else
#ifdef MJ_GHOST_RAYS
#include "ghost_rays.glsl"
#endif

// The colour seen along a camera ray, before the camera pipeline.
vec3 shade_ray(vec4 origin, vec4 direction, vec2 screen) {
    atmosphere_begin();
    vec3 glow = light_glow(origin, direction);
    float t_start, t_end;
    Hit hit = Hit(false, 0.0, vec4(0.0), 0);
    float light_t = -1.0;
    if (clip_to_sphere(origin, direction, t_start, t_end) &&
        clip_to_divider(origin, direction, t_start, t_end)) {
        hit = march(origin, direction, t_start, t_end, u_max_steps);
        light_t = intersect_light(origin, direction);
    }

    vec3 color;
    float diffuse = 0.0, visibility = 1.0;
    if (light_t >= 0.0 && light_t <= u_max_distance && (!hit.hit || light_t < hit.t)) {
        color = shade_light(origin + light_t * direction);
#ifdef MJ_GHOST_RAYS
        color = ghost_rays(color, origin, direction, false, vec4(0.0));
#endif
    } else if (!hit.hit) {
        color = background(screen) + glow;
#ifdef MJ_GHOST
        color = ghost(color, false);
#endif
#ifdef MJ_GHOST_RAYS
        color = ghost_rays(color, origin, direction, false, vec4(0.0));
#endif
    } else {
        vec4 p = origin + hit.t * direction;
        vec3 albedo = surface_color(p, hit.t, hit.normal);
#ifdef MJ_GHOST
        albedo = ghost(albedo, true);
#endif
        albedo += 0.025 * glow;
#ifdef MJ_GHOST_RAYS
        albedo = ghost_rays(albedo, origin, direction, true, p);
#endif
        vec4 to_light = u_light - p;
        float light_distance = length(to_light);
        diffuse = max(dot(hit.normal, to_light / max(light_distance, 1e-5)), 0.0);
        if (u_shadow_steps > 0 && diffuse > 0.0) visibility = shadow_visibility(p, hit.normal);
        float attenuation = 1.0 / (1.0 + 0.04 * light_distance * light_distance);
#ifdef MJ_LIGHTING
        color = albedo * (0.82 * diffuse * visibility * attenuation
                          + indirect_light(p, hit.normal, direction,
                                           0.18 * attenuation + u_surface_glow));
#else
        color = albedo * (0.18 + 0.82 * diffuse * visibility) * attenuation
              + albedo * u_surface_glow;
#endif
    }
    g_values = vec4(hit.hit ? hit.t : -1.0, diffuse, visibility, float(hit.steps));
    bool light_seen = light_t >= 0.0 && light_t <= u_max_distance && (!hit.hit || light_t < hit.t);
    return atmosphere(color, origin, direction,
                      light_seen ? light_t : hit.hit ? hit.t : u_max_distance, screen);
}
#endif

#ifdef MJ_LENS
#include "lens.glsl"
#endif

void main() {
#ifdef MJ_LENS
    vec3 color = lens_color();
#else
    vec2 screen = 2.0 * (gl_FragCoord.xy + u_tile + u_jitter) / u_resolution - 1.0;
    screen.x *= u_resolution.x / u_resolution.y;
    vec4 direction =
        normalize(u_tan_half_fov * (screen.x * u_axes[0] + screen.y * u_axes[1]) + u_axes[2]);
    g_ray_direction = direction;
    g_pixel_spread = vec2(0.0, 2.0 * u_tan_half_fov / u_resolution.y);
    vec3 color = camera_post(shade_ray(u_eye, direction, screen), screen);
#endif
#ifdef MJ_OUTPUT_VALUES
    frag_color = g_values;
#else
    frag_color = vec4(color, 1.0);
#endif
}
