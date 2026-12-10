// Bloom (gpu/bloom.cpp): one doubling step of the dual-filter blur, added (blending) onto the
// level above, so each level ends up holding the sum of the blurs of all coarser ones.

#include "bloom.glsl"

uniform sampler2D u_image; // the level below
uniform vec2 u_resolution; // of this level
uniform vec2 u_texel;      // texel size of u_image

layout(location = 0) out vec4 frag_color;

void main() {
    frag_color = vec4(bloom_upsample(u_image, gl_FragCoord.xy / u_resolution, u_texel), 1.0);
}
