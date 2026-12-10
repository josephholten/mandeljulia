// Stages that pause (mesh/resumable.hpp): the task type itself, and the CPU passes of the
// mesh pipeline run in many small steps against the same passes straight through.

#include "mesh/mesh_io.hpp"
#include "mesh/resumable.hpp"
#include "mesh/voxels.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

using namespace mj;

namespace {

// Counts its live instances: what a cancelled task must free.
struct Held {
    static inline int alive = 0;
    Held() { ++alive; }
    Held(const Held&) = delete;
    ~Held() { --alive; }
};

Task<int> count_to(int n, Budget& budget) {
    Held held;
    int sum = 0;
    for (int i = 1; i <= n; ++i) {
        sum += i;
        co_await budget;
    }
    co_return sum;
}

Task<int> two_stages(Budget& budget) {
    Held held;
    const int a = co_await count_to(10, budget);
    const int b = co_await count_to(5, budget);
    co_return a + b;
}

// Resumes with a budget that pauses at every look until the task ends; returns the result.
template <class T> T stepwise(Task<T> task, Budget& budget, int& resumes) {
    budget.always_pause();
    resumes = 0;
    while (!task.resume(budget)) ++resumes;
    return std::move(task.result());
}

BitGrid random_grid(int nx, int ny, int nz, double density, unsigned seed) {
    std::mt19937 random(seed);
    std::bernoulli_distribution solid(density);
    BitGrid grid(nx, ny, nz);
    for (int z = 0; z < nz; ++z)
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x)
                if (solid(random)) grid.set(x, y, z);
    return grid;
}

std::string file_bytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

} // namespace

TEST_CASE("a task runs straight through with an unlimited budget") {
    Budget budget;
    CHECK(run(two_stages(budget), budget) == 55 + 15);
    CHECK(Held::alive == 0);
}

TEST_CASE("a task pauses at every look when the budget says so, and resumes where it was") {
    Budget budget;
    int resumes = 0;
    CHECK(stepwise(two_stages(budget), budget, resumes) == 70);
    CHECK(resumes == 15); // one pause per co_await budget in the inner stages
    CHECK(Held::alive == 0);
}

TEST_CASE("a time slice pauses once it is used up") {
    Budget budget;
    budget.start_slice(std::chrono::hours(1));
    Task<int> task = two_stages(budget);
    CHECK(task.resume(budget)); // all within the slice
    budget.start_slice(Budget::Clock::duration::zero());
    Task<int> other = two_stages(budget);
    CHECK_FALSE(other.resume(budget));
}

TEST_CASE("destroying a paused task frees every stage's frame") {
    Budget budget;
    budget.always_pause();
    {
        Task<int> task = two_stages(budget);
        for (int i = 0; i < 12; ++i) REQUIRE_FALSE(task.resume(budget)); // in the second stage
        CHECK(Held::alive == 2); // the outer stage's and the inner one's
    }
    CHECK(Held::alive == 0);
}

#ifdef __cpp_exceptions
namespace {

// The throw depends on an argument so that the coroutine also has a co_return: MSVC's C4033
// ("must return a value") does not see that a throw ends it.
Task<int> throws(Budget& budget, bool really) {
    co_await budget;
    if (really) throw std::runtime_error("inner");
    co_return 0;
}

Task<int> awaits_a_throw(Budget& budget) {
    co_return co_await throws(budget, true);
}

} // namespace

TEST_CASE("an exception passes from the inner stage to result()") {
    Budget budget;
    budget.always_pause();
    Task<int> task = awaits_a_throw(budget);
    while (!task.resume(budget)) {
    }
    CHECK_THROWS_AS(task.result(), std::runtime_error);
}
#endif

