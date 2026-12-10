// The atmosphere of raymarch3d.frag (atmosphere.glow and .fog; bloom is a pass over the
// finished image, bloom_*.frag): included before march(), which feeds the glow, and applied
// by shade_ray to the colour of the primary ray. Both off cost a uniform branch per pixel
// and per march step.
//
// Glow: the primary march sums exp(-d / r) * step over its steps, d the distance estimate at
// the step, r = glow_radius: the length of the ray within about r of the set. With march =
// escape_count, d = 0.6 / (n^2 + 1) for escape count n, about the median distance estimate
// of the points in [-2, 2]^4 with that n (within 30 % for n < 13; 2.5 times it at n = 20).
// Fog: towards fog_color, shaded with the vertical gradient of Jan's background (so the
// default, its mean colour, fades into it and leaves the background as it is), exponential in
// the depth beyond frame.scale / 2 in front of the point looked at, in units of frame.scale:
// the same at every zoom.

uniform vec4 u_glow;       // strength (0: off), 1 / radius, colour mode (0 palette, 1 colour), 0
uniform vec3 u_glow_color;
uniform vec2 u_fog;        // where it starts (depth), density per unit depth (0: off)
uniform vec3 u_fog_color;

vec3 surface_color(vec4 p, float t, vec4 normal);
vec3 background(vec2 screen);

bool g_glow_armed = false; // the next march sums the glow (the primary ray's)
float g_glow = 0.0;        // the sum
float g_glow_closest = 1e30, g_glow_t = 0.0; // the closest approach: d and t

// Resets the glow and arms it for the next march (the primary ray's).
void atmosphere_begin() {
    g_glow_armed = u_glow.x > 0.0;
    g_glow = 0.0;
    g_glow_closest = 1e30;
    g_glow_t = 0.0;
}

// One march step: from t, step_size long, with distance estimate `estimate` (0: none) and
// escape count `escape`.
void glow_step(float estimate, int escape, float t, float step_size) {
    float n = float(escape);
    float d = estimate > 0.0 ? estimate : 0.6 / (n * n + 1.0);
    g_glow += exp(-d * u_glow.y) * step_size;
    if (d < g_glow_closest) {
        g_glow_closest = d;
        g_glow_t = t;
    }
}

// The primary ray's colour with fog and glow; `depth` is where it ends (u_max_distance on a
// miss).
vec3 atmosphere(vec3 color, vec4 origin, vec4 direction, float depth, vec2 screen) {
    float fog_density = u_fog.y;
    if (fog_density > 0.0) {
        vec3 fog = u_fog_color * background(screen) / vec3(0.014, 0.020, 0.0455);
        color = mix(fog, color, exp(-fog_density * max(depth - u_fog.x, 0.0)));
    }
    if (u_glow.x * g_glow > 1e-3) {
        vec3 tint = u_glow_color;
        if (u_glow.z < 0.5) {
            vec3 c = surface_color(origin + g_glow_t * direction, g_glow_t, -direction);
            tint = c / max(max(c.r, max(c.g, c.b)), 1e-3);
        }
        vec3 glow = u_glow.x * g_glow * tint;
        if (fog_density > 0.0) glow *= exp(-fog_density * max(g_glow_t - u_fog.x, 0.0));
        color += glow;
    }
    return color;
}
