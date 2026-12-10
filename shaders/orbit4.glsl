// The R^4 formulas z <- z^2 + c with the product of an algebra, Jan's quaternions
// (algebra_quaternion.glsl), included before this file. The algebra defines
//   vec4 a_square(vec4 z), vec4 a_square_derivative(vec4 z, vec4 d): z^2, and its derivative
//     along d,
//   vec2 a_complex(vec4 z), vec4 a_from_complex(vec2 z): a complex stand-in for the trap and
//     period colourings, and back.
// The world point is c with z0 = fixed.z0 (Mandelbrot), or z0 with c = fixed.c (Julia). The
// functions match those of the complex pair in raymarch3d.frag; the includer defines
// bailout2_at(vec4 c), the squared escape radius for parameter c. CPU reference: Formula4 and
// Orbit4 in src/core/formulas.cpp.

uniform vec4 u_fixed; // fixed.z0, or fixed.c (Julia)
uniform int u_julia;  // 1: Julia, 0: Mandelbrot

vec4 orbit_start(vec4 p) {
    return u_julia != 0 ? p : u_fixed;
}

vec4 orbit_parameter(vec4 p) {
    return u_julia != 0 ? u_fixed : p;
}

// Steps until |z| first exceeds the bailout (counting from 0), or -1 if bounded for `limit`.
int escape_step(vec4 p, int limit) {
    vec4 z = orbit_start(p);
    vec4 c = orbit_parameter(p);
    float bailout2 = bailout2_at(c);
    for (int i = 0; i < limit; ++i) {
        z = a_square(z) + c;
        if (!(dot(z, z) <= bailout2)) return i; // also NaN
    }
    return -1;
}

// The orbit with its Jacobian dz/dp (column k: along world axis k), kept scaled by
// 2^(-64 scale_exp) like the complex pair's derivatives. Julia starts from dz0/dp = I;
// Mandelbrot from 0 and adds dc/dp = I every step (Jan's testFractalWithDistance).
struct Orbit {
    int escape;
    vec4 z;
    mat4 d;
    int scale_exp;
};

// A placeholder orbit: bounded, no derivatives.
Orbit no_orbit() {
    return Orbit(-1, vec4(0.0), mat4(0.0), 0);
}

Orbit orbit_with_derivatives(vec4 p, int steps) {
    bool julia = u_julia != 0;
    vec4 c = orbit_parameter(p);
    Orbit o = Orbit(-1, orbit_start(p), julia ? mat4(1.0) : mat4(0.0), 0);
    float one = julia ? 0.0 : 1.0; // Mandelbrot's dc/dp, in the scaled units
    float bailout2 = bailout2_at(c);
    for (int i = 0; i < steps; ++i) {
        o.d[0] = a_square_derivative(o.z, o.d[0]);
        o.d[1] = a_square_derivative(o.z, o.d[1]);
        o.d[2] = a_square_derivative(o.z, o.d[2]);
        o.d[3] = a_square_derivative(o.z, o.d[3]);
        o.d[0].x += one;
        o.d[1].y += one;
        o.d[2].z += one;
        o.d[3].w += one;
        o.z = a_square(o.z) + c;
        vec4 m = max(max(abs(o.d[0]), abs(o.d[1])), max(abs(o.d[2]), abs(o.d[3])));
        if (max(max(m.x, m.y), max(m.z, m.w)) > 1.8446744e19) {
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

// Jan's distance estimate 0.5 |z| ln|z| / |dz/dp|_F, with the Frobenius norm of the Jacobian;
// 0 if not escaped or degenerate.
float orbit_distance(Orbit o) {
    if (o.escape < 0) return 0.0;
    float r = length(o.z);
    float gradient2 = dot(o.d[0], o.d[0]) + dot(o.d[1], o.d[1]) + dot(o.d[2], o.d[2]) +
                      dot(o.d[3], o.d[3]);
    if (!(gradient2 > (o.scale_exp == 0 ? 1e-20 : 0.0)) || isinf(gradient2) || !(r > 1.00001))
        return 0.0;
    float log_estimate =
        log(0.5 * r * log(r)) - 0.5 * log(gradient2) - 44.361419555836 * float(o.scale_exp);
    return max(exp(log_estimate), 1e-30); // tiny, but still a positive estimate
}

// Unit gradient of |z| with respect to the world point, (dz/dp)^T z / |z|: the outward
// normal; 0 if degenerate.
vec4 orbit_gradient(Orbit o) {
    float r2 = dot(o.z, o.z);
    if (!(r2 > 1e-18) || isinf(r2)) return vec4(0.0);
    vec4 u = o.z * inversesqrt(r2);
    vec4 g = vec4(dot(o.d[0], u), dot(o.d[1], u), dot(o.d[2], u), dot(o.d[3], u));
    float g2 = dot(g, g);
    if (!(g2 > (o.scale_exp == 0 ? 1e-18 : 0.0)) || isinf(g2)) return vec4(0.0);
    return g * inversesqrt(g2);
}
