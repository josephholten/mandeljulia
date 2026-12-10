// The dual filter's upsampling tent (Bjørge 2015) at uv, from a level with texel size `texel`
// (bloom_up.frag, bloom_present.frag).
vec3 bloom_upsample(sampler2D level, vec2 uv, vec2 texel) {
    vec2 h = 0.5 * texel;
    vec3 sum = texture(level, uv + vec2(-2.0 * h.x, 0.0)).rgb
             + texture(level, uv + vec2(2.0 * h.x, 0.0)).rgb
             + texture(level, uv + vec2(0.0, -2.0 * h.y)).rgb
             + texture(level, uv + vec2(0.0, 2.0 * h.y)).rgb;
    sum += 2.0 * (texture(level, uv + vec2(-h.x, h.y)).rgb + texture(level, uv + h).rgb
                + texture(level, uv + vec2(h.x, -h.y)).rgb + texture(level, uv - h).rgb);
    return sum / 12.0;
}
