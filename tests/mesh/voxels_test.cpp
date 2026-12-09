#include "mesh/voxels.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <functional>
#include <random>
#include <vector>

using namespace mj;

namespace {

BitGrid make_grid(int nx, int ny, int nz, const std::function<bool(int, int, int)>& solid) {
    BitGrid grid(nx, ny, nz);
    for (int z = 0; z < nz; ++z)
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x)
                if (solid(x, y, z)) grid.set(x, y, z);
    return grid;
}

double radius(double x, double y, double z, double cx, double cy, double cz) {
    return std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy) + (z - cz) * (z - cz));
}

// Plain breadth-first labelling, one voxel at a time: the reference for the row-wise fill.
// Returns a label per voxel (-1 where `inside` is false), labels counted from 0.
std::vector<int> label(const BitGrid& g, bool inside, bool edges, int& count) {
    const int nx = g.nx(), ny = g.ny(), nz = g.nz();
    std::vector<int> labels(g.voxels(), -1);
    const auto at = [&](int x, int y, int z) {
        return (static_cast<std::size_t>(z) * ny + y) * nx + x;
    };
    count = 0;
    std::vector<std::array<int, 3>> queue;
    for (int z = 0; z < nz; ++z)
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x) {
                if (g.get(x, y, z) != inside || labels[at(x, y, z)] >= 0) continue;
                labels[at(x, y, z)] = count;
                queue = {{x, y, z}};
                while (!queue.empty()) {
                    const auto [px, py, pz] = queue.back();
                    queue.pop_back();
                    for (int dz = -1; dz <= 1; ++dz)
                        for (int dy = -1; dy <= 1; ++dy)
                            for (int dx = -1; dx <= 1; ++dx) {
                                const int d = std::abs(dx) + std::abs(dy) + std::abs(dz);
                                if (d == 0 || d > (edges ? 2 : 1)) continue;
                                const int qx = px + dx, qy = py + dy, qz = pz + dz;
                                if (qx < 0 || qy < 0 || qz < 0 || qx >= nx || qy >= ny || qz >= nz)
                                    continue;
                                if (g.get(qx, qy, qz) != inside || labels[at(qx, qy, qz)] >= 0)
                                    continue;
                                labels[at(qx, qy, qz)] = count;
                                queue.push_back({qx, qy, qz});
                            }
                }
                ++count;
            }
    return labels;
}

} // namespace

TEST_CASE("bit grid basics") {
    BitGrid g(70, 3, 2); // two words per row, the second partly used
    CHECK(g.words_per_row() == 2);
    CHECK(g.count() == 0);
    g.set(0, 0, 0);
    g.set(69, 2, 1);
    g.set(64, 1, 0);
    CHECK(g.get(69, 2, 1));
    CHECK_FALSE(g.get(68, 2, 1));
    CHECK(g.count() == 3);
    g.complement();
    CHECK(g.count() == g.voxels() - 3);
    CHECK_FALSE(g.get(64, 1, 0));
    g.set(5, 1, 1, false);
    CHECK(g.count() == g.voxels() - 4);
}

TEST_CASE("a hollow sphere gets its cavity filled") {
    const int n = 40;
    const BitGrid shell = make_grid(n, n, n, [](int x, int y, int z) {
        const double r = radius(x, y, z, 19.5, 19.5, 19.5);
        return r >= 10.0 && r <= 15.0;
    });
    const BitGrid ball = make_grid(
        n, n, n, [](int x, int y, int z) { return radius(x, y, z, 19.5, 19.5, 19.5) <= 15.0; });
    BitGrid filled = shell;
    CHECK(fill_enclosed(filled) == ball.count() - shell.count());
    CHECK(filled == ball);
    CHECK(fill_enclosed(filled) == 0); // nothing left to fill
}

TEST_CASE("cavities open to the box boundary stay open") {
    const int n = 32;
    // A shell centred on a box face: cut in half, its cavity opens to the outside.
    BitGrid open = make_grid(n, n, n, [](int x, int y, int z) {
        const double r = radius(x, y, z, 15.5, 15.5, 0.0);
        return r >= 6.0 && r <= 10.0;
    });
    CHECK(fill_enclosed(open) == 0);
    // A shell whose outside touches the box boundary while its cavity stays closed.
    BitGrid touching = make_grid(n, n, n, [](int x, int y, int z) {
        const double r = radius(x, y, z, 15.5, 15.5, 15.5);
        return r >= 8.0 && r <= 17.0;
    });
    const std::size_t before = touching.count();
    const std::size_t cavity = fill_enclosed(touching);
    CHECK(cavity > 0);
    CHECK(touching.count() == before + cavity);
    CHECK(touching.get(15, 15, 15));
}

