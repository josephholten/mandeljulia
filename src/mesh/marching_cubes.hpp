#pragma once

// Marching cubes over a voxel grid whose inside/outside decision is given as bits, with a
// scalar field for placing vertices. The field arrives one z-slab at a time, so it never has
// to be stored whole (mjmesh recomputes it on the GPU for the second pass).
//
// Watertight and manifold by construction:
//   - The case table is generated, not transcribed: on each cube face the segments follow
//     one fixed rule (a face with diagonal solid corners keeps the solid connected; see
//     voxels.hpp for why), so neighbouring cubes always agree on their shared face. The
//     segments chain into closed loops, and each loop becomes one disk of triangles.
//   - Vertices are welded by grid edge. A triangulation diagonal is only used if its two
//     grid edges share no cube face (otherwise a neighbouring cube could use the same pair of
//     vertices); loops without such a diagonal get a vertex at their centroid instead.
//   - The grid is padded with one layer of outside samples. Samples sit at voxel centres, and
//     a crossing towards the padding is put halfway, which is exactly on the box face: cut
//     faces are flat and close the mesh.
// The result is a closed, consistently oriented 2-manifold for every input; check_mesh in
// mesh_io.hpp verifies it.

#include "core/state.hpp"
#include "mesh/mesh.hpp"
#include "mesh/voxels.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace mj {

class MarchingCubes {
public:
    // `solid` must have box.n voxels and outlive this object.
    MarchingCubes(const VoxelBox& box, const BitGrid& solid);

    // The field on the next slab (k = 0, 1, ... nz - 1 in order): nx * ny values, x fastest,
    // negative inside. Only values next to a crossing are read. A value whose sign disagrees
    // with `solid` (a voxel the cleanup changed) counts as half a voxel on the solid's side.
    void add_slab(std::span<const float> values);

    // Closes the mesh with the padding layer above the last slab. Vertices are in the box's
    // coordinates.
    Result<Mesh> finish();

private:
    using Word = std::uint64_t;
    struct Plane {
        int k = -1;                        // sample plane, -1 and nz are padding
        std::vector<float> value;          // nx * ny; empty for padding
        std::vector<std::uint32_t> x_edge; // (nx + 1) * ny vertex indices
        std::vector<std::uint32_t> y_edge; // nx * (ny + 1)
    };

    const Word* row(int k, int j) const; // solid bits of row j of plane k; zero for padding
    void load_plane(Plane& plane, int k, std::span<const float> values);
    float value(const Plane& plane, int i, int j) const;
    std::uint32_t add_vertex(const Vec3& p);
    void march_layer();

    VoxelBox box_;
    const BitGrid& solid_;
    int nx_, ny_;
    Plane planes_[2];
    Plane* lower_ = &planes_[0];
    Plane* upper_ = &planes_[1];
    std::vector<std::uint32_t> z_edge_; // nx * ny, between lower and upper
    std::vector<Word> zero_row_;
    int next_k_ = 0;
    bool overflow_ = false;
    Mesh mesh_;
};

} // namespace mj
