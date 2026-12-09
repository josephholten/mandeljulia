// Escape-time image of a 2D slice of the (z0, c) set in C^2 = R^4.
// World point p = (Re z0, Im z0, Re c, Im c); the slice is origin + span(axes[0], axes[1]).

#include "complex.glsl"
#include "palette.glsl"

uniform vec4 u_origin;
uniform mat4 u_axes;     // columns: frame axes in world coordinates
uniform float u_scale;   // half the view height, world units
uniform vec2 u_resolution;
uniform int u_max_iterations;
uniform float u_bailout2;
uniform vec2 u_palette;  // (frequency, phase)

layout(location = 0) out vec4 frag_color;

void main() {
    vec2 uv = (2.0 * gl_FragCoord.xy - u_resolution) / u_resolution.y;
    vec4 p = u_origin + u_scale * (uv.x * u_axes[0] + uv.y * u_axes[1]);

    vec2 z = p.xy;
    vec2 c = p.zw;
    float r2 = dot(z, z);
    int n = 0;
    for (; n < u_max_iterations && r2 <= u_bailout2; ++n) {
        z = cmul(z, z) + c;
        r2 = dot(z, z);
    }
    if (r2 <= u_bailout2) {
        frag_color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    // Continuous escape count: n + 1 - log2(ln|z_n|), exact in the limit of large bailout.
    float smooth_n = float(n) + 1.0 - log2(0.5 * log(r2));
    frag_color = vec4(palette(u_palette.x * smooth_n + u_palette.y), 1.0);
}
