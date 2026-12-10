// Jan's materials and floor: the MJ_OPTICS variant of raymarch3d.frag, built only when a state
// uses them (material.mode other than standard, or floor.enabled), so the plain shader stays
// small. Included in place of its shade_ray.
//
// As in Jan's deferred renderer (MandelJulia.py: GBUFFER_LIGHTING, fractal_de_reflection,
// GBUFFER_FINAL_COMPOSITE): the primary hit is lit as before, non-standard materials add a
// Blinn-Phong highlight, and a reflected ray is traced against the fractal, the floor and the
// light, ending in his studio environment. One loop follows the primary ray and up to
// u_bounces reflections, so the march, shadow and colouring code is instantiated once.

uniform int u_material;         // material.mode: 0 standard, 1 metallic, 2 dielectric, 3 glass,
                                // 4 mirror
uniform vec4 u_material_params; // roughness, ior, reflection strength, transmission
uniform int u_bounces;          // reflected rays after the primary one
uniform int u_floor_mode;       // floor.mode: 0 standard, 1 metallic, 2 mirror; -1 no floor
uniform vec4 u_floor_params;    // height, roughness, reflection strength, shadows (0 or 1)
uniform vec3 u_floor_color;

// Jan's studio environment, fixed to the camera: a sky gradient, a softbox above and a strip
// to the left. Roughness widens and dims them (instead of tracing many rays).
vec3 studio_environment(vec4 direction, float roughness) {
    float h = dot(direction, u_axes[1]);
    float r = clamp(roughness, 0.0, 1.0);
    vec3 env = mix(vec3(0.010, 0.014, 0.025), vec3(0.30, 0.37, 0.50), smoothstep(-0.42, 0.72, h));
    float box = (h - 0.48) * mix(7.0, 1.6, r);
    float strip_x = (dot(direction, u_axes[0]) + 0.42) * mix(13.0, 3.0, r);
    float strip_y = (h - 0.02) * mix(4.0, 1.8, r);
    return env + vec3(0.76, 0.84, 0.98) * exp(-box * box) * mix(0.92, 0.36, r)
         + vec3(0.22, 0.27, 0.36) * exp(-strip_x * strip_x - strip_y * strip_y);
}

float schlick_fresnel(float cosine, float ior) {
    float f0 = (ior - 1.0) / (ior + 1.0);
    f0 *= f0;
    return f0 + (1.0 - f0) * pow(1.0 - clamp(cosine, 0.0, 1.0), 5.0);
}

// The floor y = height, seen only from above; -1 if missed.
float intersect_floor(vec4 origin, vec4 direction) {
    float height = u_floor_params.x;
    if (u_floor_mode < 0 || origin.y <= height + 1e-4 || direction.y >= -1e-7) return -1.0;
    float t = (height - origin.y) / direction.y;
    return t > 0.0025 && kept(origin + t * direction) ? t : -1.0;
}

