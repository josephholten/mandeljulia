#pragma once

// Indexed triangle meshes and the voxel box they are extracted from.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace mj {

using Vec3 = std::array<double, 3>;

struct Mesh {
    std::vector<std::array<float, 3>> vertices;
    // Counter-clockwise seen from outside: normals point out of the solid.
    std::vector<std::array<std::uint32_t, 3>> triangles;
    std::vector<std::array<std::uint8_t, 3>> colors; // empty, or one RGB per vertex
};

// A box of n[0] x n[1] x n[2] cubic voxels of side h. Field samples sit at voxel centres.
struct VoxelBox {
    Vec3 min{};
    double h = 1.0;
    std::array<int, 3> n{};

    Vec3 max() const { return {min[0] + n[0] * h, min[1] + n[1] * h, min[2] + n[2] * h}; }
    Vec3 center(int i, int j, int k) const {
        return {min[0] + (i + 0.5) * h, min[1] + (j + 0.5) * h, min[2] + (k + 0.5) * h};
    }
};

// The box [lo, hi] with `resolution` voxels along its longest side. Other sides get a whole
// number of voxels (at least one) and are widened or narrowed about their centres to fit.
inline VoxelBox make_voxel_box(const Vec3& lo, const Vec3& hi, int resolution) {
    double longest = 0.0;
    for (int a = 0; a < 3; ++a) longest = std::max(longest, hi[a] - lo[a]);
    VoxelBox box;
    box.h = longest / resolution;
    for (int a = 0; a < 3; ++a) {
        box.n[a] = std::max(1, static_cast<int>(std::lround((hi[a] - lo[a]) / box.h)));
        box.min[a] = 0.5 * (lo[a] + hi[a]) - 0.5 * box.n[a] * box.h;
    }
    return box;
}

} // namespace mj
