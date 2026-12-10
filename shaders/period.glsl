// The period of the attracting cycle of z^2 + c (surface.period), for the period colouring
// of the 3D surface (coloring.glsl) and of the 2D interior (slice2d.frag). Needs complex.glsl.

uniform ivec4 u_period;         // (burn-in iterations, max period, rings, fallback: 1 grey)
uniform float u_period_epsilon; // |z_{n+p} - z_n| that closes a cycle

// The period p of the attracting cycle of f_c(z) = z^2 + c, or -1 if the critical orbit
// escapes (c outside M), 0 if no attracting cycle of period <= max_period shows up.
// Every attracting cycle attracts the critical point 0 (Fatou), so its orbit finds the
// cycle whatever z0 is: after the burn-in, p is the smallest period with
// |z_{n+p} - z_n| < epsilon whose multiplier lambda = (f^p)'(z_n) = prod 2 z_k has
// |lambda| < 1 (with a little slack for the cycle not yet reached). |lambda| goes into
// `multiplier`: 0 at the centre of the hyperbolic component, 1 on its boundary.
int attracting_period(vec2 c, out float multiplier) {
    multiplier = 0.0;
    vec2 z = vec2(0.0);
    int burn_in = min(u_period.x, 100000);
    for (int i = 0; i < burn_in; ++i) {
        z = cmul(z, z) + c;
        if (!(dot(z, z) <= 4.0)) return -1; // also NaN
    }
    vec2 start = z;
    vec2 derivative = vec2(1.0, 0.0);
    float epsilon2 = u_period_epsilon * u_period_epsilon;
    int max_period = min(u_period.y, 1024);
    for (int p = 1; p <= max_period; ++p) {
        derivative = 2.0 * cmul(z, derivative);
        z = cmul(z, z) + c;
        if (!(dot(z, z) <= 4.0)) return -1;
        vec2 gap = z - start;
        if (dot(gap, gap) < epsilon2) {
            float modulus = length(derivative);
            if (modulus < 1.05) {
                multiplier = min(modulus, 1.0);
                return p;
            }
        }
    }
    return 0;
}

// A distinct colour per period: hand-picked for the periods of the big components, then
// golden-ratio steps around the hue circle.
vec3 period_hue(int p) {
    if (p == 1) return vec3(0.16, 0.42, 0.95);
    if (p == 2) return vec3(0.98, 0.52, 0.10);
    if (p == 3) return vec3(0.22, 0.80, 0.30);
    if (p == 4) return vec3(0.90, 0.20, 0.50);
    if (p == 5) return vec3(0.96, 0.86, 0.20);
    if (p == 6) return vec3(0.20, 0.82, 0.86);
    if (p == 7) return vec3(0.58, 0.30, 0.90);
    if (p == 8) return vec3(0.88, 0.24, 0.14);
    float hue = fract(0.11 + 0.6180340 * float(p));
    vec3 rgb = clamp(abs(fract(hue + vec3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
    return mix(vec3(0.85), rgb, 0.75) * 0.9;
}

// The period's colour, darker towards the component's centre and with `rings` bright rings
// of the multiplier modulus (level sets of the internal radius |lambda|).
vec3 period_color(int p, float multiplier) {
    vec3 color = period_hue(p);
    if (u_period.z > 0) {
        float ring = 0.5 + 0.5 * cos(6.2831853 * float(u_period.z) * multiplier);
        color *= (0.55 + 0.45 * multiplier) * (0.80 + 0.20 * ring);
    }
    return color;
}
