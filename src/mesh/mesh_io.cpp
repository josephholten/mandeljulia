#include "mesh/mesh_io.hpp"

#include "core/compat.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <numeric>
#include <sstream>
#include <string>
#ifndef __EMSCRIPTEN__
#include <thread>
#endif
#include <vector>

namespace mj {
namespace {

static_assert(std::endian::native == std::endian::little,
              "STL and PLY are written little-endian by copying memory");

template <class T> void put(std::vector<char>& buffer, const T& value) {
    const char* bytes = reinterpret_cast<const char*>(&value);
    buffer.insert(buffer.end(), bytes, bytes + sizeof(T));
}

template <class T> T get(const char* bytes) {
    T value;
    std::memcpy(&value, bytes, sizeof(T));
    return value;
}

Result<void> write_failed(const std::filesystem::path& path) {
    return mj::unexpected(Error{mj::format("{}: cannot write", path.string())});
}

// Writes `buffer` out once it holds about 4 MB.
bool flush(std::ofstream& out, std::vector<char>& buffer, bool force) {
    if (!force && buffer.size() < (std::size_t{4} << 20)) return true;
    out.write(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    buffer.clear();
    return static_cast<bool>(out);
}

std::array<float, 3> facet_normal(const std::array<float, 3>& a, const std::array<float, 3>& b,
                                  const std::array<float, 3>& c) {
    const double u[3] = {double(b[0]) - a[0], double(b[1]) - a[1], double(b[2]) - a[2]};
    const double v[3] = {double(c[0]) - a[0], double(c[1]) - a[1], double(c[2]) - a[2]};
    const double n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2],
                         u[0] * v[1] - u[1] * v[0]};
    const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (!(length > 0.0)) return {0.0f, 0.0f, 0.0f};
    return {static_cast<float>(n[0] / length), static_cast<float>(n[1] / length),
            static_cast<float>(n[2] / length)};
}

Result<std::string> read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return mj::unexpected(Error{mj::format("{}: cannot open", path.string())});
    std::ostringstream text;
    text << in.rdbuf();
    return std::move(text).str();
}

// Hardware threads to use; the web build has none (std::thread throws there).
unsigned thread_count() {
#ifdef __EMSCRIPTEN__
    return 1;
#else
    return std::max(1u, std::min(std::thread::hardware_concurrency(), 32u));
#endif
}

// Runs body(begin, end, thread) over [0, n) in contiguous chunks, one per thread. One chunk
// runs here, without starting a thread.
template <class Body> void parallel_chunks(std::size_t n, unsigned threads, Body body) {
    if (threads == 1) return body(0, n, 0u);
#ifndef __EMSCRIPTEN__ // thread_count() is 1 there
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t)
        pool.emplace_back(body, n * t / threads, n * (t + 1) / threads, t);
    for (std::thread& thread : pool) thread.join();
#endif
}

} // namespace

// Triangles or vertices written between looks at the budget.
constexpr std::size_t k_items_per_step = 32768;

Result<void> write_stl(const std::filesystem::path& path, const Mesh& mesh) {
    Budget unlimited;
    return run(write_stl(path, mesh, unlimited), unlimited);
}

Result<void> write_ply(const std::filesystem::path& path, const Mesh& mesh) {
    Budget unlimited;
    return run(write_ply(path, mesh, unlimited), unlimited);
}

Task<Result<void>> write_stl(std::filesystem::path path, const Mesh& mesh, Budget& budget) {
    if (mesh.triangles.size() > std::numeric_limits<std::uint32_t>::max())
        co_return mj::unexpected(Error{"too many triangles for STL"});
    std::ofstream out(path, std::ios::binary);
    if (!out) co_return write_failed(path);
    std::vector<char> buffer;
    // The header must not start with "solid", or readers may take the file for ASCII STL.
    char header[80] = {};
    std::snprintf(header, sizeof header, "mjmesh binary STL, millimetres");
    buffer.insert(buffer.end(), header, header + sizeof header);
    put(buffer, static_cast<std::uint32_t>(mesh.triangles.size()));
    for (std::size_t i = 0; i < mesh.triangles.size(); ++i) {
        if (i % k_items_per_step == 0 && i > 0) {
            budget.progress(static_cast<double>(i) / static_cast<double>(mesh.triangles.size()));
            co_await budget;
        }
        const auto& t = mesh.triangles[i];
        const auto& a = mesh.vertices[t[0]];
        const auto& b = mesh.vertices[t[1]];
        const auto& c = mesh.vertices[t[2]];
        put(buffer, facet_normal(a, b, c));
        put(buffer, a);
        put(buffer, b);
        put(buffer, c);
        put(buffer, std::uint16_t{0});
        if (!flush(out, buffer, false)) co_return write_failed(path);
    }
    if (!flush(out, buffer, true)) co_return write_failed(path);
    co_return Result<void>{};
}

