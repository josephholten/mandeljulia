// Bloom (gpu/bloom.cpp): the image, stretched over the output as by present.frag, plus the
// blur of its bright parts, upsampled from the finest level of the chain.

#include "bloom.glsl"

uniform sampler2D u_image;       // the finished image
uniform sampler2D u_bloom_image; // the finest bloom level
uniform vec2 u_resolution;       // of the output
uniform vec2 u_texel;            // texel size of u_bloom_image
uniform vec4 u_bloom;            // 0, 0, strength / total weight of the levels, 0

layout(location = 0) out vec4 frag_color;

void main() {
    vec2 uv = gl_FragCoord.xy / u_resolution;
    vec3 color = texture(u_image, uv).rgb + u_bloom.z * bloom_upsample(u_bloom_image, uv, u_texel);
    frag_color = vec4(color, 1.0);
}
