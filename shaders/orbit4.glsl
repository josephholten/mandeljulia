// The orbit maps z <- f(z) + c other than the complex pair's z^2 + c (MJ_ORBIT4), on the world
// point p in R^4, with f from the algebra file that algebra.glsl includes first. Two kinds
// (core/state.hpp, Algebra):
// - R^4 algebras (Jan's quaternions, bicomplex numbers): z in R^4 (ZVEC is vec4, the Jacobian
//   dz/dp ZMAT is mat4); the world point is c with z0 = u_fixed (Mandelbrot), or z0 with
//   c = u_fixed (Julia);
// - complex pair variants (MJ_PAIR: z^n, Burning Ship, Tricorn): z in C (vec2, mat4x2); the
//   world point is (z0, c) as for the complex pair.
// The algebra defines
//   ZVEC a_f(ZVEC z): f(z), and ZMAT a_df(ZVEC z, ZMAT d): its derivative at z applied to each
//     column of d;
//   float a_degree(): n where f(z) grows like |z|^n, for the smooth escape count;
//   vec2 a_complex(ZVEC z), ZVEC a_from_complex(vec2 z): a complex stand-in for the trap and
//     period colourings, and back; MJ_A_PERIOD if the period colouring applies to a_complex(c).
// The functions match those of the complex pair in raymarch3d.frag; the includer defines
// bailout2_at(ZVEC c), the squared escape radius for parameter c. CPU reference: Formula4 and
// Orbit4 in src/core/formulas.cpp.

uniform vec4 u_fixed; // R^4 algebras: fixed.z0, or fixed.c (Julia)
uniform int u_julia;  // R^4 algebras: 1: Julia, 0: Mandelbrot

ZVEC orbit_start(vec4 p) {
#ifdef MJ_PAIR
    return p.xy;
#else
    return u_julia != 0 ? p : u_fixed;
#endif
}

ZVEC orbit_parameter(vec4 p) {
#ifdef MJ_PAIR
    return p.zw;
#else
    return u_julia != 0 ? u_fixed : p;
#endif
}

// log_n(x) for the smooth escape count n + 1 - log_n(ln|z_n|), n = a_degree().
float log_degree(float x) {
    return a_degree() == 2.0 ? log2(x) : log(x) / log(a_degree());
}

// Steps until |z| first exceeds the bailout (counting from 0), or -1 if bounded for `limit`.
int escape_step(vec4 p, int limit) {
    ZVEC z = orbit_start(p);
    ZVEC c = orbit_parameter(p);
    float bailout2 = bailout2_at(c);
    for (int i = 0; i < limit; ++i) {
        z = a_f(z) + c;
        if (!(dot(z, z) <= bailout2)) return i; // also NaN
    }
    return -1;
}

// The orbit with its Jacobian dz/dp (column k: along world axis k), kept scaled by
// 2^(-64 scale_exp) like the complex pair's derivatives. R^4 algebras: Julia starts from
// dz0/dp = I, Mandelbrot from 0 and adds dc/dp = I every step (Jan's testFractalWithDistance).
// Pair variants: dz0/dp and dc/dp are the first and last two columns of the 2 x 4 identity.
struct Orbit {
    int escape;
    ZVEC z;
    ZMAT d;
    int scale_exp;
};

// A placeholder orbit: bounded, no derivatives.
Orbit no_orbit() {
    return Orbit(-1, ZVEC(0.0), ZMAT(0.0), 0);
}

float max_component(vec2 v) {
    return max(v.x, v.y);
}

float max_component(vec4 v) {
    return max(max(v.x, v.y), max(v.z, v.w));
}