Task<Result<void>> write_ply(std::filesystem::path path, const Mesh& mesh, Budget& budget) {
    std::ofstream out(path, std::ios::binary);
    if (!out) co_return write_failed(path);
    const bool colors = !mesh.colors.empty() && mesh.colors.size() == mesh.vertices.size();
    std::string header = mj::format("ply\nformat binary_little_endian 1.0\ncomment mjmesh, "
                                    "millimetres\nelement vertex {}\nproperty float x\n"
                                    "property float y\nproperty float z\n",
                                    mesh.vertices.size());
    if (colors) header += "property uchar red\nproperty uchar green\nproperty uchar blue\n";
    header += mj::format("element face {}\nproperty list uchar uint vertex_indices\n"
                         "end_header\n",
                         mesh.triangles.size());
    std::vector<char> buffer(header.begin(), header.end());
    const double items = static_cast<double>(mesh.vertices.size() + mesh.triangles.size());
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        if (i % k_items_per_step == 0 && i > 0) {
            budget.progress(static_cast<double>(i) / items);
            co_await budget;
        }
        put(buffer, mesh.vertices[i]);
        if (colors) put(buffer, mesh.colors[i]);
        if (!flush(out, buffer, false)) co_return write_failed(path);
    }
    for (std::size_t i = 0; i < mesh.triangles.size(); ++i) {
        if (i % k_items_per_step == 0 && i > 0) {
            budget.progress(static_cast<double>(mesh.vertices.size() + i) / items);
            co_await budget;
        }
        put(buffer, std::uint8_t{3});
        put(buffer, mesh.triangles[i]);
        if (!flush(out, buffer, false)) co_return write_failed(path);
    }
    if (!flush(out, buffer, true)) co_return write_failed(path);
    co_return Result<void>{};
}

Result<void> write_mesh(const std::filesystem::path& path, const Mesh& mesh) {
    const std::string extension = path.extension().string();
    if (extension == ".stl" || extension == ".STL") return write_stl(path, mesh);
    if (extension == ".ply" || extension == ".PLY") return write_ply(path, mesh);
    return mj::unexpected(
        Error{mj::format("{}: unknown mesh format (use .stl or .ply)", path.string())});
}

Result<Mesh> read_stl(const std::filesystem::path& path) {
    auto data = read_file(path);
    if (!data) return mj::unexpected(data.error());
    const auto bad = [&] {
        return mj::unexpected(Error{mj::format("{}: not a binary STL file", path.string())});
    };
    if (data->size() < 84) return bad();
    const std::uint32_t count = get<std::uint32_t>(data->data() + 80);
    if (data->size() != 84 + 50 * std::size_t{count}) return bad();
    Mesh mesh;
    mesh.vertices.reserve(3 * std::size_t{count});
    mesh.triangles.reserve(count);
    for (std::uint32_t t = 0; t < count; ++t) {
        const char* facet = data->data() + 84 + 50 * std::size_t{t};
        for (int v = 0; v < 3; ++v)
            mesh.vertices.push_back(get<std::array<float, 3>>(facet + 12 + 12 * v));
        mesh.triangles.push_back({3 * t, 3 * t + 1, 3 * t + 2});
    }
    return mesh;
}

