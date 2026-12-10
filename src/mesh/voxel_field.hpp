#pragma once

// The voxel field of the (z0, c) set on the GPU (shaders/voxel_field.frag), delivered one
// z-slab at a time so the full grid never exists in memory. Several slabs are drawn per call
// as tiles of one target, and the read-back of one batch overlaps the next batch's draw (two
// pixel-pack buffers; WebGL 2 reads synchronously). classify() needs a current GL context;
// evaluate() also float colour buffers (desktop GL; GLES and WebGL 2 need
// EXT_color_buffer_float, see float_targets()).

#include "core/state.hpp"
#include "gpu/program.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>

namespace mj {

struct FieldGrid {
    Vec4 corner{};              // world point of voxel (0, 0, 0)'s centre
    std::array<Vec4, 3> step{}; // world offset to the next voxel along x, y, z
    std::array<int, 3> n{};     // voxels along x, y, z
    int max_iterations = 500;
    double bailout = 64.0;
};

class VoxelField {
public:
    // Builds the programs and waits for them.
    static Result<std::unique_ptr<VoxelField>> create(const ShaderFiles& files, GlslTarget target);
    ~VoxelField();
    VoxelField(const VoxelField&) = delete;
    VoxelField& operator=(const VoxelField&) = delete;

    // nx * ny values per slab, x fastest.
    using Consume = std::function<void(int slab, std::span<const float> values)>;
    using ConsumeBytes = std::function<void(int slab, std::span<const std::uint8_t> solid)>;
    // Fill nx * ny bytes for a slab: 0 where the value is not needed (it comes back as 0).
    using Needed = std::function<void(int slab, std::span<std::uint8_t> needed)>;

    // The field: -1 where the orbit stays bounded, else the distance estimate (>= 0). Calls
    // `consume` for slabs 0 .. nz - 1 in order.
    Result<void> evaluate(const FieldGrid& grid, const Consume& consume, const Needed& needed = {});

    // Only whether field <= threshold (threshold >= 0), thresholded on the GPU: 255 for solid,
    // else 0. A quarter of the read-back of evaluate().
    Result<void> classify(const FieldGrid& grid, double threshold, const ConsumeBytes& consume);

    // Whether evaluate() can run: R32F render targets.
    bool float_targets() const { return float_targets_; }

private:
    VoxelField() = default;
    using Deliver = std::function<void(int slab, const std::uint8_t* tile, std::size_t stride)>;
    Result<void> run(const Program& program, const FieldGrid& grid, bool bytes, float threshold,
                     const Deliver& deliver, const Needed& needed);

    Program field_, solid_;
    GLuint vao_ = 0;
    bool float_targets_ = true;
};

} // namespace mj
