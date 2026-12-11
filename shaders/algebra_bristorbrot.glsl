// The Bristorbrot (Bristorbrot / Doug Bristor, bristorbrot.org) for orbit4.glsl
// (MJ_BRISTORBROT): his 3D map on (x, y, z),
//   (x, y, z) <- (x^2 - y^2 - z^2, y (2x - z), z (2x + y)) + c,
// as widely quoted (not checked against bristorbrot.org); w maps to 0, so the orbit's w is c's
// and his 3D set is the slice w = 0. Not an algebra's square, but a polynomial map with an
// exact Jacobian, which is all orbit4.glsl needs. CPU reference: bristorbrot* in
// src/core/formulas.cpp.

vec4 a_f(vec4 v) {
    return vec4(v.x * v.x - v.y * v.y - v.z * v.z, v.y * (2.0 * v.x - v.z),
                v.z * (2.0 * v.x + v.y), 0.0);
}

vec4 bristorbrot_derivative(vec4 v, vec4 d) {
    return vec4(2.0 * (v.x * d.x - v.y * d.y - v.z * d.z),
                2.0 * v.y * d.x + (2.0 * v.x - v.z) * d.y - v.y * d.z,
                2.0 * v.z * d.x + v.z * d.y + (2.0 * v.x + v.y) * d.z, 0.0);
}

mat4 a_df(vec4 v, mat4 d) {
    return mat4(bristorbrot_derivative(v, d[0]), bristorbrot_derivative(v, d[1]),
                bristorbrot_derivative(v, d[2]), bristorbrot_derivative(v, d[3]));
}

float a_degree() {
    return 2.0;
}

// A complex number for the orbit trap: x + |(y, z)| i (on y = z = 0 the map is x^2 + c_x).
vec2 a_complex(vec4 v) {
    return vec2(v.x, length(v.yz));
}

vec4 a_from_complex(vec2 z) {
    return vec4(z.x, z.y, 0.0, 0.0);
}
