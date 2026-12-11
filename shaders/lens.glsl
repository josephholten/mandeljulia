// Jan's lens for raymarch3d.frag, built as the raymarch3d_lens program (MJ_LENS) so the
// plain view keeps its lean perspective camera: projections, radial distortion, a thin lens
// for depth of field and chromatic aberration.

uniform float u_scale;          // frame.scale: half the view height at the origin
uniform int u_projection;       // lens.projection, in k_projection_names order
uniform float u_morph;          // lens.morph: 0 perspective, 1 parallel, 2 reverse
uniform float u_distortion;     // lens.distortion: < 0 barrel, > 0 pincushion
uniform float u_aperture;       // lens radius (0: pinhole)
uniform float u_focus_distance; // from the eye along the view axis
uniform ivec2 u_lens;           // this draw's lens sample: index, of total
uniform float u_chromatic;      // chromatic aberration: this draw's outward shift, pixels

float camera_hash(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

// Lens sample `index` of `total` on the unit disk: a golden-angle spiral rotated per pixel
// (Jan's diskLensSample), so samples spread evenly while the viewer accumulates them.
vec2 lens_sample(int index, int total) {
    float radius = sqrt((float(index) + 0.5) / float(max(total, 1)));
    float angle = float(index) * 2.39996323 + camera_hash(floor(gl_FragCoord.xy + u_tile)) * 6.28318531;
    return radius * vec2(cos(angle), sin(angle));
}

// Jan's projections (renderScene), on mj's camera: the eye u_eye, the view axes, and for the
// parallel ones a window of half-height frame.scale, so they frame the same region.
void camera_ray(vec2 screen, out vec4 origin, out vec4 direction) {
    float t = u_tan_half_fov;
    vec2 local = screen * t; // perspective direction, per unit of forward
    vec2 offset = vec2(0.0); // parallel offset in the image plane
    origin = u_eye;
    if (u_projection == 0) {
        direction = normalize(t * (screen.x * u_axes[0] + screen.y * u_axes[1]) + u_axes[2]);
        return;
    }
    direction = u_axes[2];
    if (u_projection == 1) { // orthographic
        offset = screen * u_scale;
        local = vec2(0.0);
    } else if (u_projection == 2 || u_projection == 3) { // isometric along (1,1,1,1), oblique
        vec4 forward = u_projection == 2 ? u_axes * vec4(0.5) : normalize(u_axes * vec4(0.5, 0.0, 1.0, 0.0));
        vec4 right = u_projection == 2 ? u_axes * vec4(0.70710678, -0.70710678, 0.0, 0.0) : u_axes[0];
        vec4 up = u_projection == 2 ? u_axes * vec4(0.40824829, 0.40824829, -0.81649658, 0.0) : u_axes[1];
        float d = u_scale / t; // the eye's distance to the origin
        origin = u_eye + d * u_axes[2] - d * forward + u_scale * (screen.x * right + screen.y * up);
        direction = forward;
        return;
    } else if (u_projection == 4) { // curvilinear: equidistant fisheye
        float radial = length(screen);
        float theta = min(radial * atan(t), 1.553343);
        vec2 unit = radial > 1e-6 ? screen / radial : vec2(0.0);
        direction = normalize(sin(theta) * (unit.x * u_axes[0] + unit.y * u_axes[1])
                              + cos(theta) * u_axes[2]);
        return;
    } else if (u_projection == 5) { // reverse: rays converge towards a point beyond the set
        offset = screen * u_scale;
        local = -offset / max(2.0, 0.75 * u_max_distance);
    } else if (u_projection == 6) { // morph: perspective -> parallel -> reverse
        float m = clamp(u_morph, 0.0, 2.0);
        float parallel = smoothstep(0.0, 1.0, m), reverse = smoothstep(1.0, 2.0, m);
        offset = screen * u_scale * parallel;
        local = screen * (t * (1.0 - parallel) - u_scale * reverse / max(2.0, 0.75 * u_max_distance));
    }
    origin += offset.x * u_axes[0] + offset.y * u_axes[1];
    direction = normalize(local.x * u_axes[0] + local.y * u_axes[1] + u_axes[2]);
}

// The colour of one camera sample at `pixel` (window coordinates), after the camera pipeline.
vec3 camera_sample(vec2 pixel, int lens_index) {
    vec2 screen = 2.0 * pixel / u_resolution - 1.0;
    screen.x *= u_resolution.x / u_resolution.y;
    vec2 lens_screen = screen * (1.0 + u_distortion * dot(screen, screen) * 0.18);
    vec4 origin, direction;
    camera_ray(lens_screen, origin, direction);
    if (u_aperture > 0.0) { // thin lens: rays through the disk meet on the focus plane
        float along = dot(direction, u_axes[2]);
        vec4 focus = origin + (u_focus_distance / max(along, 1e-4)) * direction;
        vec2 lens = u_aperture * lens_sample(lens_index, u_lens.y);
        origin += lens.x * u_axes[0] + lens.y * u_axes[1];
        direction = normalize(focus - origin);
    }
    // For the surface lines (coloring.glsl): the pixel size of the parallel projections.
    float parallel = u_projection == 1 || u_projection == 2 || u_projection == 3 ||
                     u_projection == 5 ? 1.0
                   : u_projection == 6 ? smoothstep(0.0, 1.0, clamp(u_morph, 0.0, 2.0)) : 0.0;
    g_ray_direction = direction;
    g_pixel_spread = vec2(parallel * u_scale, (1.0 - parallel) * u_tan_half_fov) * 2.0 / u_resolution.y;
    return camera_post(shade_ray(origin, direction, screen), screen);
}

// The colour of this draw's camera sample. One sample per draw: the renderer draws
// depth-of-field samples and the colour channels of chromatic aberration as passes of their
// own (see Renderer::draw).
vec3 lens_color() {
    vec2 pixel = gl_FragCoord.xy + u_tile + u_jitter;
    // Chromatic aberration as Jan's: red from a sample shifted outwards, blue inwards.
    vec2 radial = pixel - 0.5 * u_resolution;
    if (u_chromatic != 0.0 && dot(radial, radial) > 1e-12) pixel += normalize(radial) * u_chromatic;
    return camera_sample(pixel, u_lens.x);
}