Result<Mesh> read_ply(const std::filesystem::path& path) {
    auto data = read_file(path);
    if (!data) return mj::unexpected(data.error());
    const auto bad = [&](std::string_view why) {
        return mj::unexpected(Error{mj::format("{}: {}", path.string(), why)});
    };
    const std::size_t end = data->find("end_header\n");
    if (!data->starts_with("ply\n") || end == std::string::npos) return bad("not a PLY file");
    std::istringstream header(data->substr(0, end));
    std::size_t vertices = 0, faces = 0;
    int vertex_properties = 0;
    bool in_vertex = false, binary = false;
    for (std::string line; std::getline(header, line);) {
        std::istringstream words(line);
        std::string word, type, name;
        words >> word;
        if (word == "format") {
            words >> type;
            binary = type == "binary_little_endian";
        } else if (word == "element") {
            words >> name;
            in_vertex = name == "vertex";
            (in_vertex ? vertices : faces) = 0;
            words >> (in_vertex ? vertices : faces);
        } else if (word == "property" && in_vertex) {
            ++vertex_properties;
        }
    }
    if (!binary || (vertex_properties != 3 && vertex_properties != 6))
        return bad("only mjmesh's own PLY layout is supported");
    const bool colors = vertex_properties == 6;
    const std::size_t vertex_size = colors ? 15 : 12;
    const char* p = data->data() + end + 11;
    if (data->size() != end + 11 + vertices * vertex_size + faces * 13) return bad("truncated");
    Mesh mesh;
    for (std::size_t i = 0; i < vertices; ++i, p += vertex_size) {
        mesh.vertices.push_back(get<std::array<float, 3>>(p));
        if (colors) mesh.colors.push_back(get<std::array<std::uint8_t, 3>>(p + 12));
    }
    for (std::size_t i = 0; i < faces; ++i, p += 13) {
        if (*p != 3) return bad("only triangles are supported");
        mesh.triangles.push_back(get<std::array<std::uint32_t, 3>>(p + 1));
    }
    return mesh;
}