// Jan's traceGlassTransmission for the fractal: refract into the set, then march back from
// the far side of the bounding sphere towards the entry to find where the refracted ray
// leaves the set (a cheap escape test, verified with more iterations, then bisected), refract
// out there and look up the environment, tinted and absorbed with the length inside.
// `found` is false if the budget runs out or the light is totally reflected.
vec3 glass_transmission(vec4 entry, vec4 incident, vec4 facing, float ior, float roughness,
                        float transmission, out bool found) {
    found = false;
    vec4 inside = refract(incident, facing, 1.0 / ior);
    if (dot(inside, inside) < 1e-8) return vec3(0.0);
    const float epsilon = 0.03; // Jan: 1.5 * his normal epsilon
    vec4 origin = entry + epsilon * inside;
    float clip_start = 0.0, clip_end = u_max_distance;
    if (!clip_to_divider(origin, inside, clip_start, clip_end)) return vec3(0.0);
    origin += clip_start * inside;
    float b = dot(origin, inside);
    float discriminant = b * b - (dot(origin, origin) - u_bound_radius * u_bound_radius);
    if (discriminant <= 1e-8) return vec3(0.0);
    float far_t = min(-b + sqrt(discriminant), clip_end - clip_start);
    if (far_t <= epsilon) return vec3(0.0);
    vec4 far_origin = origin + max(far_t - epsilon, 0.0) * inside;
    float total = max(far_t - 2.0 * epsilon, 0.0);

    const int path_steps = 80; // Jan's GLASS_PATH_STEPS and GLASS_ITERATION_CAP
    int low = min(u_max_iterations, 64);
    int verify = min(u_max_iterations, max(3 * low, 192));
    float travel = 0.0, outside_t = 0.0;
    bool exit_found = false;
    for (int step = 0; step < path_steps && travel <= total; ++step) {
        vec4 q = far_origin - travel * inside;
        int escape = escape_step(q, low);
        if (escape < 0) {
            escape = escape_step(q, verify);
            if (escape < 0) {
                float inside_t = travel;
                if (step > 0)
                    for (int i = 0; i < 5; ++i) {
                        float middle = 0.5 * (outside_t + inside_t);
                        if (escape_step(far_origin - middle * inside, verify) < 0)
                            inside_t = middle;
                        else
                            outside_t = middle;
                    }
                travel = step > 0 ? 0.5 * (outside_t + inside_t) : travel;
                exit_found = true;
                break;
            }
        }
        outside_t = travel;
        float base_step = max(total / float(path_steps), 0.006);
        float adaptive = mix(0.12, 0.018, clamp(float(escape) / float(max(low, 1)), 0.0, 1.0));
        travel = min(travel + max(base_step, min(adaptive, 1.5 * base_step)), total + 1e-5);
    }
    if (!exit_found) return vec3(0.0);

    vec4 exit_point = far_origin - travel * inside;
    vec4 normal = orbit_gradient(
        orbit_with_derivatives(exit_point, max(1, min(u_max_iterations, u_shading_iterations))));
    if (dot(normal, inside) > 0.0) normal = -normal;
    vec4 outgoing = refract(inside, normal, ior);
    if (dot(normal, normal) == 0.0 || dot(outgoing, outgoing) < 1e-8) return vec3(0.0);
    vec3 absorption =
        exp(-vec3(0.42, 0.18, 0.08) * (1.0 - transmission) * length(exit_point - entry));
    found = true;
    return studio_environment(outgoing, roughness) * mix(vec3(1.0), u_mono_color, 0.20)
         * absorption * (1.0 - schlick_fresnel(-dot(inside, normal), ior));
}

// Jan's reflections are screen-space: a reflected ray finds a hit only where his G-buffer
// holds a point within max(0.045, 0.018 travel) of it, so only where the camera sees the set
// (from either side of a sheet thinner than that). Elsewhere, as under the set in a mirror
// floor seen from above, it shows the environment.
bool seen_from_eye(vec4 p, float travel) {
    vec4 to_eye = u_eye - p;
    float len = length(to_eye);
    vec4 direction = to_eye / max(len, 1e-6);
    float t_start, t_end;
    if (!clip_to_sphere(p, direction, t_start, t_end)) return true;
    t_start = max(t_start, max(0.045, 0.018 * travel));
    t_end = min(t_end, len);
    if (!clip_to_divider(p, direction, t_start, t_end) || t_start >= t_end) return true;
    return !march(p, direction, t_start, t_end, min(u_max_steps, 192)).hit;
}

#ifdef MJ_GHOST_RAYS
#include "ghost_rays.glsl"
#endif

