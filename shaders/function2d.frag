// Phase portrait of w(u) over the u-plane (2D view of the complex function view). The u-plane
// is the frame's plane in its own coordinates: u = u_center + scale * screen position, with
// u_center = (<origin, axes[0]>, <origin, axes[1]>), so panning and zooming work as in the
// fractal view. With MJ_OUTPUT_VALUES the output is (Re w, Im w, Re u, Im u).

#include "function_common.glsl"

uniform vec2 u_center;
uniform float u_scale; // half the view height in u

layout(location = 0) out vec4 frag_color;

void main() {
    vec2 screen = (2.0 * (gl_FragCoord.xy + u_tile.xy + u_jitter) - u_resolution) / u_resolution.y;
    vec2 u = u_center + u_scale * screen;
    vec2 w = function_w(u);
#ifdef MJ_OUTPUT_VALUES
    frag_color = vec4(w, u);
#else
    frag_color = vec4(camera_post(phase_color(w), screen), 1.0);
#endif
}
