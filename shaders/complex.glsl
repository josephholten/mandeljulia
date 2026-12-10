// Complex numbers as vec2 (re, im).

vec2 cmul(vec2 a, vec2 b) {
    return vec2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

// --- functions for user expressions ---------------------------------------------------------
// core/expression.cpp translates expressions into calls of these; it evaluates the same
// formulas in double on the CPU. Principal branches: log and arg in (-pi, pi], sqrt with
// Re >= 0. Poles give infinities, which the surface mesh drops.

const float C_PI = 3.14159265358979;

vec2 c_infinity() {
    return vec2(uintBitsToFloat(0x7F800000u), 0.0);
}

vec2 c_mul(vec2 a, vec2 b) {
    return cmul(a, b);
}

// Scaled by the larger part of b, so that |b|^2 neither overflows nor underflows early.
vec2 c_div(vec2 a, vec2 b) {
    float s = max(abs(b.x), abs(b.y));
    if (s == 0.0) return c_infinity();
    a /= s;
    b /= s;
    return vec2(a.x * b.x + a.y * b.y, a.y * b.x - a.x * b.y) / dot(b, b);
}

float c_modulus(vec2 z) {
    float s = max(abs(z.x), abs(z.y));
    return s == 0.0 ? 0.0 : s * length(z / s);
}

vec2 c_exp(vec2 z) {
    return exp(z.x) * vec2(cos(z.y), sin(z.y));
}

vec2 c_log(vec2 z) {
    return vec2(log(c_modulus(z)), atan(z.y, z.x));
}

// a^b = exp(b log a); integer exponents use c_powi.
vec2 c_pow(vec2 a, vec2 b) {
    if (a == vec2(0.0)) return b.x > 0.0 ? vec2(0.0) : c_infinity();
    return c_exp(cmul(b, c_log(a)));
}

// a^n by repeated squaring; n is a literal, so the loop unrolls.
vec2 c_powi(vec2 a, int n) {
    vec2 result = vec2(1.0, 0.0);
    vec2 base = a;
    for (int m = n < 0 ? -n : n; m > 0; m /= 2) {
        if (m % 2 == 1) result = cmul(result, base);
        base = cmul(base, base);
    }
    return n < 0 ? c_div(vec2(1.0, 0.0), result) : result;
}

vec2 c_sqrt(vec2 z) {
    float r = c_modulus(z);
    if (r == 0.0) return vec2(0.0);
    float t = sqrt(0.5 * (r + abs(z.x)));
    if (z.x >= 0.0) return vec2(t, 0.5 * z.y / t);
    return vec2(0.5 * abs(z.y) / t, z.y < 0.0 ? -t : t);
}

vec2 c_sin(vec2 z) {
    return vec2(sin(z.x) * cosh(z.y), cos(z.x) * sinh(z.y));
}

vec2 c_cos(vec2 z) {
    return vec2(cos(z.x) * cosh(z.y), -sin(z.x) * sinh(z.y));
}

// tan z = (sin 2x + i sinh 2y) / (cos 2x + cosh 2y); beyond |y| = 15 it is +-i in fp32.
vec2 c_tan(vec2 z) {
    if (abs(z.y) > 15.0) return vec2(0.0, sign(z.y));
    return vec2(sin(2.0 * z.x), sinh(2.0 * z.y)) / (cos(2.0 * z.x) + cosh(2.0 * z.y));
}

vec2 c_sinh(vec2 z) {
    return vec2(sinh(z.x) * cos(z.y), cosh(z.x) * sin(z.y));
}

vec2 c_cosh(vec2 z) {
    return vec2(cosh(z.x) * cos(z.y), sinh(z.x) * sin(z.y));
}

vec2 c_tanh(vec2 z) {
    if (abs(z.x) > 15.0) return vec2(sign(z.x), 0.0);
    return vec2(sinh(2.0 * z.x), sin(2.0 * z.y)) / (cosh(2.0 * z.x) + cos(2.0 * z.y));
}

vec2 c_conj(vec2 z) {
    return vec2(z.x, -z.y);
}

vec2 c_abs(vec2 z) {
    return vec2(c_modulus(z), 0.0);
}

vec2 c_arg(vec2 z) {
    return vec2(atan(z.y, z.x), 0.0);
}

vec2 c_re(vec2 z) {
    return vec2(z.x, 0.0);
}

vec2 c_im(vec2 z) {
    return vec2(z.y, 0.0);
}

// Lanczos (g = 7, 9 terms) for Re z >= 1/2, reflection Gamma(z) = pi / (sin(pi z) Gamma(1 - z))
// below. t^(z + 1/2) e^-t is one exponential, so it overflows only where Gamma does.
vec2 c_gamma(vec2 z) {
    bool reflect = z.x < 0.5;
    vec2 w = (reflect ? vec2(1.0 - z.x, -z.y) : z) - vec2(1.0, 0.0);
    vec2 x = vec2(0.99999999999980993, 0.0);
    x += c_div(vec2(676.5203681218851, 0.0), w + vec2(1.0, 0.0));
    x += c_div(vec2(-1259.1392167224028, 0.0), w + vec2(2.0, 0.0));
    x += c_div(vec2(771.32342877765313, 0.0), w + vec2(3.0, 0.0));
    x += c_div(vec2(-176.61502916214059, 0.0), w + vec2(4.0, 0.0));
    x += c_div(vec2(12.507343278686905, 0.0), w + vec2(5.0, 0.0));
    x += c_div(vec2(-0.13857109526572012, 0.0), w + vec2(6.0, 0.0));
    x += c_div(vec2(9.9843695780195716e-6, 0.0), w + vec2(7.0, 0.0));
    x += c_div(vec2(1.5056327351493116e-7, 0.0), w + vec2(8.0, 0.0));
    vec2 t = w + vec2(7.5, 0.0);
    vec2 g = 2.5066282746310002 * cmul(c_exp(cmul(w + vec2(0.5, 0.0), c_log(t)) - t), x);
    return reflect ? c_div(vec2(C_PI, 0.0), cmul(c_sin(C_PI * z), g)) : g;
}
