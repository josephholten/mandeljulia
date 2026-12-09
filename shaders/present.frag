// Shows the viewer's accumulated image: the running mean of jittered frames (gpu/accumulator).

uniform sampler2D u_image;

layout(location = 0) out vec4 frag_color;

void main() {
    frag_color = vec4(texelFetch(u_image, ivec2(gl_FragCoord.xy), 0).rgb, 1.0);
}
