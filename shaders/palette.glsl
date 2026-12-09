// Cosine palette (I. Quilez): a + b cos(2 pi (c t + d)).
vec3 palette(float t) {
    const vec3 a = vec3(0.5, 0.5, 0.5);
    const vec3 b = vec3(0.5, 0.5, 0.5);
    const vec3 c = vec3(1.0, 1.0, 1.0);
    const vec3 d = vec3(0.00, 0.10, 0.20);
    return a + b * cos(6.28318530718 * (c * t + d));
}
