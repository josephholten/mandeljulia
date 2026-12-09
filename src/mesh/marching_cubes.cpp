#include "mesh/marching_cubes.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <limits>

namespace mj {
namespace {

// Cube corners c = x | y << 1 | z << 2; edges 0-3 run along x, 4-7 along y, 8-11 along z.
constexpr int k_edge_corners[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                                       {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};

struct Loop {
    std::uint8_t size = 0;
    std::uint8_t edges[12] = {};
    // Fan apex for loops of 5 or more; -1: use a centroid vertex. Quads: which diagonals
    // (0-2, 1-3) are safe, chosen at run time by length.
    std::int8_t apex = -1;
    bool diagonal_safe[2] = {false, false};
};

struct Case {
    std::uint8_t loops = 0;
    Loop loop[4];
};

struct Table {
    Case cases[256];
};

int edge_between(int a, int b) {
    for (int e = 0; e < 12; ++e)
        if ((k_edge_corners[e][0] == a && k_edge_corners[e][1] == b) ||
            (k_edge_corners[e][0] == b && k_edge_corners[e][1] == a))
            return e;
    return -1;
}

Table build_table() {
    // The six faces, corners counter-clockwise seen from outside the cube.
    int faces[6][4];
    std::uint8_t edge_faces[12] = {}; // bit f: the edge lies on face f
    for (int f = 0; f < 6; ++f) {
        const int axis = f / 2, side = f % 2;
        const int u = side ? (axis + 1) % 3 : (axis + 2) % 3; // u x v = outward normal
        const int v = side ? (axis + 2) % 3 : (axis + 1) % 3;
        int n = 0;
        double angle[4];
        for (int c = 0; c < 8; ++c) {
            if (((c >> axis) & 1) != side) continue;
            faces[f][n] = c;
            angle[n] = std::atan2(((c >> v) & 1) - 0.5, ((c >> u) & 1) - 0.5);
            ++n;
        }
        for (int i = 0; i < 4; ++i) // sort the four corners by angle
            for (int j = i + 1; j < 4; ++j)
                if (angle[j] < angle[i])
                    std::swap(angle[i], angle[j]), std::swap(faces[f][i], faces[f][j]);
        for (int i = 0; i < 4; ++i)
            edge_faces[edge_between(faces[f][i], faces[f][(i + 1) % 4])] |=
                static_cast<std::uint8_t>(1 << f);
    }

    Table table;
    for (int config = 0; config < 256; ++config) {
        const auto solid = [&](int c) { return (config >> c) & 1; };
        // Segments run from an entry crossing (outside -> solid, counter-clockwise) to an exit
        // crossing; with this orientation the loops come out counter-clockwise seen from the
        // outside. On a face with four crossings, an entry pairs with the exit before it, which
        // cuts off the outside corner between them and keeps the solid connected.
        int next[12];
        std::fill(std::begin(next), std::end(next), -1);
        for (const auto& face : faces) {
            int crossing_edge[4], count = 0;
            bool entry[4];
            for (int i = 0; i < 4; ++i) {
                const int a = face[i], b = face[(i + 1) % 4];
                if (solid(a) == solid(b)) continue;
                crossing_edge[count] = edge_between(a, b);
                entry[count] = !solid(a);
                ++count;
            }
            if (count == 2) {
                const int in = entry[0] ? 0 : 1;
                next[crossing_edge[in]] = crossing_edge[1 - in];
            } else if (count == 4) {
                for (int i = 0; i < 4; ++i)
                    if (entry[i]) next[crossing_edge[i]] = crossing_edge[(i + 3) % 4];
            }
        }

        Case& out = table.cases[config];
        bool visited[12] = {};
        for (int start = 0; start < 12; ++start) {
            if (next[start] < 0 || visited[start]) continue;
            assert(out.loops < 4);
            Loop& loop = out.loop[out.loops++];
            for (int e = start; !visited[e]; e = next[e]) {
                visited[e] = true;
                loop.edges[loop.size++] = static_cast<std::uint8_t>(e);
            }
            const auto share_face = [&](int i, int j) {
                return (edge_faces[loop.edges[i]] & edge_faces[loop.edges[j]]) != 0;
            };
            if (loop.size == 4) {
                loop.diagonal_safe[0] = !share_face(0, 2);
                loop.diagonal_safe[1] = !share_face(1, 3);
            } else if (loop.size > 4) {
                for (int i = 0; i < loop.size && loop.apex < 0; ++i) {
                    bool safe = true;
                    for (int k = 2; k + 1 < loop.size && safe; ++k)
                        safe = !share_face(i, (i + k) % loop.size);
                    if (safe) loop.apex = static_cast<std::int8_t>(i);
                }
            }
        }
    }
    return table;
}

const Table& table() {
    static const Table t = build_table();
    return t;
}

constexpr std::uint32_t k_none = std::numeric_limits<std::uint32_t>::max();
constexpr float k_min_t = 0.02f; // keeps vertices off grid points: no zero-area triangles

float crossing(float a0, float a1) {
    return std::clamp(a0 / (a0 - a1), k_min_t, 1.0f - k_min_t);
}

double distance2(const std::array<float, 3>& a, const std::array<float, 3>& b) {
    double d = 0.0;
    for (int i = 0; i < 3; ++i) d += (double(a[i]) - b[i]) * (double(a[i]) - b[i]);
    return d;
}

} // namespace

MarchingCubes::MarchingCubes(const VoxelBox& box, const BitGrid& solid)
    : box_(box), solid_(solid), nx_(box.n[0]), ny_(box.n[1]),
      z_edge_(static_cast<std::size_t>(nx_) * ny_, k_none),
      zero_row_(static_cast<std::size_t>(solid.words_per_row()) + 1, 0) {
    (void)table();
    load_plane(*lower_, -1, {});
}

const std::uint64_t* MarchingCubes::row(int k, int j) const {
    if (k < 0 || j < 0 || k >= box_.n[2] || j >= ny_) return zero_row_.data();
    return solid_.row(j, k);
}

float MarchingCubes::value(const Plane& plane, int i, int j) const {
    const float v = plane.value[static_cast<std::size_t>(j) * nx_ + i];
    const bool solid = (row(plane.k, j)[i >> 6] >> (i & 63)) & 1;
    const float half = static_cast<float>(0.5 * box_.h);
    // Written so that NaN takes the override too.
    if (solid) return v <= 0.0f ? std::min(v, -1e-7f * half) : -half;
    return v > 0.0f ? v : half;
}

std::uint32_t MarchingCubes::add_vertex(const Vec3& p) {
    if (mesh_.vertices.size() >= k_none - 1) {
        overflow_ = true;
        return 0;
    }
    mesh_.vertices.push_back(
        {static_cast<float>(p[0]), static_cast<float>(p[1]), static_cast<float>(p[2])});
    return static_cast<std::uint32_t>(mesh_.vertices.size() - 1);
}

// Everything below walks the bit rows a word at a time and visits only set bits of
// differences, so empty space (most of a fractal's box) costs almost nothing.

void MarchingCubes::load_plane(Plane& plane, int k, std::span<const float> values) {
    const int nx = nx_, ny = ny_, words = solid_.words_per_row();
    plane.k = k;
    plane.x_edge.resize(static_cast<std::size_t>(nx + 1) * ny);
    plane.y_edge.resize(static_cast<std::size_t>(nx) * (ny + 1));
    plane.value.assign(values.begin(), values.end());
    if (k < 0 || k >= box_.n[2]) return; // no crossings within a padding plane

    // x-edges: edge e joins samples e - 1 and e, e = 0 .. nx (the ends meet the padding).
    for (int j = 0; j < ny; ++j) {
        const Word* r = row(k, j);
        for (int w = 0; w <= words; ++w) {
            const Word here = w < words ? r[w] : 0;
            const Word left = (here << 1) | (w > 0 ? r[w - 1] >> 63 : 0);
            for (Word m = here ^ left; m; m &= m - 1) {
                const int e = 64 * w + std::countr_zero(m);
                const int i = e - 1;
                const float t =
                    i < 0 || e >= nx ? 0.5f : crossing(value(plane, i, j), value(plane, e, j));
                Vec3 p = box_.center(i, j, k);
                p[0] += t * box_.h;
                plane.x_edge[static_cast<std::size_t>(j) * (nx + 1) + e] = add_vertex(p);
            }
        }
    }
    // y-edges between rows j and j + 1, j = -1 .. ny - 1.
    for (int j = -1; j < ny; ++j) {
        const Word *a = row(k, j), *b = row(k, j + 1);
        for (int w = 0; w < words; ++w)
            for (Word m = a[w] ^ b[w]; m; m &= m - 1) {
                const int i = 64 * w + std::countr_zero(m);
                const float t = j < 0 || j + 1 >= ny
                                    ? 0.5f
                                    : crossing(value(plane, i, j), value(plane, i, j + 1));
                Vec3 p = box_.center(i, j, k);
                p[1] += t * box_.h;
                plane.y_edge[static_cast<std::size_t>(j + 1) * nx + i] = add_vertex(p);
            }
    }
}

void MarchingCubes::march_layer() {
    const int nx = nx_, ny = ny_, words = solid_.words_per_row();
    const Plane& lo = *lower_;
    const Plane& hi = *upper_;
    const bool padded = lo.value.empty() || hi.value.empty();

    for (int j = 0; j < ny; ++j) {
        const Word *a = row(lo.k, j), *b = row(hi.k, j);
        for (int w = 0; w < words; ++w)
            for (Word m = a[w] ^ b[w]; m; m &= m - 1) {
                const int i = 64 * w + std::countr_zero(m);
                const float t = padded ? 0.5f : crossing(value(lo, i, j), value(hi, i, j));
                Vec3 p = box_.center(i, j, lo.k);
                p[2] += t * box_.h;
                z_edge_[static_cast<std::size_t>(j) * nx + i] = add_vertex(p);
            }
    }

    const Table& tab = table();
    std::uint32_t index[12];
    const auto bit = [nx](const Word* r, int i) -> int {
        return i < 0 || i >= nx ? 0 : static_cast<int>((r[i >> 6] >> (i & 63)) & 1);
    };
    // Cell (I, J) spans samples I - 1 .. I and J - 1 .. J.
    for (int J = 0; J <= ny; ++J) {
        const Word *r0 = row(lo.k, J - 1), *r1 = row(lo.k, J), *r2 = row(hi.k, J - 1),
                   *r3 = row(hi.k, J);
        Word previous_any = 0, previous_all = 0;
        for (int w = 0; w <= words; ++w) {
            const Word any = w < words ? r0[w] | r1[w] | r2[w] | r3[w] : 0;
            const Word all = w < words ? r0[w] & r1[w] & r2[w] & r3[w] : 0;
            // Cut cells have a solid corner and not all corners solid.
            const Word active = (any | (any << 1) | (previous_any >> 63)) &
                                ~(all & ((all << 1) | (previous_all >> 63)));
            previous_any = any;
            previous_all = all;
            for (Word m = active; m; m &= m - 1) {
                const int I = 64 * w + std::countr_zero(m);
                if (I > nx) break;
                const int config = bit(r0, I - 1) | bit(r0, I) << 1 | bit(r1, I - 1) << 2 |
                                   bit(r1, I) << 3 | bit(r2, I - 1) << 4 | bit(r2, I) << 5 |
                                   bit(r3, I - 1) << 6 | bit(r3, I) << 7;
                if (config == 255) continue;
                const Case& c = tab.cases[config];
                for (int l = 0; l < c.loops; ++l) {
                    const Loop& loop = c.loop[l];
                    for (int v = 0; v < loop.size; ++v) {
                        const int e = loop.edges[v];
                        if (e < 4) {
                            const Plane& p = (e >> 1) ? hi : lo;
                            index[v] =
                                p.x_edge[static_cast<std::size_t>(J - 1 + (e & 1)) * (nx + 1) + I];
                        } else if (e < 8) {
                            const Plane& p = ((e - 4) >> 1) ? hi : lo;
                            index[v] =
                                p.y_edge[static_cast<std::size_t>(J) * nx + I - 1 + ((e - 4) & 1)];
                        } else {
                            index[v] =
                                z_edge_[static_cast<std::size_t>(J - 1 + ((e - 8) >> 1)) * nx + I -
                                        1 + ((e - 8) & 1)];
                        }
                    }
                    auto& tris = mesh_.triangles;
                    const auto& vs = mesh_.vertices;
                    if (loop.size == 3) {
                        tris.push_back({index[0], index[1], index[2]});
                        continue;
                    }
                    int diagonal = -1; // quads: 0 splits along 0-2, 1 along 1-3
                    if (loop.size == 4) {
                        if (loop.diagonal_safe[0] && loop.diagonal_safe[1])
                            diagonal = distance2(vs[index[0]], vs[index[2]]) <=
                                               distance2(vs[index[1]], vs[index[3]])
                                           ? 0
                                           : 1;
                        else if (loop.diagonal_safe[0] || loop.diagonal_safe[1])
                            diagonal = loop.diagonal_safe[0] ? 0 : 1;
                    }
                    if (diagonal >= 0) {
                        const int a = diagonal;
                        tris.push_back({index[a], index[a + 1], index[(a + 2) % 4]});
                        tris.push_back({index[a], index[(a + 2) % 4], index[(a + 3) % 4]});
                    } else if (loop.size > 4 && loop.apex >= 0) {
                        const int a = loop.apex;
                        for (int k = 1; k + 1 < loop.size; ++k)
                            tris.push_back({index[a], index[(a + k) % loop.size],
                                            index[(a + k + 1) % loop.size]});
                    } else {
                        Vec3 centroid{};
                        for (int v = 0; v < loop.size; ++v)
                            for (int d = 0; d < 3; ++d) centroid[d] += vs[index[v]][d];
                        for (double& x : centroid) x /= loop.size;
                        const std::uint32_t mid = add_vertex(centroid);
                        for (int v = 0; v < loop.size; ++v)
                            tris.push_back({mid, index[v], index[(v + 1) % loop.size]});
                    }
                }
            }
        }
    }
}

void MarchingCubes::add_slab(std::span<const float> values) {
    assert(values.size() == static_cast<std::size_t>(nx_) * ny_ && next_k_ < box_.n[2]);
    load_plane(*upper_, next_k_++, values);
    march_layer();
    std::swap(lower_, upper_);
}

Result<Mesh> MarchingCubes::finish() {
    load_plane(*upper_, box_.n[2], {});
    march_layer();
    std::swap(lower_, upper_);
    if (overflow_) return std::unexpected(Error{"more than 2^32 vertices; lower the resolution"});
    return std::move(mesh_);
}

} // namespace mj
