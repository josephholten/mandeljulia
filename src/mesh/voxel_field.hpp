#pragma once

// The voxel field of the (z0, c) set, or of an R^4 formula, on the GPU (shaders/voxel_field.frag),
// delivered one z-slab at a time so the full grid never exists in memory. Several slabs are drawn
// per call as tiles of one target, and the read-back of one batch overlaps the next batch's draw
// (two pixel-pack buffers; WebGL 2 reads synchronously). classify() needs a current GL context;
// evaluate() also float colour buffers (desktop GL; GLES and WebGL 2 need
// EXT_color_buffer_float, see float_targets()).
//
// As stages (mesh/resumable.hpp) the passes pause between draws, and a draw covers at most
// Pacing::draw_pixels, so the GPU is never busy for long at a time; the viewer's GL state is
// restored before every pause.

#include "core/state.hpp"
#include "gpu/program.hpp"
#include "gpu/shader_source.hpp"
#include "mesh/resumable.hpp"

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
    Formula formula = Formula::complex_pair; // the complex pair or one with an Algebra
    OrbitFixed fixed;                        // R^4 algebras
    int power = 2;                           // complex pair variants
};

class VoxelField {
public:
    // Builds the complex pair's programs and waits for them; those of the other formulas
    // are built when first needed.
    static Result<std::unique_ptr<VoxelField>> create(const ShaderFiles& files, GlslTarget target);
    // The same, looking at the build once per resume instead of waiting.
    static Task<Result<std::unique_ptr<VoxelField>>> create(ShaderFiles files, GlslTarget target,
                                                            Budget& budget);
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
    Task<Result<void>> evaluate(FieldGrid grid, Consume consume, Needed needed, Budget& budget);

    // Only whether field <= threshold (threshold >= 0), thresholded on the GPU: 255 for solid,
    // else 0. A quarter of the read-back of evaluate().
    Result<void> classify(const FieldGrid& grid, double threshold, const ConsumeBytes& consume);
    Task<Result<void>> classify(FieldGrid grid, double threshold, ConsumeBytes consume,
                                Budget& budget);

    // Whether evaluate() can run: R32F render targets.
    bool float_targets() const { return float_targets_; }

    // Pixels per read-back (slabs are read whole, so at least one slab) and per draw.
    struct Pacing {
        long long batch_pixels, draw_pixels;
    };
    static Pacing straight_through(); // few, large draws: the fastest
    static Pacing interactive();      // draws of a few milliseconds, between viewer frames
    void set_pacing(Pacing pacing) { pacing_ = pacing; }

private:
    VoxelField();
    using Deliver = std::function<void(int slab, const std::uint8_t* tile, std::size_t stride)>;
    Task<Result<void>> pass(const Program& program, FieldGrid grid, bool bytes, float threshold,
                            Deliver deliver, Needed needed, Budget& budget);
    // Builds the programs of algebra a if not yet built.
    Task<Result<void>> build_programs(int a, Budget& budget);

    ShaderFiles files_ = ShaderFiles::embedded(); // set by create()
    GlslTarget target_{};
    Program field_[k_algebra_count], solid_[k_algebra_count]; // by Algebra
    GLuint vao_ = 0;
    bool float_targets_ = true;
    Pacing pacing_;
};

} // namespace mj