vec3 shade_ray(vec4 origin, vec4 direction, vec2 screen) {
    int material = u_material;
    float material_roughness = u_material_params.x;
    float ior = max(u_material_params.y, 1.001);
    float strength = u_material_params.z;
    float transmission = u_material_params.w;
    atmosphere_begin();
    vec4 primary_origin = origin, primary_direction = direction;
    float depth = -1.0; // where the primary ray ends; -1 on a miss
    vec3 glow = light_glow(origin, direction);
    vec3 radiance = vec3(0.0);
    vec3 weight = vec3(1.0);              // of what the current ray sees
    float roughness = material_roughness; // of the environment it may end in

    for (int bounce = 0; bounce <= u_bounces; ++bounce) {
        bool primary = bounce == 0;
        float t_start, t_end;
        Hit hit = Hit(false, 0.0, vec4(0.0), 0);
        bool in_bound = clip_to_sphere(origin, direction, t_start, t_end);
        if (!primary) t_start = max(t_start, 0.003);
        in_bound = in_bound && clip_to_divider(origin, direction, t_start, t_end);
        if (in_bound)
            hit = march(origin, direction, t_start, t_end,
                        primary ? u_max_steps : min(u_max_steps, 192));
        float light_t = in_bound || !primary ? intersect_light(origin, direction) : -1.0;
        float floor_t = intersect_floor(origin, direction);
        float surface_t = hit.hit ? hit.t : 1e30;
        if (light_t >= 0.0 && light_t <= u_max_distance && light_t < surface_t &&
            (floor_t < 0.0 || light_t < floor_t)) {
            if (primary) depth = light_t;
            vec3 light = shade_light(origin + light_t * direction);
#ifdef MJ_GHOST_RAYS
            if (primary) light = ghost_rays(light, origin, direction, false, vec4(0.0));
#endif
            radiance += weight * light;
            weight = vec3(0.0);
            break;
        }
        bool on_floor = floor_t >= 0.0 && floor_t < surface_t;
        if (!primary && hit.hit && !on_floor && !seen_from_eye(origin + hit.t * direction, hit.t))
            hit.hit = false; // and, as for Jan, no look further along the ray
        if (!hit.hit && !on_floor) {
            vec3 seen = primary ? background(screen) + glow : studio_environment(direction, roughness);
#ifdef MJ_GHOST
            if (primary) seen = ghost(seen, false);
#endif
#ifdef MJ_GHOST_RAYS
            if (primary) seen = ghost_rays(seen, origin, direction, false, vec4(0.0));
#endif
            radiance += weight * seen;
            weight = vec3(0.0);
            break;
        }

        // Direct light, as in shade_ray of the plain shader. Jan's reflections are screen-space:
        // a reflected ray picks up the colour his G-buffer has where it hits, that is, the set
        // as the camera sees it there. So reflected hits are lit as seen from the eye too (for
        // the thin sheets of the set, from its lit side: a faint, light reflection of the set
        // in a mirror floor rather than its dark underside).
        float t = on_floor ? floor_t : hit.t;
        if (primary) depth = t;
        vec4 p = origin + t * direction;
        vec4 normal = on_floor ? vec4(0.0, 1.0, 0.0, 0.0) : hit.normal;
        vec4 facing = dot(normal, direction) > 0.0 ? -normal : normal;
        vec4 lit_normal = primary || dot(normal, u_eye - p) >= 0.0 ? normal : -normal;
        vec3 albedo = on_floor ? u_floor_color
                               : surface_color(p, primary ? t : distance(p, u_eye), normal);
#ifdef MJ_GHOST
        if (primary && !on_floor) albedo = ghost(albedo, true);
#endif
        if (primary && !on_floor) albedo += 0.025 * glow;
#ifdef MJ_GHOST_RAYS
        if (primary) albedo = ghost_rays(albedo, origin, direction, true, p);
#endif
        vec4 to_light = u_light - p;
        float light_distance = length(to_light);
        vec4 light_direction = to_light / max(light_distance, 1e-5);
        // Jan's deferred pass lights a hit even with the light cut away (his shadow test then
        // darkens it).
        float diffuse = max(dot(lit_normal, light_direction), 0.0);
        float visibility = 1.0;
        if (u_shadow_steps > 0 && diffuse > 0.0 && (!on_floor || u_floor_params.w > 0.5))
            visibility = shadow_visibility(p, lit_normal);
        vec3 lit = albedo * (0.18 + 0.82 * diffuse * visibility)
                 / (1.0 + 0.04 * light_distance * light_distance);
        lit += albedo * u_surface_glow;
#ifdef MJ_LIGHTING
        if (primary) { // the extra lighting (lighting.glsl), on the primary hit only
            float attenuation = 1.0 / (1.0 + 0.04 * light_distance * light_distance);
            lit = albedo * (0.82 * diffuse * visibility * attenuation
                            + indirect_light(p, lit_normal, direction,
                                             0.18 * attenuation + u_surface_glow));
        }
#endif
        if (primary) {
            g_values = vec4(on_floor ? -1.0 : hit.t, diffuse, visibility, float(hit.steps));
        }

        // How much of the reflected ray this hit shows, and tinted how.
        float amount = 0.0;
        vec3 tint = vec3(1.0);
        if (on_floor) {
            if (primary && u_floor_mode > 0) {
                amount = clamp(u_floor_params.z / 3.0, 0.0, 1.0);
                tint = u_floor_color;
                if (u_floor_mode == 1) {
                    amount *= 0.86;
                    tint = mix(vec3(0.70), u_floor_color, 0.72);
                }
            }
        } else if (material != 0) {
            float fresnel = schlick_fresnel(-dot(direction, facing), ior);
            if (primary) {
                vec4 half_sum = light_direction - direction;
                if (diffuse > 0.0 && dot(half_sum, half_sum) > 1e-8)
                    lit += pow(max(dot(normal, normalize(half_sum)), 0.0),
                               mix(96.0, 5.0, material_roughness)) *
                           strength * 0.35;
                if (material == 1) {
                    amount = clamp((0.28 + 0.55 * fresnel) * strength, 0.0, 0.96);
                    tint = mix(vec3(0.92, 0.95, 1.0), albedo, 0.78);
                } else if (material == 2) {
                    amount = clamp(fresnel * strength, 0.0, 0.90);
                } else if (material == 3) {
                    float s = clamp(strength / 3.0, 0.0, 1.0);
                    amount = clamp(s * mix(fresnel, 0.92, s), 0.0, 0.92);
                    bool found;
                    vec3 through = glass_transmission(p, direction, facing, ior,
                                                      material_roughness, transmission, found);
                    lit = found ? through
                                : lit * mix(vec3(1.0), u_mono_color, 0.22)
                                      * mix(0.72, 1.0, transmission);
                } else {
                    amount = clamp(strength / 3.0, 0.0, 1.0);
                    tint = albedo;
                }
            } else if (material == 1) {
                amount = clamp((0.38 + 0.48 * fresnel) * strength * 0.55, 0.0, 0.94);
            } else if (material == 2) {
                amount = clamp(fresnel * strength, 0.0, 0.90);
            } else if (material == 3) {
                amount = clamp(mix(fresnel, 0.22, transmission), 0.02, 0.82);
            } else {
                amount = clamp(strength / 3.0, 0.0, 1.0);
            }
        }
        radiance += weight * lit * (1.0 - amount);
        weight *= amount * tint;
        if (max(weight.r, max(weight.g, weight.b)) < 0.004) {
            weight = vec3(0.0);
            break;
        }
        direction = normalize(reflect(direction, facing));
        origin = p + (primary ? 0.012 : 0.0035) * facing + (primary ? 0.0 : 0.0035) * direction;
        roughness = on_floor ? u_floor_params.y : max(roughness, material_roughness);
    }
    return atmosphere(radiance + weight * studio_environment(direction, roughness),
                      primary_origin, primary_direction, depth < 0.0 ? u_max_distance : depth,
                      screen);
}
