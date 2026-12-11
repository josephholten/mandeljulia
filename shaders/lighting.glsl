// Lighting beyond Jan's, all from the distance estimate: ambient occlusion, soft shadows and a
// progressive diffuse bounce (global illumination). The MJ_LIGHTING variant of
// raymarch3d.frag, built only when a state turns one of them on (lighting.*), so the plain
// shader runs exactly the code it ran before. Included after the march; shadow_visibility
// hands over to soft_shadow_visibility, and shade_ray (also optics.glsl's, for the primary
// hit) takes the ambient share of a hit from indirect_light. See DESIGN.md, "Lighting".
//
// The distance estimate works whatever raymarch.march is: the orbit with derivatives gives it
// at any point. It is the distance to the set in R^4, at most the distance within the 3D view,
// so stepping by it is safe; parts of the set just outside the view count as near.

uniform vec4 u_lighting;   // ao strength (0: none), ao radius, softness k (0: hard shadows),
                           // bounce strength
uniform vec3 u_sky;        // sky colour * strength
uniform ivec2 u_gi_sample; // (index, total): index -1 no bounce, 0 ambient occlusion instead

vec3 surface_color(vec4 p, float t, vec4 normal); // below, in raymarch3d.frag
float shadow_visibility(vec4 point, vec4 normal);

// The distance estimate at p over `limit` iterations, 0 inside.
float lighting_distance(vec4 p, int limit) {
    return orbit_distance(orbit_with_derivatives(p, limit));
}

// Iterations for shadow and bounce rays, as for Jan's shadows.
int lighting_limit() {
    return min(u_max_iterations, min(u_shading_iterations, 96));
}

// `normal` in the 3D view (frame coordinates along axes 0-2), where the camera sees the set:
// projected into it and turned against `direction`; -direction if degenerate.
vec3 view_normal(vec4 normal, vec4 direction) {
    vec3 d = vec3(dot(direction, u_axes[0]), dot(direction, u_axes[1]), dot(direction, u_axes[2]));
    vec3 n = vec3(dot(normal, u_axes[0]), dot(normal, u_axes[1]), dot(normal, u_axes[2]));
    if (!(dot(n, n) > 1e-12)) return -normalize(d);
    n = normalize(n);
    return dot(n, d) > 0.0 ? -n : n;
}

vec4 to_world(vec3 v) {
    return v.x * u_axes[0] + v.y * u_axes[1] + v.z * u_axes[2];
}

// Classic five-tap ambient occlusion: how much closer the set comes along the normal than to
// a flat surface, where the estimate grows by half the distance (0.5 G / |grad G|). The taps
// start at `origin`, off the surface, and are measured against the estimate there.
float ambient_occlusion(vec4 origin, vec4 n) {
    int limit = min(u_max_iterations, u_shading_iterations);
    float base = 0.0, occlusion = 0.0, weight = 1.0, total = 0.0;
    for (int i = 0; i <= 5; ++i) {
        float h = u_lighting.y * float(i) / 5.0;
        float d = lighting_distance(origin + h * n, limit);
        if (i == 0) {
            base = d;
            continue;
        }
        occlusion += weight * clamp((base + 0.5 * h - d) / (0.5 * h), 0.0, 1.0);
        total += weight;
        weight *= 0.7;
    }
    return clamp(1.0 - u_lighting.x * occlusion / total, 0.0, 1.0);
}

// Soft shadows (Inigo Quilez): the light seen through the narrowest gap along the shadow ray,
// min(k d / t), between Jan's 0.2 in full shadow and u_unblocked. Whatever the march, the ray
// steps by the distance estimate (0.9 d; it underestimates about twofold), with his hit test
// of march = distance and as many steps (64 to 192). Unlike his it rarely runs out of steps
// before the light, so it also finds shadows his rays give up on: the image gets darker,
// but loses the speckle of binary shadows on hairy parts.
float soft_shadow_visibility(vec4 point, vec4 normal) {
    const float shadowed = 0.2;
    vec4 to_light = u_light - point;
    float light_distance = length(to_light);
    if (light_distance < 1e-5) return 1.0;
    vec4 direction = to_light / light_distance;
    vec4 origin = point + u_shadow_bias * normal;
    float len = max(light_distance - u_shadow_bias, 0.0);
    int limit = min(u_max_iterations, u_shading_iterations);
    int steps = clamp(u_shadow_steps, 64, 192);
    float k = u_lighting.z;
    float penumbra = 1.0;
    float travel = len / float(steps);
    for (int i = 0; i < steps && travel < len - u_shadow_bias; ++i) {
        Orbit orbit = orbit_with_derivatives(origin + travel * direction, limit);
        float d = orbit_distance(orbit);
        if (orbit.escape < 0 || d <= max(0.001, 0.5 * u_shadow_bias)) return shadowed;
        penumbra = min(penumbra, k * d / travel);
        if (penumbra < 0.001) return shadowed;
        travel += min(u_coarse * clamp(0.9 * d, 0.00025, 0.25), len - travel);
    }
    penumbra = clamp(penumbra, 0.0, 1.0);
    return mix(shadowed, u_unblocked, penumbra * penumbra * (3.0 - 2.0 * penumbra));
}

// --- Global illumination -----------------------------------------------------------------

uvec3 pcg3d(uvec3 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return v;
}

