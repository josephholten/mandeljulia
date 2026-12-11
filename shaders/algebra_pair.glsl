// The complex pair variants for orbit4.glsl (MJ_PAIR): z in C on the world point (z0, c),
// f(z) = g(z)^n with n = u_power and the fold g: the identity (MJ_POWER, z^n + c),
// |Re z| + |Im z| i (MJ_BURNING_SHIP) or conj(z) (MJ_TRICORN). The derivative of f along d is
// n g(z)^(n-1) g'(z) d, with g' the fold's diagonal Jacobian; for the folds f is not
// holomorphic, and the Jacobian dz/dp is the real 2 x 4 matrix. CPU reference: Formula4 in
// src/core/formulas.cpp.

uniform int u_power; // n >= 2

vec2 fold(vec2 z) {
#if defined(MJ_BURNING_SHIP)
    return abs(z);
#elif defined(MJ_TRICORN)
    return vec2(z.x, -z.y);
#else
    return z;
#endif
}

vec2 fold_derivative(vec2 z, vec2 d) {
#if defined(MJ_BURNING_SHIP)
    return sign(z) * d;
#elif defined(MJ_TRICORN)
    return vec2(d.x, -d.y);
#else
    return d;
#endif
}

// g^(n-1), from which f and its derivative follow.
vec2 power_but_one(vec2 g) {
    vec2 r = vec2(1.0, 0.0);
    for (int i = 1; i < u_power; ++i) r = cmul(r, g);
    return r;
}

vec2 a_f(vec2 z) {
    vec2 g = fold(z);
    return cmul(power_but_one(g), g);
}

mat4x2 a_df(vec2 z, mat4x2 d) {
    vec2 m = float(u_power) * power_but_one(fold(z));
    return mat4x2(cmul(m, fold_derivative(z, d[0])), cmul(m, fold_derivative(z, d[1])),
                  cmul(m, fold_derivative(z, d[2])), cmul(m, fold_derivative(z, d[3])));
}

float a_degree() {
    return float(u_power);
}

// z itself for the orbit trap. (No period colouring: period.glsl is that of z^2 + c.)
vec2 a_complex(vec2 z) {
    return z;
}

vec2 a_from_complex(vec2 z) {
    return z;
}
