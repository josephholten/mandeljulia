// Bicomplex numbers (tessarines) for orbit4.glsl (MJ_BICOMPLEX), in the quaternions'
// coordinates: (x, y, z, w) = w + x i + y j + z k with i^2 = j^2 = -1 and k = i j = j i
// (k^2 = +1), so z = z1 + z2 j with z1 = w + x i, z2 = y + z i. f(z) = z^2. The product is
// commutative and z^2 + c is holomorphic in it: the derivative along d is 2 z d. CPU reference:
// bicomplex_multiply in src/core/formulas.cpp.

// (a1 + a2 j)(b1 + b2 j) = (a1 b1 - a2 b2) + (a1 b2 + a2 b1) j.
vec4 b_multiply(vec4 a, vec4 b) {
    vec2 a1 = a.wx, a2 = a.yz, b1 = b.wx, b2 = b.yz;
    vec2 p1 = cmul(a1, b1) - cmul(a2, b2);
    vec2 p2 = cmul(a1, b2) + cmul(a2, b1);
    return vec4(p1.y, p2.x, p2.y, p1.x);
}

vec4 a_f(vec4 z) {
    return b_multiply(z, z);
}

mat4 a_df(vec4 z, mat4 d) {
    vec4 two_z = 2.0 * z;
    return mat4(b_multiply(two_z, d[0]), b_multiply(two_z, d[1]), b_multiply(two_z, d[2]),
                b_multiply(two_z, d[3]));
}

float a_degree() {
    return 2.0;
}

// A complex number for z, for the orbit trap: w + |(x, y, z)| i, as for the quaternions. (No
// period colouring: the bicomplex z^2 + c is two complex ones, on z1 -+ i z2.)
vec2 a_complex(vec4 z) {
    return vec2(z.w, length(z.xyz));
}

vec4 a_from_complex(vec2 z) {
    return vec4(z.y, 0.0, 0.0, z.x);
}
