#pragma once

// Mesh files (binary STL and PLY) and the checks a slicer cares about.

#include "core/state.hpp"
#include "mesh/mesh.hpp"
#include "mesh/resumable.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace mj {

// Binary STL: the universal format, unindexed, no colour.
Result<void> write_stl(const std::filesystem::path& path, const Mesh& mesh);
// Binary little-endian PLY, indexed, with per-vertex colour if the mesh has it.
Result<void> write_ply(const std::filesystem::path& path, const Mesh& mesh);
// By extension: .stl or .ply.
Result<void> write_mesh(const std::filesystem::path& path, const Mesh& mesh);
// The writers as stages (mesh/resumable.hpp), pausing every few thousand triangles; `mesh`
// must outlive the task.
Task<Result<void>> write_stl(std::filesystem::path path, const Mesh& mesh, Budget& budget);
Task<Result<void>> write_ply(std::filesystem::path path, const Mesh& mesh, Budget& budget);

// Readers for what the writers produce (tests, tools). STL comes back unwelded: three
// vertices per triangle.
Result<Mesh> read_stl(const std::filesystem::path& path);
Result<Mesh> read_ply(const std::filesystem::path& path);

struct MeshReport {
    std::size_t vertices = 0; // referenced by a triangle
    std::size_t triangles = 0;
    std::size_t edges = 0;
    std::size_t boundary_edges = 0;       // in one triangle only
    std::size_t nonmanifold_edges = 0;    // in more than two
    std::size_t misoriented_edges = 0;    // in two triangles that traverse it the same way
    std::size_t nonmanifold_vertices = 0; // triangles around it do not form one disk
    std::size_t degenerate_triangles = 0; // repeated vertex or zero area
    std::size_t components = 0;
    std::int64_t euler = 0; // V - E + F: 2 per sphere, 2 - 2g per closed surface of genus g
    double volume = 0.0;    // signed; positive when triangles face outwards
    double area = 0.0;
    Vec3 min{}, max{};

    bool watertight() const { return boundary_edges == 0 && nonmanifold_edges == 0; }
    bool oriented() const { return misoriented_edges == 0; }
    bool manifold() const { return watertight() && oriented() && nonmanifold_vertices == 0; }
};

// Every edge and vertex is checked by looking at the triangles around each vertex (in
// parallel); memory is about 16 bytes per triangle on top of the mesh.
MeshReport check_mesh(const Mesh& mesh);

} // namespace mj
