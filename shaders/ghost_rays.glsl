// Jan's ghost-ray overlay of the missing 4D direction (GHOST_OVERLAY_*, his
// blendMissingDirectionGhosts) for raymarch3d.frag, built as the raymarch3d_*ghostrays
// programs (MJ_GHOST_RAYS) so views without it run the plain shader. Included before
// shade_ray (in raymarch3d.frag, or in optics.glsl after the floor), which calls ghost_rays()
// on what the camera ray sees.
//
// The view spans axes[0..2]; axes[3] is the direction it leaves out. Per pixel, `count` rays
// on each side tilt from the camera ray towards +-axes[3] by angle * k / count, k = 1..count,
// and leave the slice: what they hit is the set in the neighbouring slices. Each hit adds its
// unlit colour (as Jan's G-buffer stores it) with weight strength * exp(-0.72 * separation)
// from the camera ray's hit, or 0.22 * strength where that missed, divided by count and at
// most 0.38; the weighted mean is mixed into the camera ray's colour by the summed weights, at
// most 0.48. As in his deferred renderer, a hit pixel mixes it into the albedo before
// lighting, any other pixel into its final colour.

uniform vec3 u_ghost_rays; // strength, angle in radians, rays per side

// The unlit colour a ghost ray sees, as Jan's G-buffer pass returns it, and where: the
// surface's albedo or the floor's colour; false if it hits nothing, or the light first.
bool ghost_ray_albedo(vec4 origin, vec4 direction, out vec3 albedo, out vec4 point) {
    albedo = vec3(0.0);
    point = vec4(0.0);
    float t_start, t_end;
    Hit hit = Hit(false, 0.0, vec4(0.0), 0);
    float light_t = -1.0;
    bool in_bound = clip_to_sphere(origin, direction, t_start, t_end) &&
                    clip_to_divider(origin, direction, t_start, t_end);
    if (in_bound) {
        hit = march(origin, direction, t_start, t_end, u_max_steps);
        light_t = intersect_light(origin, direction);
    }
    float t = hit.hit ? hit.t : 1e30;
    bool on_floor = false;
#ifdef MJ_OPTICS
    float floor_t = intersect_floor(origin, direction);
    if (floor_t >= 0.0 && floor_t < t) {
        t = floor_t;
        on_floor = true;
    }
#endif
    if (t >= 1e30 || (light_t >= 0.0 && light_t <= u_max_distance && light_t < t)) return false;
    point = origin + t * direction;
#ifdef MJ_OPTICS
    if (on_floor) {
        albedo = u_floor_color;
        return true;
    }
#endif
    albedo = surface_color(point, t, hit.normal);
#ifdef MJ_GHOST
    albedo = ghost(albedo, true);
#endif
    albedo += 0.025 * light_glow(origin, direction);
    return true;
}

// `color` seen along the camera ray (origin, direction) with the ghost rays mixed in: the
// albedo at `hit_point` if the ray hits the set or the floor there, else its final colour.
vec3 ghost_rays(vec3 color, vec4 origin, vec4 direction, bool hit, vec4 hit_point) {
    float strength = u_ghost_rays.x;
    int count = int(u_ghost_rays.z + 0.5);
    vec3 sum = vec3(0.0);
    float weight_sum = 0.0;
    for (int side = 0; side < 2; ++side) {
        vec4 away = side == 0 ? u_axes[3] : -u_axes[3];
        for (int k = 1; k <= count; ++k) {
            float angle = u_ghost_rays.y * float(k) / float(count);
            vec4 tilted = normalize(cos(angle) * direction + sin(angle) * away);
            vec3 albedo;
            vec4 point;
            if (!ghost_ray_albedo(origin, tilted, albedo, point)) continue;
            float weight = hit ? strength * exp(-0.72 * distance(point, hit_point))
                               : 0.22 * strength;
            weight = clamp(weight / float(count), 0.0, 0.38);
            sum += weight * albedo;
            weight_sum += weight;
        }
    }
    return weight_sum > 1e-6 ? mix(color, sum / weight_sum, min(weight_sum, 0.48)) : color;
}