Orbit orbit_with_derivatives(vec4 p, int steps) {
    ZVEC c = orbit_parameter(p);
#ifdef MJ_PAIR
    // dz0/dp, spelled out: Mesa (llvmpipe at least) puts a 1 into column 3 of mat4x2(1.0) too.
    Orbit o = Orbit(-1, orbit_start(p), mat4x2(1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0), 0);
    float one = 1.0; // dc/dp, in the scaled units
#else
    bool julia = u_julia != 0;
    Orbit o = Orbit(-1, orbit_start(p), julia ? ZMAT(1.0) : ZMAT(0.0), 0);
    float one = julia ? 0.0 : 1.0; // Mandelbrot's dc/dp, in the scaled units
#endif
    float bailout2 = bailout2_at(c);
    for (int i = 0; i < steps; ++i) {
        o.d = a_df(o.z, o.d);
#ifdef MJ_PAIR
        o.d[2].x += one;
        o.d[3].y += one;
#else
        o.d[0].x += one;
        o.d[1].y += one;
        o.d[2].z += one;
        o.d[3].w += one;
#endif
        o.z = a_f(o.z) + c;
        ZVEC m = max(max(abs(o.d[0]), abs(o.d[1])), max(abs(o.d[2]), abs(o.d[3])));
        if (max_component(m) > 1.8446744e19) {
            o.d *= 5.421011e-20; // 2^-64
            one *= 5.421011e-20;
            ++o.scale_exp;
        }
        if (!(dot(o.z, o.z) <= bailout2)) {
            o.escape = i;
            break;
        }
    }
    return o;
}

// |dz/dp|^2 in the distance estimate. R^4 algebras: Jan's Frobenius norm. Pair variants: the
// largest singular value of the 2 x 4 Jacobian, the largest eigenvalue of J J^T, which is the
// complex pair's |dz0|^2 + |dc|^2 where f is holomorphic.
float jacobian_norm2(ZMAT d) {
#ifdef MJ_PAIR
    float a = 0.0, b = 0.0, e = 0.0;
    for (int k = 0; k < 4; ++k) {
        a += d[k].x * d[k].x;
        b += d[k].x * d[k].y;
        e += d[k].y * d[k].y;
    }
    return 0.5 * (a + e) + sqrt(0.25 * (a - e) * (a - e) + b * b);
#else
    return dot(d[0], d[0]) + dot(d[1], d[1]) + dot(d[2], d[2]) + dot(d[3], d[3]);
#endif
}

// log |dz/dp|^2 of the scaled Jacobian, with jacobian_norm2 of it divided by its largest entry:
// the squares (and the pair variants' squared cross term) overflow fp32 from entries of ~1e19
// (~1e9 for the cross term). -1e30 if the Jacobian is 0.
float orbit_log_gradient2(Orbit o) {
    float m = max_component(max(max(abs(o.d[0]), abs(o.d[1])), max(abs(o.d[2]), abs(o.d[3]))));
    if (!(m > 0.0)) return -1e30;
    return 2.0 * log(m) + log(jacobian_norm2(o.d * (1.0 / m)));
}

// The distance estimate 0.5 |z| ln|z| / |dz/dp| (Jan's, with jacobian_norm2); 0 if not escaped
// or degenerate.
float orbit_distance(Orbit o) {
    if (o.escape < 0) return 0.0;
    float r = length(o.z);
    float log_gradient2 = orbit_log_gradient2(o);
    if (!(log_gradient2 > (o.scale_exp == 0 ? -46.0517 : -1e29)) || isinf(log_gradient2) ||
        !(r > 1.00001)) // |dz/dp|^2 > 1e-20 unless scaled
        return 0.0;
    float log_estimate =
        log(0.5 * r * log(r)) - 0.5 * log_gradient2 - 44.361419555836 * float(o.scale_exp);
    return max(exp(log_estimate), 1e-30); // tiny, but still a positive estimate
}

// Unit gradient of |z| with respect to the world point, (dz/dp)^T z / |z|: the outward
// normal; 0 if degenerate.
vec4 orbit_gradient(Orbit o) {
    float r2 = dot(o.z, o.z);
    if (!(r2 > 1e-18) || isinf(r2)) return vec4(0.0);
    ZVEC u = o.z * inversesqrt(r2);
    vec4 g = vec4(dot(o.d[0], u), dot(o.d[1], u), dot(o.d[2], u), dot(o.d[3], u));
    float m = max_component(abs(g)); // as in orbit_log_gradient2: g^2 overflows from ~1e19
    if (!(m > (o.scale_exp == 0 ? 1e-9 : 0.0)) || isinf(m)) return vec4(0.0);
    return normalize(g * (1.0 / m));
}
