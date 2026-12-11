// The complex function surface as a mesh (3D view of the complex function view), generated
// from gl_VertexID without vertex buffers: cell (i, j) of the u-grid is two triangles, six
// vertices. The 4D surface point is projected along frame axis 3 and drawn with the 3D view's
// perspective camera: the eye at origin - d axes[2], d = scale / tan(fov / 2), axes 0 and 1
// span the screen, axis 2 is the depth.
//
// Each vertex evaluates all three corners of its triangle, so all three agree on dropping
// it: a triangle is dropped if a corner is not finite (a pole) or one of its edges spans a
// jump (a branch cut, or a pole between the corners): then the edge's midpoint lies near one
// end instead of halfway, which an edge of a smooth surface never does. Jumps count in what
// is drawn: the projection, and the dropped coordinate only if the colour or the band uses
// it (the cut of arg w is invisible in the analytic landscape). Edges with a clipped end are
// not tested; clipping is a kink, not a jump.
//
// u_pass 0 is the background, a triangle covering the screen at the far plane; 1 the mesh's
// depth, 2 its colour (see FunctionRenderer::draw).

#include "function_common.glsl"

uniform vec4 u_origin;
uniform mat4 u_axes; // columns: frame axes in world coordinates
uniform float u_scale;
uniform float u_tan_half_fov;
uniform vec4 u_domain; // u: re_min, re_max, im_min, im_max
uniform ivec2 u_grid;  // cells along Re u and Im u
uniform float u_tolerance;
uniform float u_fourth_weight; // 1 if the dropped coordinate is shown (colour, band), else 0
uniform int u_pass;

out vec3 v_view; // view coordinates relative to the origin: axes 0, 1, 2
out float v_fourth; // ... and axis 3, the coordinate the projection drops
out vec3 v_normal;
out vec2 v_u;

invariant gl_Position;

vec2 grid_point(ivec2 ij) {
    return u_domain.xz + (u_domain.yw - u_domain.xz) * vec2(ij) / vec2(u_grid);
}

bool finite(vec4 p) {
    return all(lessThan(abs(p), vec4(1e30))); // false for NaN, too
}

vec3 view(vec4 p) {
    return ((p - u_origin) * u_axes).xyz;
}

bool clipped(vec4 p) {
    return u_clip > 0.0 && (abs(p.z) >= u_clip || (u_target == 0 && abs(p.w) >= u_clip));
}

// Whether the surface is continuous along the edge a-b with midpoint m, as drawn.
bool continuous(vec4 a, vec4 b, vec4 m) {
    if (clipped(a) || clipped(b) || clipped(m)) return true;
    vec4 weight = vec4(1.0, 1.0, 1.0, u_fourth_weight);
    vec4 qa = weight * ((a - u_origin) * u_axes), qb = weight * ((b - u_origin) * u_axes),
         qm = weight * ((m - u_origin) * u_axes);
    float ab = length(qb - qa);
    return max(length(qm - qa), length(qm - qb)) <= 0.7 * ab + u_tolerance;
}

// Of a forward and a backward difference the shorter: the other may cross a branch cut.
vec3 tangent(vec4 p, vec2 u, vec2 step) {
    vec3 forward = view(surface_point(u + step)) - view(p);
    vec3 backward = view(p) - view(surface_point(u - step));
    return dot(forward, forward) <= dot(backward, backward) || !(dot(backward, backward) >= 0.0)
               ? forward
               : backward;
}

void main() {
    v_view = vec3(0.0);
    v_fourth = 0.0;
    v_normal = vec3(0.0, 0.0, -1.0);
    v_u = vec2(0.0);
    if (u_pass == 0) {
        vec2 corner = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
        gl_Position = vec4(2.0 * corner - 1.0, 1.0, 1.0);
        return;
    }
    int triangle = gl_VertexID / 3;
    int corner = gl_VertexID - 3 * triangle;
    int cell = triangle / 2;
    bool upper = triangle - 2 * cell == 1;
    ivec2 c0 = ivec2(cell - (cell / u_grid.x) * u_grid.x, cell / u_grid.x);
    ivec2 c1 = c0 + (upper ? ivec2(1, 1) : ivec2(1, 0));
    ivec2 c2 = c0 + (upper ? ivec2(0, 1) : ivec2(1, 1));
    vec2 u0 = grid_point(c0), u1 = grid_point(c1), u2 = grid_point(c2);
    vec4 p0 = surface_point(u0), p1 = surface_point(u1), p2 = surface_point(u2);
    bool keep = finite(p0) && finite(p1) && finite(p2) &&
                continuous(p0, p1, surface_point(0.5 * (u0 + u1))) &&
                continuous(p1, p2, surface_point(0.5 * (u1 + u2))) &&
                continuous(p2, p0, surface_point(0.5 * (u2 + u0)));
    if (!keep) {
        gl_Position = vec4(0.0, 0.0, 2.0, 1.0); // beyond the far plane: clipped
        return;
    }
    vec2 u = corner == 0 ? u0 : (corner == 1 ? u1 : u2);
    vec4 p = corner == 0 ? p0 : (corner == 1 ? p1 : p2);
    vec4 q = (p - u_origin) * u_axes;
    v_view = q.xyz;
    v_fourth = q.w;
    v_u = u;
    if (u_pass == 2) {
        vec2 cell_size = (u_domain.yw - u_domain.xz) / vec2(u_grid);
        vec3 normal = cross(tangent(p, u, vec2(0.25 * cell_size.x, 0.0)),
                            tangent(p, u, vec2(0.0, 0.25 * cell_size.y)));
        if (!(dot(normal, normal) > 1e-30)) // degenerate: the triangle's own normal
            normal = cross(view(p1) - view(p0), view(p2) - view(p0));
        v_normal = normal;
    }
    // Perspective with the eye at depth -d; near and far planes at 0.01 d and 1000 d.
    float d = u_scale / u_tan_half_fov;
    float depth = q.z + d;
    float near = 0.01 * d, far = 1000.0 * d;
    float aspect = u_resolution.x / u_resolution.y;
    gl_Position = vec4(q.x / (u_tan_half_fov * aspect), q.y / u_tan_half_fov,
                       (depth * (far + near) - 2.0 * far * near) / (far - near), depth);
    gl_Position.xy += 2.0 * u_jitter / u_resolution * gl_Position.w;
    // A tile of a larger image (u_tile): from the image's device coordinates to the tile's.
    gl_Position.xy = (gl_Position.xy + gl_Position.w) * (u_resolution / u_tile.zw) -
                     (2.0 * u_tile.xy / u_tile.zw + 1.0) * gl_Position.w;
}
