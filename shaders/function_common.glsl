// The complex function view (core/function_view.hpp), shared by function2d.frag and
// function3d.*: the user's expressions, the target coordinates of w, the phase colouring and
// Jan's camera pipeline. The renderer defines MJ_Z(u) and MJ_W(u), the expressions as GLSL
// (core/expression.cpp).

#include "complex.glsl"

uniform vec2 u_resolution;
uniform vec2 u_jitter; // sub-pixel sample offset, pixels (viewer accumulation)
// Tiled exports: the image pixel at this framebuffer's (0, 0) and the framebuffer's size.
uniform vec4 u_tile;
uniform int u_target;  // FunctionTarget: 0 cartesian, 1 polar, 2 log_polar
uniform float u_clip;  // 0: off
uniform vec2 u_bands;  // (modulus bands on, number of phase bands)
uniform float u_exposure; // 2^camera.exposure
uniform float u_contrast;
uniform float u_saturation;
uniform int u_tone_mapping; // 0 off, 1 Reinhard, 2 ACES fit
uniform float u_vignette;

vec2 function_z(vec2 u) {
    return MJ_Z(u);
}

vec2 function_w(vec2 u) {
    return MJ_W(u);
}

// w in the target coordinates: (Re w, Im w), (|w|, arg w) or (log |w|, arg w), clipped.
vec2 target_coordinates(vec2 w) {
    vec2 t = w;
    if (u_target != 0) {
        float r = c_modulus(w);
        t = vec2(u_target == 1 ? r : log(r), atan(w.y, w.x));
    }
    if (u_clip > 0.0) {
        t.x = clamp(t.x, -u_clip, u_clip);
        if (u_target == 0) t.y = clamp(t.y, -u_clip, u_clip);
    }
    return t;
}

// The world point of parameter u: (Re z, Im z, target coordinates of w).
vec4 surface_point(vec2 u) {
    return vec4(function_z(u), target_coordinates(function_w(u)));
}

// Wegert's enhanced phase portrait: the hue is arg w (hue_color), darkened towards the start
// of each band: one per doubling of |w| (zeros and poles are where the bands crowd), and
// u_bands.y sectors of the phase.
// The colour wheel: red at 0, yellow, green, cyan, blue, magenta, red at 2 pi.
vec3 hue_color(float angle) {
    float hue = fract(angle / (2.0 * C_PI));
    return clamp(abs(mod(6.0 * hue + vec3(0.0, 4.0, 2.0), 6.0) - 3.0) - 1.0, 0.0, 1.0);
}

// Clipped points (target coordinates at +-u_clip) get no modulus bands: they are flat.
vec3 phase_color(vec2 w) {
    float hue = fract(atan(w.y, w.x) / (2.0 * C_PI));
    vec3 color = hue_color(atan(w.y, w.x));
    float shade = 1.0;
    vec2 t = target_coordinates(w);
    bool flat_ = u_clip > 0.0 && (abs(t.x) >= u_clip || (u_target == 0 && abs(t.y) >= u_clip));
    if (u_bands.x > 0.5 && !flat_) shade *= 0.68 + 0.32 * fract(log2(c_modulus(w)));
    if (u_bands.y > 0.5) shade *= 0.68 + 0.32 * fract(u_bands.y * hue);
    return color * shade;
}

// Jan's 3D background: a dark blue gradient.
vec3 background(vec2 screen) {
    float g = 0.5 + 0.5 * screen.y;
    return vec3(0.008 + 0.012 * g, 0.012 + 0.016 * g, 0.028 + 0.035 * g);
}

// Jan's camera pipeline (as in raymarch3d.frag): exposure, saturation, contrast about 0.18,
// tone mapping, vignette. `screen` is in [-1, 1] vertically, x scaled by the aspect ratio.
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
