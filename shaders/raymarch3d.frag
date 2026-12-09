// 3D view: raymarch the hyperplane origin + span(axes[0], axes[1], axes[2]) of the (z0, c)
// set in C^2 = R^4, shaded as in Jan's MandelJulia (his deferred lighting pass folded into
// this one). CPU reference: camera_ray, march and shadow_visibility in
// src/core/formulas.cpp. With MJ_OUTPUT_VALUES the output is
// (t or -1 on a miss, diffuse, shadow visibility, march steps) for comparison with it.

#include "complex.glsl"

uniform vec4 u_eye;          // frame.origin - scale / tan(fov / 2) * axes[2], from the CPU
uniform mat4 u_axes;         // columns: frame axes in world coordinates
uniform vec2 u_resolution;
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
uniform vec4 u_light;
uniform float u_light_radius;

#define MJ_FLAG_DISTANCE 1   // march = distance
#define MJ_FLAG_BISECT 2     // refine = bisect
#define MJ_FLAG_MID_GUARD 4  // mid_guard
#define MJ_FLAG_ESCAPE_NORMAL 8 // normal = escape

layout(location = 0) out vec4 frag_color;

bool flag(int f) {
    return (u_flags & f) != 0;
}

// --- The orbit -------------------------------------------------------------------------

