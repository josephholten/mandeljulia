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

HeadlessContext& context() {
    static auto context = HeadlessContext::create();
    REQUIRE_MESSAGE(context, (context ? "" : context.error().message));
    static const bool once = [] {
        MESSAGE((*context)->description());
        return true;
    }();
    (void)once;
    return **context;
}

VoxelField& field() {
    static auto created =
        VoxelField::create(ShaderFiles::directory(MJ_SOURCE_SHADER_DIR), context().target());
    REQUIRE_MESSAGE(created, (created ? "" : created.error().message));
    return **created;
}

// A framebuffer, viewport and scissor box standing in for the viewer's, which the pipeline
// must leave as they are whenever it pauses.
struct ViewerState {
    GLuint texture = 0, framebuffer = 0;
    ViewerState() {
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        glViewport(3, 4, 50, 60);
        glDisable(GL_SCISSOR_TEST);
    }
    ~ViewerState() {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &framebuffer);
        glDeleteTextures(1, &texture);
    }
    bool intact() const {
        GLint bound = 0, viewport[4] = {0, 0, 0, 0}, current_texture = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &current_texture);
        return static_cast<GLuint>(bound) == framebuffer && viewport[0] == 3 && viewport[1] == 4 &&
               viewport[2] == 50 && viewport[3] == 60 && !glIsEnabled(GL_SCISSOR_TEST) &&
               static_cast<GLuint>(current_texture) == texture;
    }
};

SliceMeshOptions small_mesh() {
    SliceMeshOptions options;
    options.resolution = 40;
    return options;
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

TEST_CASE("voxel field of the other orbit maps matches the CPU orbit") {
    const std::pair<Formula, int> cases[] = {
        {Formula::quaternion_mandelbrot, 2},  {Formula::quaternion_julia, 2},
        {Formula::bicomplex_mandelbrot, 2},   {Formula::complex_pair, 3},
        {Formula::burning_ship, 2},           {Formula::tricorn, 2},
        {Formula::bristorbrot_mandelbrot, 2},
    };
    for (const auto& [formula, power] : cases) {
        CAPTURE(formula_name(formula));
        CAPTURE(power);
        ViewState state;
        state.formula = formula;
        state.power = power;
        state.fixed.c = {0.36, 0.48, 0.0, -0.2};
        FieldGrid grid;
        const double h = 3.0 / 16;
        grid.corner = {-1.5 + 0.5 * h, -1.5 + 0.5 * h, 0.1, -1.5 + 0.5 * h};
        grid.step = {Vec4{h, 0, 0, 0}, Vec4{0, h, 0, 0}, Vec4{0, 0, 0, h}};
        grid.n = {16, 16, 16};
        grid.max_iterations = 60;
        grid.bailout = 64.0;
        grid.formula = formula;
        grid.fixed = state.fixed;
        grid.power = power;
        const Formula4 f = formula4(state);
        int compared = 0, bounded = 0, class_mismatch = 0, value_mismatch = 0;
        auto ok = field().evaluate(grid, [&](int k, std::span<const float> values) {
            for (int j = 0; j < 16; ++j)
                for (int i = 0; i < 16; ++i) {
                    const Vec4 p =
                        grid.corner + i * grid.step[0] + j * grid.step[1] + k * grid.step[2];
                    const Orbit4 orbit =
                        orbit_with_derivatives(f, p, grid.max_iterations, 64.0 * 64.0);
                    const float gpu = values[static_cast<std::size_t>(j) * 16 + i];
                    ++compared;
                    bounded += orbit.escape < 0;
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
        CHECK(bounded > compared / 50); // the box holds some of the set
        CHECK(class_mismatch <= compared / 200);
        CHECK(value_mismatch <= compared / 200);
    }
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

TEST_CASE("the pipeline in small steps gives the same mesh and leaves the GL state alone") {
    SliceMeshStats stats;
    const auto reference = mesh_slice(jan_default(), small_mesh(), field(), stats);
    REQUIRE_MESSAGE(reference, (reference ? "" : reference.error().message));

    // One slab per read-back, draws of a few rows, and a pause at every chance.
    field().set_pacing({1, 500});
    int resumes = 0;
    bool intact = true;
    Result<Mesh> stepped;
    {
        const ViewerState viewer;
        Budget budget;
        budget.always_pause();
        SliceMeshStats stepped_stats;
        Task<Result<Mesh>> task =
            mesh_slice(jan_default(), small_mesh(), field(), stepped_stats, budget);
        while (!task.resume(budget)) {
            ++resumes;
            intact = intact && viewer.intact();
        }
        intact = intact && viewer.intact();
        stepped = std::move(task.result());
    }
    field().set_pacing(VoxelField::straight_through());
    CHECK(glGetError() == GL_NO_ERROR);
    REQUIRE_MESSAGE(stepped, (stepped ? "" : stepped.error().message));
    CHECK(intact);
    CHECK(resumes > 300); // 40 slabs in 4 draws each, twice, and the CPU passes
    CHECK(stepped->vertices == reference->vertices);
    CHECK(stepped->triangles == reference->triangles);
    CHECK(stepped->colors == reference->colors);
}

TEST_CASE("an export cancelled midway leaves the GL state alone, and the next one is whole") {
    SliceMeshStats stats;
    const auto reference = mesh_slice(jan_default(), small_mesh(), field(), stats);
    REQUIRE(reference);
    field().set_pacing({1, 500});
    for (int steps : {1, 30, 200, 330}) {
        CAPTURE(steps);
        const ViewerState viewer;
        {
            Budget budget;
            budget.always_pause();
            Task<Result<Mesh>> task =
                mesh_slice(jan_default(), small_mesh(), field(), stats, budget);
            for (int i = 0; i < steps; ++i) REQUIRE_FALSE(task.resume(budget));
        } // cancelled: the coroutines, their grids and their GL objects go
        CHECK(viewer.intact());
        CHECK(glGetError() == GL_NO_ERROR);
    }
    field().set_pacing(VoxelField::straight_through());
    const auto again = mesh_slice(jan_default(), small_mesh(), field(), stats);
    REQUIRE(again);
    CHECK(again->triangles == reference->triangles);
    CHECK(again->vertices == reference->vertices);
}

TEST_CASE("the field's programs build across resumes") {
    Budget budget;
    budget.always_pause();
    auto task = VoxelField::create(ShaderFiles::directory(MJ_SOURCE_SHADER_DIR), context().target(),
                                   budget);
    while (!task.resume(budget)) {
    }
    auto& created = task.result();
    REQUIRE_MESSAGE(created, (created ? "" : created.error().message));
    CHECK((*created)->float_targets());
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
