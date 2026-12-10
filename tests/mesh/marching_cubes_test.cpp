#include "mesh/marching_cubes.hpp"
#include "mesh/mesh_io.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <functional>
#include <numbers>
#include <random>
#include <vector>

using namespace mj;

namespace {

// Marching cubes of an analytic field (negative inside), sampled at voxel centres.
Mesh mesh_field(const VoxelBox& box, const std::function<double(const Vec3&)>& f) {
    BitGrid solid(box.n[0], box.n[1], box.n[2]);
    std::vector<std::vector<float>> slabs(static_cast<std::size_t>(box.n[2]));
    for (int k = 0; k < box.n[2]; ++k) {
        auto& slab = slabs[static_cast<std::size_t>(k)];
        for (int j = 0; j < box.n[1]; ++j)
            for (int i = 0; i < box.n[0]; ++i) {
                const double v = f(box.center(i, j, k));
                slab.push_back(static_cast<float>(v));
                if (v <= 0.0) solid.set(i, j, k);
            }
    }
    MarchingCubes marching(box, solid);
    for (const auto& slab : slabs) marching.add_slab(slab);
    auto mesh = marching.finish();
    REQUIRE(mesh);
    return std::move(*mesh);
}

void check_closed(const MeshReport& r) {
    CHECK(r.triangles > 0);
    CHECK(r.boundary_edges == 0);
    CHECK(r.nonmanifold_edges == 0);
    CHECK(r.misoriented_edges == 0);
    CHECK(r.nonmanifold_vertices == 0);
    CHECK(r.degenerate_triangles == 0);
    CHECK(r.manifold());
    CHECK(r.volume > 0.0);
}

} // namespace

TEST_CASE("a ball: closed, outward, right volume, Euler characteristic 2") {
    const double radius = 0.7;
    const VoxelBox box = make_voxel_box({-1, -1, -1}, {1, 1, 1}, 40);
    const Mesh mesh =
        mesh_field(box, [&](const Vec3& p) { return std::hypot(p[0], p[1], p[2]) - radius; });
    const MeshReport r = check_mesh(mesh);
    check_closed(r);
    CHECK(r.components == 1);
    CHECK(r.euler == 2);
    const double exact = 4.0 / 3.0 * std::numbers::pi * radius * radius * radius;
    CHECK(r.volume == doctest::Approx(exact).epsilon(0.02));
    CHECK(r.area == doctest::Approx(4.0 * std::numbers::pi * radius * radius).epsilon(0.05));
}

TEST_CASE("a torus: Euler characteristic 0") {
    const double big = 0.6, small = 0.25;
    const VoxelBox box = make_voxel_box({-1, -1, -0.5}, {1, 1, 0.5}, 64);
    CHECK(box.n[2] == 32);
    const Mesh mesh = mesh_field(
        box, [&](const Vec3& p) { return std::hypot(std::hypot(p[0], p[1]) - big, p[2]) - small; });
    const MeshReport r = check_mesh(mesh);
    check_closed(r);
    CHECK(r.components == 1);
    CHECK(r.euler == 0);
    const double exact = 2.0 * std::numbers::pi * std::numbers::pi * big * small * small;
    CHECK(r.volume == doctest::Approx(exact).epsilon(0.03));
}

TEST_CASE("solids cut by the box get flat faces on the box") {
    // All solid: the mesh is the box itself, its edges chamfered by half a voxel.
    const VoxelBox box = make_voxel_box({0, 0, 0}, {2, 1, 1}, 64);
    const MeshReport full = check_mesh(mesh_field(box, [](const Vec3&) { return -1.0; }));
    check_closed(full);
    CHECK(full.euler == 2);
    const double chamfers = 16 * 0.5 * (0.25 * box.h * box.h); // box edges: 16 units long
    CHECK(full.volume == doctest::Approx(2.0 - chamfers).epsilon(1e-4));
    CHECK(full.min[0] == doctest::Approx(0.0));
    CHECK(full.max[0] == doctest::Approx(2.0));

    // A ball sticking out of the box on all sides: a cube with rounded edges.
    const VoxelBox cube = make_voxel_box({-1, -1, -1}, {1, 1, 1}, 30);
    const MeshReport cut = check_mesh(
        mesh_field(cube, [](const Vec3& p) { return std::hypot(p[0], p[1], p[2]) - 1.5; }));
    check_closed(cut);
    CHECK(cut.euler == 2);
    CHECK(cut.max[2] == doctest::Approx(1.0));
    CHECK(cut.volume < 8.0);
    CHECK(cut.volume > 7.0);
}