// Steps until |z| first exceeds the bailout (counting from 0), or -1 if bounded for `limit`.
int escape_step(vec4 p, int limit) {
    vec2 z = p.xy;
    for (int i = 0; i < limit; ++i) {
        z = cmul(z, z) + p.zw;
        if (!(dot(z, z) <= u_bailout2)) return i; // also NaN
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

Orbit orbit_with_derivatives(vec4 p, int steps) {
    Orbit o = Orbit(-1, p.xy, vec2(1.0, 0.0), vec2(0.0), 0);
    float one = 1.0; // the "+1" of d/dc, in the scaled units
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
        if (!(dot(o.z, o.z) <= u_bailout2)) {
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

// --- The march -------------------------------------------------------------------------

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

Hit march(vec4 origin, vec4 direction, float t, float t_end) {
    bool use_distance = flag(MJ_FLAG_DISTANCE);
    Hit result = Hit(false, 0.0, vec4(0.0), 0);
    float t_outside = -1.0; // last sample known to escape
    Orbit hit_orbit;        // the hit sample's orbit, if it escaped (distance hit)
    bool hit_escaped = false;
    for (int step = 0; step < u_max_steps; ++step) {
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
        bool distance_hit = use_distance && estimate > 0.0 && estimate <= max(u_step, 1e-5);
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
        if (flag(MJ_FLAG_MID_GUARD) && step_size > max(0.02, 4.0 * u_step)) {
            float t_mid = t + 0.5 * step_size;
            if (escape_step(origin + t_mid * direction, u_max_iterations) < 0) {
                result.hit = true;
                result.t = t_mid;
                t_outside = t;
                break;
            }
        }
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

float shadow_visibility(vec4 point, vec4 normal) {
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
            travel += min(clamp(0.35 * orbit_distance(orbit), 0.00025, 0.25), len - travel);
        } else {
            int escape = escape_step(q, limit);
            if (escape < 0) return shadowed;
            travel += max(base_step, min(0.12, 3.0 / (float(escape) + 75.0)));
        }
    }
    return 1.0;
}

// --- Jan's look --------------------------------------------------------------------------

vec3 background(vec2 screen) {
    float g = 0.5 + 0.5 * screen.y;
    return vec3(0.008 + 0.012 * g, 0.012 + 0.016 * g, 0.028 + 0.035 * g);
}

// Glow of the light around the ray's closest approach to it.
vec3 light_glow(vec4 origin, vec4 direction) {
    vec4 offset = u_light - origin;
    float depth = dot(offset, direction);
    float glow_end = max(u_max_distance, length(offset) + 1.0);
    if (!(depth > 0.0) || depth > glow_end) return vec3(0.0);
    vec4 miss = offset - depth * direction;
    float d2 = dot(miss, miss);
    return vec3(1.0, 0.75, 0.25) * exp(-80.0 * d2) + vec3(1.0, 0.95, 0.8) * 3.0 * exp(-1500.0 * d2);
}

float intersect_light(vec4 origin, vec4 direction) {
    vec4 offset = origin - u_light;
    float b = dot(offset, direction);
    float discriminant = b * b - (dot(offset, offset) - u_light_radius * u_light_radius);
    if (discriminant < 0.0 || u_light_radius <= 0.0) return -1.0;
    float root = sqrt(discriminant);
    if (-b - root >= 0.0) return -b - root;
    if (-b + root >= 0.0) return -b + root;
    return -1.0;
}

vec3 shade_light(vec4 point) {
    vec4 n = normalize(point - u_light);
    float highlight = max(dot(n, normalize(vec4(-0.4, 0.6, -0.2, 0.7))), 0.0);
    return vec3(1.0, 0.72, 0.12) * (0.35 + 0.65 * highlight)
         + vec3(0.8, 0.8, 0.65) * pow(highlight, 16.0);
}

// Jan's "Classic" palette from the angles of z0 and c and the radius of c.
vec3 surface_color(vec4 p, float t) {
    float z_angle = atan(p.y, p.x);
    float c_angle = atan(p.w, p.z);
    float angular = 0.5 + 0.5 * sin((4.0 * z_angle + 3.0 * c_angle) * u_detail_scale);
    float radial = 0.5 + 0.5 * sin(4.0 * length(p.zw) * u_detail_scale);
    vec3 color = mix(mix(vec3(0.12, 0.55, 1.0), vec3(0.95, 0.18, 0.65), angular),
                     vec3(1.0, 0.72, 0.24), radial);
    return color * exp(-0.10 * t) * (0.88 + 0.12 * cos(12.0 * length(p.xy) * u_detail_scale));
}

void main() {
    vec2 screen = 2.0 * gl_FragCoord.xy / u_resolution - 1.0;
    screen.x *= u_resolution.x / u_resolution.y;
    vec4 direction =
        normalize(u_tan_half_fov * (screen.x * u_axes[0] + screen.y * u_axes[1]) + u_axes[2]);

    vec3 glow = light_glow(u_eye, direction);
    float t_start, t_end;
    Hit hit = Hit(false, 0.0, vec4(0.0), 0);
    float light_t = -1.0;
    if (clip_to_sphere(u_eye, direction, t_start, t_end)) {
        hit = march(u_eye, direction, t_start, t_end);
        light_t = intersect_light(u_eye, direction);
    }

    vec3 color;
    float diffuse = 0.0, visibility = 1.0;
    if (light_t >= 0.0 && light_t <= u_max_distance && (!hit.hit || light_t < hit.t)) {
        color = shade_light(u_eye + light_t * direction);
    } else if (!hit.hit) {
        color = background(screen) + glow;
    } else {
        vec4 p = u_eye + hit.t * direction;
        vec3 albedo = surface_color(p, hit.t) + 0.025 * glow;
        vec4 to_light = u_light - p;
        float light_distance = length(to_light);
        diffuse = max(dot(hit.normal, to_light / max(light_distance, 1e-5)), 0.0);
        if (u_shadow_steps > 0 && diffuse > 0.0) visibility = shadow_visibility(p, hit.normal);
        float attenuation = 1.0 / (1.0 + 0.04 * light_distance * light_distance);
        color = albedo * (0.18 + 0.82 * diffuse * visibility) * attenuation
              + albedo * u_surface_glow;
    }
#ifdef MJ_OUTPUT_VALUES
    frag_color = vec4(hit.hit ? hit.t : -1.0, diffuse, visibility, float(hit.steps));
#else
    frag_color = vec4(max(color, vec3(0.0)), 1.0);
#endif
}