// This sample's point in [0, 1)^2: the R2 sequence over the samples, shifted per pixel, so
// each pixel's samples spread evenly while neighbours differ.
vec2 gi_random() {
    // An export framed wider than the view has pixels left of and below the view's (0, 0).
    uvec3 h = pcg3d(uvec3(uvec2(ivec2(floor(gl_FragCoord.xy + u_tile))), 40503u));
    vec2 shift = vec2(h.xy >> 8u) * (1.0 / 16777216.0);
    return fract(shift + float(u_gi_sample.x) * vec2(0.7548776662, 0.5698402910));
}

// A cosine-weighted direction about the unit vector n, from u in [0, 1)^2.
vec3 cosine_direction(vec3 n, vec2 u) {
    float s = n.z >= 0.0 ? 1.0 : -1.0; // orthonormal basis (Duff et al. 2017)
    float a = -1.0 / (s + n.z);
    float b = n.x * n.y * a;
    vec3 t1 = vec3(1.0 + s * n.x * n.x * a, s * b, -s * n.x);
    vec3 t2 = vec3(b, s + n.y * n.y * a, -n.y);
    float r = sqrt(u.x), phi = 6.2831853 * u.y;
    return normalize(r * cos(phi) * t1 + r * sin(phi) * t2 + sqrt(max(1.0 - u.x, 0.0)) * n);
}

// The sky seen along direction d: u_sky, brighter towards the camera's up (as Jan's studio
// environment, fixed to the camera).
vec3 sky(vec4 d) {
    return u_sky * (0.75 + 0.25 * dot(d, u_axes[1]));
}

// Sphere-traces origin + t direction from t to t_end with the distance estimate, in at most 96
// steps: the hit's t, or -1. `normal` is the gradient at the last escaping sample.
float trace_bounce(vec4 origin, vec4 direction, float t, float t_end, out vec4 normal) {
    int limit = lighting_limit();
    Orbit outside = Orbit(-1, vec2(0.0), vec2(0.0), vec2(0.0), 0);
    normal = vec4(0.0);
    for (int i = 0; i < 96 && t <= t_end; ++i) {
        Orbit orbit = orbit_with_derivatives(origin + t * direction, limit);
        float d = orbit_distance(orbit);
        if (orbit.escape >= 0) outside = orbit;
        if (orbit.escape < 0 || d <= max(u_step, 0.002 * t)) {
            if (outside.escape >= 0) normal = orbit_gradient(outside);
            return t;
        }
        t += min(0.9 * d, 0.35);
    }
    return -1.0;
}

// The light a bounce ray brings back from the set at q: the key light (with its shadow) and
// half of the ambient share there, on the colour seen from the eye.
vec3 bounce_light(vec4 q, vec4 normal, vec4 incoming) {
    vec4 lit_normal = dot(normal, normal) > 0.0 ? normal : -incoming;
    if (dot(lit_normal, incoming) > 0.0) lit_normal = -lit_normal;
    vec3 albedo = surface_color(q, distance(q, u_eye), lit_normal);
    vec4 to_light = u_light - q;
    float light_distance = length(to_light);
    float diffuse = max(dot(lit_normal, to_light / max(light_distance, 1e-5)), 0.0);
    float visibility = 1.0;
    if (u_shadow_steps > 0 && diffuse > 0.0) visibility = shadow_visibility(q, lit_normal);
    float attenuation = 1.0 / (1.0 + 0.04 * light_distance * light_distance);
    vec3 ambient = (0.18 * attenuation + u_surface_glow) * sky(lit_normal);
    return albedo * (0.82 * diffuse * visibility * attenuation + 0.5 * ambient);
}

// The ambient light at a hit p seen along `direction`, given Jan's flat `ambient` share
// (0.18 attenuation + surface_glow): with a bounce sample, the sky (scaled by that share) or
// the light bounced off the set along one cosine-weighted direction in the view; otherwise
// the share, darkened by ambient occlusion, and tinted by the sky for the preview of a bounce.
vec3 indirect_light(vec4 p, vec4 normal, vec4 direction, float ambient) {
    vec3 n = view_normal(normal, direction);
    vec4 n4 = to_world(n);
    // Off the surface, also back towards the eye: Jan's hits (march = escape_count) lie up to
    // a step inside the set, where the normal can point anywhere, and the ray came through
    // free space.
    vec4 origin = p + u_shadow_bias * (n4 - direction);
    if (u_gi_sample.x > 0) {
        vec4 bounce = to_world(cosine_direction(n, gi_random()));
        float t_start, t_end;
        if (clip_to_sphere(origin, bounce, t_start, t_end) &&
            clip_to_divider(origin, bounce, t_start, t_end)) {
            vec4 hit_normal;
            float t = trace_bounce(origin, bounce, t_start, t_end, hit_normal);
            if (t >= 0.0) return u_lighting.w * bounce_light(origin + t * bounce, hit_normal, bounce);
        }
        return ambient * sky(bounce);
    }
    float occlusion = u_lighting.x > 0.0 ? ambient_occlusion(origin, n4) : 1.0;
    // The mean of sky() over the cosine-weighted hemisphere about n4.
    vec3 tint = u_gi_sample.x == 0 ? u_sky * (0.75 + 0.1666667 * dot(n4, u_axes[1])) : vec3(1.0);
    return ambient * occlusion * tint;
}