TEST_CASE("random voxel grids give closed manifolds, one surface per solid component") {
    // Exercises all 256 cube cases with both ambiguous-face patterns.
    std::mt19937 rng(5);
    // Rows of 11, 64 and 70 voxels: within one word, exactly one, across two.
    for (const auto& setting :
         {std::pair{0.2, 11}, {0.5, 11}, {0.8, 11}, {0.5, 64}, {0.35, 70}, {0.65, 70}}) {
        // Variables, not a structured binding: INFO captures them, which Clang 14 refuses.
        const double density = setting.first;
        const int nx = setting.second;
        std::bernoulli_distribution bit(density);
        std::uniform_real_distribution<float> magnitude(0.01f, 1.0f);
        const VoxelBox box = make_voxel_box({0, 0, 0}, {0.1 * nx, 0.9, 0.7}, nx);
        REQUIRE(box.n[0] == nx);
        BitGrid solid(box.n[0], box.n[1], box.n[2]);
        for (int k = 0; k < box.n[2]; ++k)
            for (int j = 0; j < box.n[1]; ++j)
                for (int i = 0; i < box.n[0]; ++i)
                    if (bit(rng)) solid.set(i, j, k);
        // Cavities would give extra surfaces; fill them so surfaces match components.
        fill_enclosed(solid);
        MarchingCubes marching(box, solid);
        for (int k = 0; k < box.n[2]; ++k) {
            std::vector<float> slab;
            for (int j = 0; j < box.n[1]; ++j)
                for (int i = 0; i < box.n[0]; ++i)
                    slab.push_back(solid.get(i, j, k) ? -magnitude(rng) : magnitude(rng));
            marching.add_slab(slab);
        }
        auto mesh = marching.finish();
        REQUIRE(mesh);
        INFO("density " << density << ", nx " << nx);
        const MeshReport r = check_mesh(*mesh);
        check_closed(r);
        BitGrid copy = solid;
        CHECK(r.components == remove_small_components(copy, 0).components);
    }
}

TEST_CASE("field values with the wrong sign are overridden by the bits") {
    // The field says "outside" everywhere, at half a voxel, and the bits say a 4^3 block is
    // solid (as after closing): the block still comes out closed, its overridden voxels
    // count as half a voxel inside, so its faces lie halfway between samples.
    const VoxelBox box = make_voxel_box({0, 0, 0}, {1, 1, 1}, 8);
    BitGrid solid(8, 8, 8);
    for (int k = 2; k < 6; ++k)
        for (int j = 2; j < 6; ++j)
            for (int i = 2; i < 6; ++i) solid.set(i, j, k);
    MarchingCubes marching(box, solid);
    const std::vector<float> slab(64, 0.5f / 8);
    for (int k = 0; k < 8; ++k) marching.add_slab(slab);
    auto mesh = marching.finish();
    REQUIRE(mesh);
    const MeshReport r = check_mesh(*mesh);
    check_closed(r);
    CHECK(r.euler == 2);
    CHECK(r.min[0] == doctest::Approx(2.0 / 8));
    CHECK(r.max[0] == doctest::Approx(6.0 / 8));
}

TEST_CASE("STL and PLY round trip") {
    const VoxelBox box = make_voxel_box({-1, -1, -1}, {1, 1, 1}, 12);
    Mesh mesh = mesh_field(box, [](const Vec3& p) { return std::hypot(p[0], p[1], p[2]) - 0.8; });
    for (std::size_t v = 0; v < mesh.vertices.size(); ++v)
        mesh.colors.push_back({static_cast<std::uint8_t>(v), 7, 200});
    const std::filesystem::path dir = MJ_MESH_TEST_OUT;
    std::filesystem::create_directories(dir);

    const auto stl = dir / "ball.stl";
    REQUIRE(write_mesh(stl, mesh));
    CHECK(std::filesystem::file_size(stl) == 84 + 50 * mesh.triangles.size());
    auto from_stl = read_stl(stl);
    REQUIRE(from_stl);
    REQUIRE(from_stl->triangles.size() == mesh.triangles.size());
    for (std::size_t t = 0; t < mesh.triangles.size(); t += 17)
        for (int i = 0; i < 3; ++i)
            CHECK(from_stl->vertices[3 * t + i] == mesh.vertices[mesh.triangles[t][i]]);
    // Unwelded, but the volume is the same.
    CHECK(check_mesh(*from_stl).volume == doctest::Approx(check_mesh(mesh).volume));

    const auto ply = dir / "ball.ply";
    REQUIRE(write_mesh(ply, mesh));
    auto from_ply = read_ply(ply);
    REQUIRE(from_ply);
    CHECK(from_ply->vertices == mesh.vertices);
    CHECK(from_ply->triangles == mesh.triangles);
    CHECK(from_ply->colors == mesh.colors);

    mesh.colors.clear();
    REQUIRE(write_mesh(ply, mesh));
    from_ply = read_ply(ply);
    REQUIRE(from_ply);
    CHECK(from_ply->colors.empty());
    CHECK(from_ply->triangles == mesh.triangles);

    CHECK_FALSE(write_mesh(dir / "ball.obj", mesh));
}
