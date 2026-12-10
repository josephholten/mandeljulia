// Voxel field for mjmesh: the (z0, c) set (with MJ_ORBIT4 an R^4 formula, orbit4.glsl)
// sampled at voxel centres of the 3D slice
// origin + span(axes[0], axes[1], axes[2]). Several z-slabs are drawn per call, side by side
// as tiles. Output (red): -1 where the orbit stays bounded, else the distance estimate
// 0.5 |z| ln|z| / |grad z| (>= 0); with MJ_OUTPUT_SOLID only whether that is at most
// u_threshold (1 or 0, for an R8 target). CPU reference: orbit_with_derivatives in
// src/core/formulas.cpp; the orbit code is that of raymarch3d.frag.

#include "complex.glsl"

uniform vec4 u_corner;       // world point of voxel (0, 0, 0)'s centre
uniform vec4 u_step_x;       // world offset to the next voxel along each slice axis
uniform vec4 u_step_y;
uniform vec4 u_step_z;
uniform ivec2 u_slab_size;   // voxels per slab along x and y
uniform int u_tiles_x;       // slabs per row of tiles
uniform int u_first_slab;    // slab of the bottom-left tile
uniform int u_max_iterations;
uniform float u_bailout2;
uniform float u_threshold;   // MJ_OUTPUT_SOLID: solid where the field is at most this (>= 0)
uniform int u_use_mask;      // 1: skip voxels whose mask texel is 0 (output 0)
uniform sampler2D u_mask;    // R8, one texel per output pixel

layout(location = 0) out vec4 frag_value;

#ifdef MJ_ORBIT4
float bailout2_at(vec4 c) {
    return u_bailout2;
}
#include "algebra.glsl"
#include "orbit4.glsl"

// The orbit's distance estimate (orbit4.glsl), or -1 if bounded.
float field(vec4 p) {
    Orbit o = orbit_with_derivatives(p, u_max_iterations);
    if (o.escape < 0) return -1.0;
    float r = length(o.z);
    // log |dz/dp|_F^2 without overflowing the sum of squares.
    vec4 m4 = max(max(abs(o.d[0]), abs(o.d[1])), max(abs(o.d[2]), abs(o.d[3])));
    float m = max(max(m4.x, m4.y), max(m4.z, m4.w));
    if (!(m > 0.0)) return 1e30; // flat orbit: far from the set
    mat4 d = o.d * (1.0 / m);
    float log_gradient2 =
        2.0 * log(m) + log(dot(d[0], d[0]) + dot(d[1], d[1]) + dot(d[2], d[2]) + dot(d[3], d[3]));
    float log_estimate =
        log(0.5 * r * log(r)) - 0.5 * log_gradient2 - 44.361419555836 * float(o.scale_exp);
    return exp(clamp(log_estimate, -80.0, 80.0));
}
#else
// The orbit with dz/dz0 and dz/dc, the derivatives kept scaled by 2^(-64 scale_exp) so they
// do not overflow fp32 (see raymarch3d.frag).
struct Orbit {
    int escape;
    vec2 z, dz0, dc;
    int scale_exp;
};

Orbit orbit_with_derivatives(vec4 p, int steps) {
    Orbit o = Orbit(-1, p.xy, vec2(1.0, 0.0), vec2(0.0), 0);
    float one = 1.0; // the "+1" of d/dc, in the scaled units
    for (int i = 0; i < steps; ++i) {
        o.dz0 = 2.0 * cmul(o.z, o.dz0);
        o.dc = 2.0 * cmul(o.z, o.dc) + vec2(one, 0.0);
        o.z = cmul(o.z, o.z) + p.zw;
        if (max(max(abs(o.dz0.x), abs(o.dz0.y)), max(abs(o.dc.x), abs(o.dc.y))) > 1.8446744e19) {
            o.dz0 *= 5.421011e-20; // 2^-64
            o.dc *= 5.421011e-20;
            one *= 5.421011e-20;
            ++o.scale_exp;
        }
        if (!(dot(o.z, o.z) <= u_bailout2)) {
            o.escape = i;
            break;
        }
    }
    return o;
}

float field(vec4 p) {
    Orbit o = orbit_with_derivatives(p, u_max_iterations);
    if (o.escape < 0) return -1.0;
    float r = length(o.z);
    // log |grad z|^2 without overflowing the sum of squares.
    float m = max(max(abs(o.dz0.x), abs(o.dz0.y)), max(abs(o.dc.x), abs(o.dc.y)));
    if (!(m > 0.0)) return 1e30; // flat orbit: far from the set
    vec2 a = o.dz0 / m, b = o.dc / m;
    float log_gradient2 = 2.0 * log(m) + log(dot(a, a) + dot(b, b));
    float log_estimate =
        log(0.5 * r * log(r)) - 0.5 * log_gradient2 - 44.361419555836 * float(o.scale_exp);
    return exp(clamp(log_estimate, -80.0, 80.0));
}
#endif // MJ_ORBIT4

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    if (u_use_mask != 0 && texelFetch(u_mask, pixel, 0).r < 0.5) {
        frag_value = vec4(0.0);
        return;
    }
    ivec2 tile = pixel / u_slab_size;
    ivec2 voxel = pixel - tile * u_slab_size;
    int slab = u_first_slab + tile.y * u_tiles_x + tile.x;
    vec4 p = u_corner + float(voxel.x) * u_step_x + float(voxel.y) * u_step_y +
             float(slab) * u_step_z;
#ifdef MJ_OUTPUT_SOLID
    frag_value = vec4(field(p) <= u_threshold ? 1.0 : 0.0, 0.0, 0.0, 1.0);
#else
    frag_value = vec4(field(p), 0.0, 0.0, 1.0);
#endif
}