TEST_CASE("cleanup passes in small steps give what they give straight through") {
    for (unsigned seed = 1; seed <= 4; ++seed) {
        CAPTURE(seed);
        const BitGrid grid = random_grid(70, 33, 29, seed % 2 ? 0.35 : 0.6, seed);
        Budget budget;
        int resumes = 0;

        BitGrid straight = grid, stepped = grid;
        const std::size_t filled = fill_enclosed(straight);
        CHECK(stepwise(fill_enclosed(stepped, budget), budget, resumes) == filled);
        CHECK(stepped == straight);
        CHECK(resumes >= 29); // at least one pause per plane

        const ComponentStats expected = remove_small_components(straight, -1);
        const ComponentStats got =
            stepwise(remove_small_components(stepped, -1, budget), budget, resumes);
        CHECK(got.components == expected.components);
        CHECK(got.largest == expected.largest);
        CHECK(got.removed_voxels == expected.removed_voxels);
        CHECK(stepped == straight);
        CHECK(resumes >= 29);

        const std::size_t closed = close_solid(straight, 2);
        CHECK(stepwise(close_solid(stepped, 2, budget), budget, resumes) == closed);
        CHECK(stepped == straight);

        CHECK(stepwise(count_solid(stepped, budget), budget, resumes) == straight.count());
    }
}

TEST_CASE("a flood fill stopped after some rows goes on where it stopped") {
    const BitGrid grid = random_grid(90, 40, 40, 0.3, 7);
    BitGrid a(grid.nx(), grid.ny(), grid.nz()), b = a;
    FloodFill straight(grid, true, a, Connectivity::face6);
    straight.seed_boundary();
    const std::size_t reached = straight.run();
    FloodFill stepped(grid, true, b, Connectivity::face6);
    stepped.seed_boundary();
    int steps = 1;
    while (!stepped.step(3)) ++steps;
    CHECK(stepped.take_count() == reached);
    CHECK(a == b);
    CHECK(steps > 100);
}

TEST_CASE("cancelling cleanup passes midway") {
    // The outside grid, the flood fill's queue and the component list go with the task;
    // the asan preset checks that nothing leaks.
    for (int steps : {1, 2, 5, 40}) {
        BitGrid grid = random_grid(64, 64, 64, 0.4, 3);
        Budget budget;
        budget.always_pause();
        {
            Task<std::size_t> fill = fill_enclosed(grid, budget);
            for (int i = 0; i < steps; ++i) REQUIRE_FALSE(fill.resume(budget));
        }
        {
            Budget other;
            other.always_pause();
            Task<ComponentStats> components = remove_small_components(grid, -1, other);
            for (int i = 0; i < steps; ++i) REQUIRE_FALSE(components.resume(other));
        }
        // What is left is still a grid the passes work on.
        BitGrid copy = grid;
        CHECK(fill_enclosed(copy) <= grid.voxels());
    }
}

TEST_CASE("the mesh writers in small steps write the same files") {
    Mesh mesh;
    std::mt19937 random(5);
    std::uniform_real_distribution<float> coordinate(0.0f, 100.0f);
    for (int v = 0; v < 50000; ++v) {
        mesh.vertices.push_back({coordinate(random), coordinate(random), coordinate(random)});
        mesh.colors.push_back({static_cast<std::uint8_t>(v), 7, 9});
    }
    std::uniform_int_distribution<std::uint32_t> vertex(0, 49999);
    for (int t = 0; t < 100000; ++t)
        mesh.triangles.push_back({vertex(random), vertex(random), vertex(random)});

    const std::filesystem::path dir = MJ_MESH_TEST_OUT;
    std::filesystem::create_directories(dir);
    Budget budget;
    int resumes = 0;
    REQUIRE(write_stl(dir / "straight.stl", mesh));
    REQUIRE(stepwise(write_stl(dir / "stepped.stl", mesh, budget), budget, resumes));
    CHECK(resumes == 3); // 100000 triangles, 32768 per step
    CHECK(file_bytes(dir / "stepped.stl") == file_bytes(dir / "straight.stl"));
    REQUIRE(write_ply(dir / "straight.ply", mesh));
    REQUIRE(stepwise(write_ply(dir / "stepped.ply", mesh, budget), budget, resumes));
    CHECK(resumes > 3);
    CHECK(file_bytes(dir / "stepped.ply") == file_bytes(dir / "straight.ply"));
}
