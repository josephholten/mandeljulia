// mjmesh on the GPU, run on Mesa llvmpipe like the render tests: the voxel field against the
// CPU oracle (core/formulas), and a whole small mesh. Kept tiny; llvmpipe is slow.

#include "core/formulas.hpp"
#include "gpu/headless.hpp"
#include "mesh/mesh_io.hpp"
#include "mesh/slice_mesh.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <vector>

using namespace mj;

namespace {

VoxelField& field() {
    static auto context = HeadlessContext::create();
    REQUIRE_MESSAGE(context, (context ? "" : context.error().message));
    static const bool once = [] {
        MESSAGE((*context)->description());
        return true;
    }();
    (void)once;
    static auto created =
        VoxelField::create(ShaderFiles::directory(MJ_SOURCE_SHADER_DIR), (*context)->target());
    REQUIRE_MESSAGE(created, (created ? "" : created.error().message));
    return **created;
}

ViewState jan_default() {
    auto state = load_state_file(MJ_STATES_DIR "/jan_default.json");
    REQUIRE_MESSAGE(state, (state ? "" : state.error().message));
    state->max_iterations = 100;
    return *state;
}

} // namespace

TEST_CASE("voxel field matches the CPU orbit") {
    const ViewState state = jan_default();
    FieldGrid grid;
    const double h = 5.0 / 20;
    grid.corner = {-2.5 + 0.5 * h, -2.5 + 0.5 * h, -2.5 + 0.5 * h, 0.0};
    grid.step = {Vec4{h, 0, 0, 0}, Vec4{0, h, 0, 0}, Vec4{0, 0, h, 0}};
    grid.n = {20, 18, 16};
    grid.max_iterations = state.max_iterations;
    grid.bailout = 64.0;

    int slabs = 0, compared = 0, class_mismatch = 0, value_mismatch = 0;
    auto ok = field().evaluate(grid, [&](int k, std::span<const float> values) {
        CHECK(k == slabs++);
        REQUIRE(values.size() == 20u * 18u);
        for (int j = 0; j < 18; ++j)
            for (int i = 0; i < 20; ++i) {
                const Vec4 p = grid.corner + i * grid.step[0] + j * grid.step[1] + k * grid.step[2];
                const Orbit orbit = orbit_with_derivatives(p, grid.max_iterations, 64.0 * 64.0);
                const float gpu = values[static_cast<std::size_t>(j) * 20 + i];
                ++compared;
                if ((orbit.escape < 0) != (gpu < 0.0f)) {
                    ++class_mismatch;
                    continue;
                }
                const double cpu = orbit.distance();
                if (orbit.escape >= 0 && cpu > 1e-4 && std::abs(gpu - cpu) > 1e-3 * cpu + 1e-6)
                    ++value_mismatch;
            }
    });
    REQUIRE_MESSAGE(ok, (ok ? "" : ok.error().message));
    CHECK(slabs == 16);
    // fp32 against double: only points right at the boundary may differ.
    CHECK(class_mismatch <= compared / 200);
    CHECK(value_mismatch <= compared / 200);

    // Thresholding on the GPU agrees with thresholding the values.
    const double threshold = 0.05;
    std::vector<std::vector<float>> values;
    REQUIRE(field().evaluate(
        grid, [&](int, std::span<const float> v) { values.emplace_back(v.begin(), v.end()); }));
    int disagree = 0;
    REQUIRE(field().classify(grid, threshold, [&](int k, std::span<const std::uint8_t> solid) {
        for (std::size_t i = 0; i < solid.size(); ++i)
            disagree += (solid[i] != 0) != (values[static_cast<std::size_t>(k)][i] <= threshold);
    }));
    CHECK(disagree == 0);
}

TEST_CASE("skipped voxels come back as zero") {
    FieldGrid grid;
    grid.corner = {0.0, 0.0, 0.0, 0.0}; // all bounded: -1 where evaluated
    grid.step = {Vec4{1e-3, 0, 0, 0}, Vec4{0, 1e-3, 0, 0}, Vec4{0, 0, 1e-3, 0}};
    grid.n = {8, 8, 5};
    grid.max_iterations = 20;
    auto ok = field().evaluate(
        grid,
        [&](int k, std::span<const float> values) {
            for (std::size_t i = 0; i < values.size(); ++i)
                CHECK(values[i] == ((i + static_cast<std::size_t>(k)) % 2 ? -1.0f : 0.0f));
        },
        [](int k, std::span<std::uint8_t> needed) {
            for (std::size_t i = 0; i < needed.size(); ++i)
                needed[i] = (i + static_cast<std::size_t>(k)) % 2;
        });
    REQUIRE_MESSAGE(ok, (ok ? "" : ok.error().message));
}

TEST_CASE("a small mesh of Jan's default view is closed and manifold") {
    SliceMeshOptions options;
    options.resolution = 70; // rows span two words
    SliceMeshStats stats;
    auto mesh = mesh_slice(jan_default(), options, field(), stats);
    REQUIRE_MESSAGE(mesh, (mesh ? "" : mesh.error().message));
    const MeshReport r = check_mesh(*mesh);
    CHECK(r.manifold());
    CHECK(r.components == 1);
    CHECK(r.volume > 0.0);
    CHECK(r.max[0] <= 100.0 + 1e-3);
    CHECK(stats.components.kept == 1);
    CHECK(mesh->colors.size() == mesh->vertices.size());
    CHECK(stats.needed_voxels < stats.box.n[0] * stats.box.n[1] * stats.box.n[2] / 2);

    // Evaluating only the voxels next to the surface changes nothing.
    options.skip_unneeded = false;
    auto dense = mesh_slice(jan_default(), options, field(), stats);
    REQUIRE(dense);
    CHECK(dense->vertices == mesh->vertices);
    CHECK(dense->triangles == mesh->triangles);
}
