#pragma once

// The viewer's mesh export: the 3D slice as a closed, printable STL or PLY, made as mjmesh
// makes it (mesh/slice_mesh.hpp) but with the field computed in the viewer's own GL context
// (WebGL 2 in the browser). Natively the file goes next to the state file; on the web it is
// downloaded. The pipeline blocks the frame loop, so an export starts one frame after it is
// asked for, and that frame says "meshing".

#include "gpu/shader_source.hpp"
#include "mesh/slice_mesh.hpp"

#include <filesystem>
#include <memory>
#include <optional>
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

    static SliceMeshOptions default_options();
};

class MeshExport {
public:
    MeshExport();
    ~MeshExport();

    // Meshes `state` into `file` (its extension is replaced by the format's).
    void start(const ViewState& state, const MeshExportOptions& options,
               std::filesystem::path file);
    // Once per frame, with the GL context current: runs a started export on the frame after
    // the one that showed it starting.
    void update(const ShaderFiles& shaders, GlslTarget target);

    bool busy() const { return job_.has_value(); }
    bool failed() const { return failed_; }
    // One line: "meshing ..." while busy, else the last result or error.
    const std::string& status() const { return status_; }

private:
    struct Job {
        ViewState state;
        MeshExportOptions options;
        std::filesystem::path file;
        int frames = 0; // updates since start
    };
    void run(const Job& job, const ShaderFiles& shaders, GlslTarget target);

    std::unique_ptr<VoxelField> field_;
    std::optional<Job> job_;
    std::string status_;
    bool failed_ = false;
};

} // namespace mj
