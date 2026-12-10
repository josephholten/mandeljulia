#pragma once

// The viewer's mesh export: the 3D slice as a closed, printable STL or PLY, made as mjmesh
// makes it (mesh/slice_mesh.hpp) but with the field computed in the viewer's own GL context
// (WebGL 2 in the browser). Natively the file goes next to the state file; on the web it is
// downloaded.
//
// The pipeline is a coroutine (mesh/resumable.hpp) that the frame loop resumes for a few
// milliseconds per frame, so the view keeps moving and the overlay shows the stage and the
// progress. Cancelling destroys it, which frees its memory at once. A new export while one
// runs cancels the running one and starts afresh: the newest settings win, and nothing stale
// keeps the GPU busy.

#include "gpu/shader_source.hpp"
#include "mesh/slice_mesh.hpp"

#include <filesystem>
#include <memory>
#include <string>

namespace mj {

enum class MeshFormat { stl, ply };

// Voxels along the box side the export allows. The web build cannot catch bad_alloc (no
// exceptions), so it stays at a size measured to fit its 2 GB of memory with room to spare
// (jan_default at 1024^3: 5.7 million triangles, 470 MB of heap, plus the 283 MB file).
#ifdef __EMSCRIPTEN__
constexpr int k_max_mesh_resolution = 1024;
#else
constexpr int k_max_mesh_resolution = 2048;
#endif

struct MeshExportOptions {
    SliceMeshOptions mesh = default_options(); // mjmesh's defaults; resolution lower on the web
    MeshFormat format = MeshFormat::stl;
    // Work per frame: at least this, more while the view itself takes long to draw (a slow
    // GPU), up to half its time, so the export never crawls at a few milliseconds per second.
    // In Chrome on a laptop's integrated GPU 12 ms still keeps 60 frames per second; the web
    // build stays at 8 for phones.
#ifdef __EMSCRIPTEN__
    double slice_ms = 8.0;
#else
    double slice_ms = 12.0;
#endif

    static SliceMeshOptions default_options();
};

class MeshExport {
public:
    MeshExport();
    ~MeshExport();

    // Meshes `state` into `file` (its extension is replaced by the format's), cancelling a
    // running export first.
    void start(const ViewState& state, const MeshExportOptions& options,
               std::filesystem::path file);
    void cancel();
    // Once per frame, with the GL context current: resumes a running export.
    void update(const ShaderFiles& shaders, GlslTarget target);
    // Frees the GL objects; call while the context is still there.
    void shutdown();

    bool busy() const { return job_ != nullptr; }
    bool failed() const { return failed_; }
    double progress() const;        // 0 to 1, while busy
    std::string_view stage() const; // while busy
    // The last result or error.
    const std::string& status() const { return status_; }

private:
    struct Job;
    void finish(Job& job);
    void fail(const std::string& message);

    std::unique_ptr<VoxelField> field_;
    std::unique_ptr<Job> job_;
    std::string status_;
    bool failed_ = false;
};

} // namespace mj
