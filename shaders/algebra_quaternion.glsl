// Jan's quaternions for orbit4.glsl (MJ_QUATERNION): q = (x, y, z, w) = w + x i + y j + z k,
// w the real part (his order). CPU reference: quaternion_square* in src/core/formulas.cpp.

// q^2 = (2 w v, w^2 - |v|^2) for q = (v, w): v x v = 0.
vec4 a_square(vec4 q) {
    return vec4(2.0 * q.w * q.xyz, q.w * q.w - dot(q.xyz, q.xyz));
}

// The derivative of q^2 along d: q d + d q = 2 (w d_v + d_w v, w d_w - v . d_v).
vec4 a_square_derivative(vec4 q, vec4 d) {
    return 2.0 * vec4(q.w * d.xyz + d.w * q.xyz, q.w * d.w - dot(q.xyz, d.xyz));
}

// A complex number for q, for the orbit trap and the period colouring: w + |v| i. On the plane
// spanned by 1 and v, q^2 + c is z^2 + c' with c' that number of c, and the critical orbit of 0,
// which every attracting cycle attracts, stays in that plane.
vec2 a_complex(vec4 q) {
    return vec2(q.w, length(q.xyz));
}

// The quaternion of the complex number a + b i: (b, 0, 0, a).
vec4 a_from_complex(vec2 z) {
    return vec4(z.y, 0.0, 0.0, z.x);
}