MeshReport check_mesh(const Mesh& mesh) {
    MeshReport report;
    const std::size_t nv = mesh.vertices.size(), nt = mesh.triangles.size();
    report.triangles = nt;

    // Triangles around each vertex (compressed rows).
    std::vector<std::uint32_t> start(nv + 1, 0);
    for (const auto& t : mesh.triangles)
        for (const std::uint32_t v : t) ++start[v + 1];
    std::partial_sum(start.begin(), start.end(), start.begin());
    std::vector<std::uint32_t> around(start.back());
    {
        std::vector<std::uint32_t> fill(start.begin(), start.end() - 1);
        for (std::size_t t = 0; t < nt; ++t)
            for (const std::uint32_t v : mesh.triangles[t])
                around[fill[v]++] = static_cast<std::uint32_t>(t);
    }

    // Around vertex v, triangle (v, a, b) contributes the link edge a -> b. All edges at v are
    // fine exactly when every neighbour appears once as the start and once as the end of a
    // link edge; the vertex is a manifold point when the link edges then form one cycle.
    struct Counts {
        std::size_t vertices = 0, edges = 0, boundary = 0, nonmanifold = 0, misoriented = 0,
                    bad_vertices = 0;
    };
    const unsigned threads = thread_count();
    std::vector<Counts> counts(threads);
    parallel_chunks(nv, threads, [&](std::size_t begin, std::size_t end, unsigned thread) {
        Counts& c = counts[thread];
        std::vector<std::pair<std::uint32_t, std::uint32_t>> link;
        std::vector<std::pair<std::uint32_t, int>> ends; // (neighbour, 0 start / 1 end)
        for (std::size_t v = begin; v < end; ++v) {
            link.clear();
            for (std::uint32_t i = start[v]; i < start[v + 1]; ++i) {
                const auto& t = mesh.triangles[around[i]];
                if (t[0] == t[1] || t[1] == t[2] || t[0] == t[2]) continue;
                const int at = t[0] == v ? 0 : t[1] == v ? 1 : 2;
                link.emplace_back(t[(at + 1) % 3], t[(at + 2) % 3]);
            }
            if (start[v] == start[v + 1]) continue;
            ++c.vertices;
            ends.clear();
            for (const auto& [a, b] : link) {
                ends.emplace_back(a, 0);
                ends.emplace_back(b, 1);
            }
            std::ranges::sort(ends);
            bool fine = true;
            for (std::size_t i = 0; i < ends.size();) {
                std::size_t j = i;
                int starts = 0, finishes = 0;
                for (; j < ends.size() && ends[j].first == ends[i].first; ++j)
                    (ends[j].second == 0 ? starts : finishes) += 1;
                if (ends[i].first > v) {
                    ++c.edges;
                    const int uses = starts + finishes;
                    if (uses == 1)
                        ++c.boundary;
                    else if (uses > 2)
                        ++c.nonmanifold;
                    else if (starts != 1)
                        ++c.misoriented;
                }
                fine &= starts == 1 && finishes == 1;
                i = j;
            }
            if (fine && !link.empty()) {
                std::ranges::sort(link);
                std::size_t steps = 1;
                for (std::uint32_t at = link[0].second; at != link[0].first && steps <= link.size();
                     ++steps)
                    at = std::ranges::lower_bound(link, std::pair{at, std::uint32_t{0}})->second;
                fine = steps == link.size();
            }
            if (!fine) ++c.bad_vertices;
        }
    });
    for (const Counts& c : counts) {
        report.vertices += c.vertices;
        report.edges += c.edges;
        report.boundary_edges += c.boundary;
        report.nonmanifold_edges += c.nonmanifold;
        report.misoriented_edges += c.misoriented;
        report.nonmanifold_vertices += c.bad_vertices;
    }
    report.euler = static_cast<std::int64_t>(report.vertices) -
                   static_cast<std::int64_t>(report.edges) + static_cast<std::int64_t>(nt);

    // Components: union-find over vertices.
    std::vector<std::uint32_t> parent(nv);
    std::iota(parent.begin(), parent.end(), 0u);
    const auto root = [&](std::uint32_t x) {
        while (parent[x] != x) x = parent[x] = parent[parent[x]];
        return x;
    };
    for (const auto& t : mesh.triangles)
        for (int i = 1; i < 3; ++i) {
            const std::uint32_t a = root(t[0]), b = root(t[i]);
            if (a != b) parent[std::max(a, b)] = std::min(a, b);
        }
    for (std::size_t v = 0; v < nv; ++v)
        report.components += start[v] != start[v + 1] && root(static_cast<std::uint32_t>(v)) == v;

    // Bounding box, then volume and area relative to its centre (less cancellation).
    report.min = {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(),
                  std::numeric_limits<double>::infinity()};
    report.max = {-report.min[0], -report.min[1], -report.min[2]};
    for (std::size_t v = 0; v < nv; ++v) {
        if (start[v] == start[v + 1]) continue;
        for (int d = 0; d < 3; ++d) {
            report.min[d] = std::min(report.min[d], double(mesh.vertices[v][d]));
            report.max[d] = std::max(report.max[d], double(mesh.vertices[v][d]));
        }
    }
    if (report.vertices == 0) report.min = report.max = {};
    const Vec3 c = {0.5 * (report.min[0] + report.max[0]), 0.5 * (report.min[1] + report.max[1]),
                    0.5 * (report.min[2] + report.max[2])};
    for (const auto& t : mesh.triangles) {
        Vec3 p[3];
        for (int i = 0; i < 3; ++i)
            for (int d = 0; d < 3; ++d) p[i][d] = mesh.vertices[t[i]][d] - c[d];
        const Vec3 n = {p[1][1] * p[2][2] - p[1][2] * p[2][1],
                        p[1][2] * p[2][0] - p[1][0] * p[2][2],
                        p[1][0] * p[2][1] - p[1][1] * p[2][0]};
        report.volume += (p[0][0] * n[0] + p[0][1] * n[1] + p[0][2] * n[2]) / 6.0;
        const Vec3 u = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]};
        const Vec3 w = {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
        const Vec3 m = {u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2],
                        u[0] * w[1] - u[1] * w[0]};
        const double twice_area = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
        report.area += 0.5 * twice_area;
        report.degenerate_triangles +=
            t[0] == t[1] || t[1] == t[2] || t[0] == t[2] || !(twice_area > 0.0);
    }
    return report;
}

} // namespace mj
