#include "mesh/slice_mesh.hpp"

#include "mesh/marching_cubes.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

namespace mj {
namespace {

using Clock = std::chrono::steady_clock;

double seconds_since(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

Vec4 world_point(const Frame& frame, const Vec3& p) {
    return to_vec4(frame.origin) + p[0] * frame.axes[0] + p[1] * frame.axes[1] +
           p[2] * frame.axes[2];
}

// Eight bytes, each 0 or 255, to eight bits (byte i -> bit i): the multiplication gathers the
// low bit of every byte into the top byte.
static_assert(std::endian::native == std::endian::little);
std::uint64_t pack8(const std::uint8_t* bytes) {
    std::uint64_t x;
    std::memcpy(&x, bytes, 8);
    return ((x & 0x0101010101010101ull) * 0x0102040810204080ull) >> 56;
}

// 1 where a voxel of slab k has a 6-neighbour inside the grid of the other class: only
// those voxels end up at a marching cubes crossing.
void boundary_voxels(const BitGrid& solid, int k, std::span<std::uint8_t> out) {
    const int nx = solid.nx(), ny = solid.ny(), nz = solid.nz(), words = solid.words_per_row();
    std::vector<std::uint64_t> diff(static_cast<std::size_t>(words));
    for (int j = 0; j < ny; ++j) {
        const std::uint64_t* r = solid.row(j, k);
        for (int w = 0; w < words; ++w) {
            // Neighbours at x - 1 and x + 1; at the box ends the voxel stands in for them.
            std::uint64_t left = (r[w] << 1) | (w > 0 ? r[w - 1] >> 63 : r[0] & 1);
            std::uint64_t right = (r[w] >> 1) | (w + 1 < words ? r[w + 1] << 63 : 0);
            if (w == words - 1) right |= r[w] & (std::uint64_t{1} << ((nx - 1) & 63));
            diff[w] = (r[w] ^ left) | (r[w] ^ right);
        }
        const auto compare = [&](int y, int z) {
            if (y < 0 || z < 0 || y >= ny || z >= nz) return;
            const std::uint64_t* n = solid.row(y, z);
            for (int w = 0; w < words; ++w) diff[w] |= r[w] ^ n[w];
        };
        compare(j - 1, k);
        compare(j + 1, k);
        compare(j, k - 1);
        compare(j, k + 1);
        std::uint8_t* o = &out[static_cast<std::size_t>(j) * nx];
        for (int i = 0; i < nx; ++i) o[i] = (diff[i >> 6] >> (i & 63)) & 1;
    }
}

} // namespace

VoxelBox slice_voxel_box(const ViewState& state, const SliceMeshOptions& options) {
    const double r = state.raymarch.bound_radius;
    const std::array<double, 6> b = options.box.value_or(std::array{-r, r, -r, r, -r, r});
    return make_voxel_box({b[0], b[2], b[4]}, {b[1], b[3], b[5]}, options.resolution);
}

std::array<std::uint8_t, 3> surface_color(const Vec4& p, double detail_scale) {
    const auto mix = [](double a, double b, double t) { return a + (b - a) * t; };
    const double z_angle = std::atan2(p[1], p[0]), c_angle = std::atan2(p[3], p[2]);
    const double angular = 0.5 + 0.5 * std::sin((4.0 * z_angle + 3.0 * c_angle) * detail_scale);
    const double radial = 0.5 + 0.5 * std::sin(4.0 * std::hypot(p[2], p[3]) * detail_scale);
    const double shade = 0.88 + 0.12 * std::cos(12.0 * std::hypot(p[0], p[1]) * detail_scale);
    const double blue[3] = {0.12, 0.55, 1.0}, pink[3] = {0.95, 0.18, 0.65},
                 gold[3] = {1.0, 0.72, 0.24};
    std::array<std::uint8_t, 3> rgb{};
    for (int i = 0; i < 3; ++i) {
        const double c = mix(mix(blue[i], pink[i], angular), gold[i], radial) * shade;
        rgb[i] = static_cast<std::uint8_t>(std::lround(std::clamp(c, 0.0, 1.0) * 255.0));
    }
    return rgb;
}

Result<Mesh> mesh_slice(const ViewState& state, const SliceMeshOptions& options, VoxelField& field,
                        SliceMeshStats& stats) {
    Budget unlimited;
    return run(mesh_slice(state, options, field, stats, unlimited), unlimited);
}

Task<Result<Mesh>> mesh_slice(ViewState state, SliceMeshOptions options, VoxelField& field,
                              SliceMeshStats& stats, Budget& budget) {
    const VoxelBox box = slice_voxel_box(state, options);
    const int nx = box.n[0], ny = box.n[1], nz = box.n[2];
    const double h = box.h;
    stats.box = box;
    stats.mm_per_unit = options.size_mm / (std::max({nx, ny, nz}) * h);
    switch (options.thicken.unit) {
    case Length::Unit::world:
        stats.thicken = options.thicken.value;
        break;
    case Length::Unit::voxels:
        stats.thicken = options.thicken.value * h;
        break;
    case Length::Unit::mm:
        stats.thicken = options.thicken.value / stats.mm_per_unit;
        break;
    }
    const float epsilon = static_cast<float>(stats.thicken);

    FieldGrid grid;
    grid.corner = world_point(state.frame, box.center(0, 0, 0));
    for (int a = 0; a < 3; ++a) grid.step[a] = h * state.frame.axes[a];
    grid.n = box.n;
    grid.max_iterations = state.max_iterations;
    grid.bailout = std::max(options.bailout, state.raymarch.bailout);
    grid.formula = state.formula;
    grid.fixed = state.fixed;
    grid.power = state.power;

    // 1. Field -> bits. The stages' shares of the progress bar are rough shares of the time.
    budget.stage("field", 0.0, 0.35);
    auto start = Clock::now();
    BitGrid solid(nx, ny, nz);
    auto thresholded = co_await field.classify(
        grid, epsilon,
        [&](int k, std::span<const std::uint8_t> bytes) {
            for (int j = 0; j < ny; ++j) {
                std::uint64_t* row = solid.row(j, k);
                const std::uint8_t* b = &bytes[static_cast<std::size_t>(j) * nx];
                int i = 0;
                for (; i + 8 <= nx; i += 8) row[i >> 6] |= pack8(b + i) << (i & 63);
                for (; i < nx; ++i)
                    if (b[i]) row[i >> 6] |= std::uint64_t{1} << (i & 63);
            }
        },
        budget);
    if (!thresholded) co_return mj::unexpected(thresholded.error());
    stats.field_seconds = seconds_since(start);
    stats.solid_voxels = co_await count_solid(solid, budget);

    // 2. Cleanup on the bits.
    if (options.close_radius > 0) {
        budget.stage("close", 0.35, 0.4);
        start = Clock::now();
        stats.closed_voxels = co_await close_solid(solid, options.close_radius, budget);
        stats.close_seconds = seconds_since(start);
    }
    if (options.fill_cavities) {
        budget.stage("fill", 0.4, 0.45);
        start = Clock::now();
        stats.filled_voxels = co_await fill_enclosed(solid, budget);
        stats.fill_seconds = seconds_since(start);
    }
    budget.stage("components", 0.45, 0.5);
    start = Clock::now();
    std::int64_t min_component = options.min_component;
    if (options.min_component_fraction > 0.0) {
        const std::size_t count = co_await count_solid(solid, budget);
        min_component = static_cast<std::int64_t>(
            std::ceil(options.min_component_fraction * static_cast<double>(count)));
    }
    stats.components = co_await remove_small_components(solid, min_component, budget);
    stats.components_seconds = seconds_since(start);
    stats.final_voxels = co_await count_solid(solid, budget);
    if (stats.final_voxels == 0)
        co_return mj::unexpected(Error{"nothing solid in the box (try more iterations, a "
                                       "different box or --thicken)"});

    // 3. Field again, for vertex placement; the bits decide inside and outside.
    budget.stage("surface", 0.5, 0.92);
    start = Clock::now();
    MarchingCubes marching(box, solid);
    std::vector<float> shifted(static_cast<std::size_t>(nx) * ny);
    double marching_seconds = 0.0;
    const float bounded = static_cast<float>(-0.5 * h) - epsilon;
    std::size_t needed_voxels = 0;
    VoxelField::Needed needed;
    if (options.skip_unneeded)
        needed = [&](int k, std::span<std::uint8_t> out) {
            boundary_voxels(solid, k, out);
            for (const std::uint8_t b : out) needed_voxels += b;
        };
    if (field.float_targets()) {
        auto surfaced = co_await field.evaluate(
            grid,
            [&](int, std::span<const float> values) {
                const auto t0 = Clock::now();
                // Bounded voxels get half a voxel inside the set boundary.
                for (std::size_t i = 0; i < values.size(); ++i)
                    shifted[i] = values[i] < 0.0f ? bounded : values[i] - epsilon;
                marching.add_slab(shifted);
                marching_seconds += seconds_since(t0);
            },
            needed, budget);
        if (!surfaced) co_return mj::unexpected(surfaced.error());
    } else {
        // No float targets (WebGL 2 without EXT_color_buffer_float): from the bits alone,
        // every vertex halfway between voxel centres, a terraced surface.
        const float half = static_cast<float>(0.5 * h);
        for (int k = 0; k < nz; ++k) {
            const auto t0 = Clock::now();
            for (int j = 0; j < ny; ++j)
                for (int i = 0; i < nx; ++i)
                    shifted[static_cast<std::size_t>(j) * nx + i] =
                        solid.get(i, j, k) ? -half : half;
            marching.add_slab(shifted);
            marching_seconds += seconds_since(t0);
            budget.progress(double(k + 1) / nz);
            co_await budget;
        }
        needed_voxels = 0; // no field evaluated
    }
    auto mesh = marching.finish();
    if (!mesh) co_return mj::unexpected(mesh.error());
    stats.surface_seconds = seconds_since(start);
    stats.marching_cubes_seconds = marching_seconds;
    stats.needed_voxels = options.skip_unneeded ? needed_voxels : solid.voxels();

    // 4. Colours, millimetres, print orientation. Swapping y and z mirrors, so the triangles
    // turn around to keep facing outwards.
    constexpr std::size_t chunk = 16384; // vertices or triangles between looks at the budget
    if (options.colors) {
        budget.stage("colours", 0.92, 0.98);
        mesh->colors.resize(mesh->vertices.size());
        for (std::size_t v = 0; v < mesh->vertices.size(); ++v) {
            if (v % chunk == 0 && v > 0) {
                budget.progress(static_cast<double>(v) /
                                static_cast<double>(mesh->vertices.size()));
                co_await budget;
            }
            const auto& p = mesh->vertices[v];
            mesh->colors[v] = surface_color(world_point(state.frame, {p[0], p[1], p[2]}),
                                            state.raymarch.detail_scale);
        }
    }
    budget.stage("millimetres", 0.98, 1.0);
    const double s = stats.mm_per_unit;
    for (std::size_t v = 0; v < mesh->vertices.size(); ++v) {
        if (v % (4 * chunk) == 0 && v > 0) co_await budget;
        auto& p = mesh->vertices[v];
        p = {static_cast<float>((p[0] - box.min[0]) * s),
             static_cast<float>((p[2] - box.min[2]) * s),
             static_cast<float>((p[1] - box.min[1]) * s)};
    }
    for (std::size_t t = 0; t < mesh->triangles.size(); ++t) {
        if (t % (4 * chunk) == 0 && t > 0) co_await budget;
        std::swap(mesh->triangles[t][1], mesh->triangles[t][2]);
    }
    co_return std::move(mesh);
}

} // namespace mj
