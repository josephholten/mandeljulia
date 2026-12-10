// Bloom (atmosphere.bloom, gpu/bloom.cpp): one halving step of the dual-filter blur (Bjørge,
// "Bandwidth-efficient rendering", SIGGRAPH 2015). The first step, from the finished image,
// also keeps only what exceeds the threshold, with a soft knee.

uniform sampler2D u_image;
uniform vec2 u_resolution; // of this level
uniform vec2 u_texel;      // texel size of u_image
uniform vec4 u_bloom;      // threshold, knee, 0, 1 on the first step (else 0)

layout(location = 0) out vec4 frag_color;

vec3 bright(vec3 color) {
    color = clamp(color, vec3(0.0), vec3(64.0)); // also NaN; half floats end at 65504
    float b = max(color.r, max(color.g, color.b));
    float threshold = u_bloom.x, knee = u_bloom.y;
    float soft = clamp(b - threshold + knee, 0.0, 2.0 * knee);
    soft = soft * soft / (4.0 * knee + 1e-5);
    return color * (max(soft, b - threshold) / max(b, 1e-5));
}

vec3 tap(vec2 uv) {
    vec3 color = texture(u_image, uv).rgb;
    return u_bloom.w > 0.5 ? bright(color) : color;
}

void main() {
    vec2 uv = gl_FragCoord.xy / u_resolution;
    vec3 sum = 4.0 * tap(uv) + tap(uv - u_texel) + tap(uv + u_texel)
             + tap(uv + vec2(u_texel.x, -u_texel.y)) + tap(uv - vec2(u_texel.x, -u_texel.y));
    frag_color = vec4(sum / 8.0, 1.0);
}
