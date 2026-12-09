// Shows the viewer's accumulated image: the running mean of jittered frames (gpu/accumulator),
// stretched to the window when it was rendered at a lower resolution.

uniform sampler2D u_image;
uniform vec2 u_resolution; // of the window

layout(location = 0) out vec4 frag_color;

void main() {
    frag_color = vec4(texture(u_image, gl_FragCoord.xy / u_resolution).rgb, 1.0);
}
