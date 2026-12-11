// Colour of the complex function mesh (function3d.vert): the phase portrait of w at the
// fragment's own u (or the dropped coordinate as a hue), lit by Jan's light from
// both sides, then Jan's camera pipeline. The slice band dims or drops what lies outside
// |s - band_center| <= band_width / 2, s the dropped coordinate. With MJ_OUTPUT_VALUES the
// output is (distance from the eye or -1, s, diffuse, 1).

#include "function_common.glsl"

uniform int u_pass; // 0 background, 1 depth, 2 colour
uniform float u_scale;
uniform float u_tan_half_fov;
uniform vec3 u_light_view; // the light in view coordinates
uniform int u_color;       // FunctionColor: 0 phase, 1 the dropped coordinate
uniform int u_band;        // SliceBand: 0 off, 1 highlight, 2 only
uniform vec2 u_band_range; // (centre, half width)

in vec3 v_view;
in float v_fourth;
in vec3 v_normal;
in vec2 v_u;

layout(location = 0) out vec4 frag_color;

void main() {
    vec2 screen = (2.0 * (gl_FragCoord.xy + u_tile.xy + u_jitter) - u_resolution) / u_resolution.y;
    if (u_pass == 0) {
#ifdef MJ_OUTPUT_VALUES
        frag_color = vec4(-1.0, 0.0, 0.0, 1.0);
#else
        frag_color = vec4(camera_post(background(screen), screen), 1.0);
#endif
        return;
    }
    bool in_band = abs(v_fourth - u_band_range.x) <= u_band_range.y;
    if (u_band == 2 && !in_band) discard;
    if (u_pass == 1) {
        frag_color = vec4(0.0);
        return;
    }

    // The dropped coordinate around the colour wheel once per 2 pi: a dropped arg w colours
    // like the phase.
    vec3 albedo = u_color == 1 ? hue_color(v_fourth) : phase_color(function_w(v_u));
    if (u_band == 1 && !in_band)
        albedo = 0.45 * mix(vec3(dot(albedo, vec3(0.2126, 0.7152, 0.0722))), albedo, 0.35);
    vec3 eye = vec3(0.0, 0.0, -u_scale / u_tan_half_fov);
    vec3 to_eye = normalize(eye - v_view);
    vec3 normal = dot(v_normal, v_normal) > 0.0 ? normalize(v_normal) : to_eye;
    if (dot(normal, to_eye) < 0.0) normal = -normal; // both sides are lit
    vec3 to_light = normalize(u_light_view - v_view);
    float diffuse = max(dot(normal, to_light), 0.0);
    float specular =
        diffuse > 0.0 ? 0.25 * pow(max(dot(normal, normalize(to_light + to_eye)), 0.0), 48.0) : 0.0;
    vec3 color = albedo * (0.3 + 0.7 * diffuse) + vec3(specular);
#ifdef MJ_OUTPUT_VALUES
    frag_color = vec4(length(v_view - eye), v_fourth, diffuse, 1.0);
#else
    frag_color = vec4(camera_post(color, screen), 1.0);
#endif
}
