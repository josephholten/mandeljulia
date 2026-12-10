#pragma once

// The 3D slice of a state as a printable mesh (mjmesh):
//   1. GPU: the field on the voxel grid, slab by slab, thresholded into a bit grid: solid
//      where the orbit stays bounded or the distance estimate is at most `thicken`.
//   2. CPU: closing (optional), filling enclosed cavities, dropping small components.
//   3. GPU again: the field per slab for vertex placement (only next to the surface), and
//      marching cubes on the cleaned bit grid.
//   4. Colours from Jan's palette, then millimetres in print orientation.
// Print coordinates: X = slice x (screen right), Y = slice z (into the screen), Z = slice y
// (screen up), so the print stands upright as the 3D view shows it, without mirroring.
//
// The pipeline is a stage (mesh/resumable.hpp): the viewer resumes it a few milliseconds per
// frame and shows the budget's stage and progress; mjmesh and the plain mesh_slice() run the
// same code straight through.

#include "core/state.hpp"
#include "mesh/mesh.hpp"
#include "mesh/voxel_field.hpp"
#include "mesh/voxels.hpp"

#include <array>
#include <cstdint>
#include <optional>

namespace mj {

struct Length {
    enum class Unit { world, voxels, mm };
    double value = 1.0;
    Unit unit = Unit::voxels;
};

struct SliceMeshOptions {
    int resolution = 256;                     // voxels along the longest box side
    std::optional<std::array<double, 6>> box; // x0, x1, y0, y1, z0, z1; default: cube of
                                              // half-size raymarch.bound_radius
    Length thicken{1.0, Length::Unit::voxels};
    int close_radius = 0; // voxels
    bool fill_cavities = true;
    std::int64_t min_component = -1;     // voxels; -1: largest only; 0: keep all
    double min_component_fraction = 0.0; // > 0: of all solid voxels (replaces min_component)
    double bailout = 64.0;               // escape radius for the distance estimate
    double size_mm = 100.0;              // longest box side in the output
    bool colors = true;
    bool skip_unneeded = true; // second pass: evaluate only voxels next to the surface
};

struct SliceMeshStats {
    VoxelBox box;
    double thicken = 0.0;     // world units
    double mm_per_unit = 0.0; // output scale
    std::size_t solid_voxels = 0, closed_voxels = 0, filled_voxels = 0, final_voxels = 0;
    std::size_t needed_voxels = 0; // evaluated in the second pass
    ComponentStats components;
    double field_seconds = 0.0, close_seconds = 0.0, fill_seconds = 0.0, components_seconds = 0.0;
    double surface_seconds = 0.0;        // second pass, GPU and marching cubes together
    double marching_cubes_seconds = 0.0; // of which on the CPU
};

VoxelBox slice_voxel_box(const ViewState& state, const SliceMeshOptions& options);

Result<Mesh> mesh_slice(const ViewState& state, const SliceMeshOptions& options, VoxelField& field,
                        SliceMeshStats& stats);
// `field` and `stats` must outlive the task. The stage times are wall-clock time, pauses
// included.
Task<Result<Mesh>> mesh_slice(ViewState state, SliceMeshOptions options, VoxelField& field,
                              SliceMeshStats& stats, Budget& budget);

// Jan's "Classic" surface colour (raymarch3d.frag) at world point p, without depth fading.
std::array<std::uint8_t, 3> surface_color(const Vec4& p, double detail_scale);

} // namespace mj