TEST_CASE("an outside pocket joined only along an edge is enclosed (6-connected outside)") {
    // A solid block with a hollow voxel at (2, 2, 2) and a channel from (3, 3, 2) to the
    // box face at x = 7. The channel touches the pocket along an edge only.
    BitGrid g = make_grid(8, 8, 8, [](int, int, int) { return true; });
    g.set(2, 2, 2, false);
    for (int x = 3; x < 8; ++x) g.set(x, 3, 2, false);
    CHECK(fill_enclosed(g) == 1);
    CHECK(g.get(2, 2, 2));
    CHECK_FALSE(g.get(3, 3, 2));
}

TEST_CASE("small components are removed, the largest kept") {
    const int n = 48;
    BitGrid g = make_grid(n, n, n, [](int x, int y, int z) {
        return radius(x, y, z, 24, 24, 24) <= 12.0 || // main body
               radius(x, y, z, 4, 4, 4) <= 2.0 ||     // small blobs
               (x == 44 && y == 44 && z == 44) || (x == 44 && y == 4 && z == 40);
    });
    const BitGrid main_body =
        make_grid(n, n, n, [](int x, int y, int z) { return radius(x, y, z, 24, 24, 24) <= 12.0; });

    BitGrid all = g;
    ComponentStats keep_all = remove_small_components(all, 0);
    CHECK(keep_all.components == 4);
    CHECK(keep_all.kept == 4);
    CHECK(all == g);

    BitGrid medium = g;
    ComponentStats some = remove_small_components(medium, 10);
    CHECK(some.kept == 2);
    CHECK(some.removed_voxels == 2);

    BitGrid largest = g;
    ComponentStats one = remove_small_components(largest, -1);
    CHECK(one.kept == 1);
    CHECK(one.largest == main_body.count());
    CHECK(largest == main_body);
}

TEST_CASE("solid connectivity is 18: edges join, corners do not") {
    BitGrid edge(4, 4, 4);
    edge.set(1, 1, 1);
    edge.set(2, 2, 1); // shares an edge
    CHECK(remove_small_components(edge, 0).components == 1);
    BitGrid corner(4, 4, 4);
    corner.set(1, 1, 1);
    corner.set(2, 2, 2); // shares a corner only
    CHECK(remove_small_components(corner, 0).components == 2);
}

TEST_CASE("row-wise flood fill agrees with a voxel-wise reference on random grids") {
    std::mt19937 rng(11);
    for (const double density : {0.3, 0.5, 0.65}) {
        std::bernoulli_distribution solid(density);
        const BitGrid g = make_grid(70, 13, 9, [&](int, int, int) { return solid(rng); });
        INFO("density " << density);

        int solid_count = 0;
        label(g, true, true, solid_count);
        BitGrid copy = g;
        CHECK(remove_small_components(copy, 0).components == static_cast<std::size_t>(solid_count));

        // Outside components touching the box boundary stay; the rest is filled.
        int outside_count = 0;
        const std::vector<int> outside = label(g, false, false, outside_count);
        std::vector<bool> open(static_cast<std::size_t>(outside_count), false);
        for (int z = 0; z < g.nz(); ++z)
            for (int y = 0; y < g.ny(); ++y)
                for (int x = 0; x < g.nx(); ++x) {
                    const int l = outside[(static_cast<std::size_t>(z) * g.ny() + y) * g.nx() + x];
                    if (l >= 0 && (x == 0 || y == 0 || z == 0 || x == g.nx() - 1 ||
                                   y == g.ny() - 1 || z == g.nz() - 1))
                        open[static_cast<std::size_t>(l)] = true;
                }
        BitGrid expected = g;
        std::size_t enclosed = 0;
        for (int z = 0; z < g.nz(); ++z)
            for (int y = 0; y < g.ny(); ++y)
                for (int x = 0; x < g.nx(); ++x) {
                    const int l = outside[(static_cast<std::size_t>(z) * g.ny() + y) * g.nx() + x];
                    if (l >= 0 && !open[static_cast<std::size_t>(l)]) {
                        expected.set(x, y, z);
                        ++enclosed;
                    }
                }
        BitGrid filled = g;
        CHECK(fill_enclosed(filled) == enclosed);
        CHECK(filled == expected);
    }
}

TEST_CASE("closing bridges a narrow gap and never removes solid") {
    const int n = 40;
    const BitGrid g = make_grid(n, n, n, [](int x, int y, int z) {
        return radius(x, y, z, 12, 20, 20) <= 8.0 || radius(x, y, z, 30, 20, 20) <= 8.0;
    }); // one empty voxel (x = 21) between the balls
    BitGrid closed = g;
    CHECK(remove_small_components(closed, 0).components == 2);
    const std::size_t added = close_solid(closed, 2);
    CHECK(added > 0);
    for (int z = 0; z < n; ++z)
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
                if (g.get(x, y, z)) REQUIRE(closed.get(x, y, z));
    CHECK(remove_small_components(closed, 0).components == 1);
    // A solid that fills the box is unchanged: the box faces are not eroded.
    BitGrid full = make_grid(10, 10, 10, [](int, int, int) { return true; });
    CHECK(close_solid(full, 3) == 0);
    CHECK(full.count() == 1000);
}
