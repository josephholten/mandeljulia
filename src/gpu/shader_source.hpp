#pragma once

// GLSL assembly: version header per target, defines, and `#include "file"` resolved relative
// to the shader root. Each file gets a source-string number via `#line <n> <file>`, so driver
// errors can be mapped back to file:line.

#include "core/state.hpp"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace mj {

enum class GlslTarget {
    gl460, // desktop OpenGL 4.6 core
    gl410, // OpenGL 4.1 core: macOS
    es300, // OpenGL ES 3.0 / WebGL2
};

// Where shader files are read from: a directory (editable, hot-reloaded) or the copies
// compiled into the executable.
class ShaderFiles {
public:
    static ShaderFiles directory(std::filesystem::path root) {
        return ShaderFiles(std::move(root));
    }
    static ShaderFiles embedded() { return ShaderFiles({}); }
    // The usual choice: `requested` if given; else the source tree this binary was built from,
    // if it still exists (development builds, MJ_SOURCE_SHADERS); else the built-in copies.
    static ShaderFiles find(const std::filesystem::path& requested);

    Result<std::string> read(const std::filesystem::path& file) const;
    // The file on disk, for the file watcher; nothing when embedded.
    std::optional<std::filesystem::path> disk_path(const std::filesystem::path& file) const;
    // For the overlay: the directory, or "built in".
    std::string description() const;

private:
    explicit ShaderFiles(std::filesystem::path root) : root_(std::move(root)) {}
    std::filesystem::path root_; // empty: embedded
};

struct ShaderSource {
    std::string text;
    std::vector<std::filesystem::path> files; // index = GLSL source-string number
};

Result<ShaderSource> assemble_shader(const ShaderFiles& files, const std::filesystem::path& file,
                                     GlslTarget target, std::span<const std::string> defines = {});

// Replace "<n>:<line>" / "<n>(<line>)" source-string references in a driver log by file names.
std::string map_log_to_files(const std::string& log, const ShaderSource& source);

// Every shader program the renderer uses; shared with the shader validation test.
struct ProgramSpec {
    const char* name;
    const char* vertex;
    const char* fragment;
    const char* define = nullptr; // a variant of `fragment`: "NAME value", or none
};

// The renderer draws ViewState::slice_dim 2 with the first, or the third when deep (see
// core/perturbation.hpp), and 3 with the second, or a variant for Jan's materials and floor
// (optics), his lens, ghost colouring, the extra lighting, or a combination (built on first
// use).
inline constexpr ProgramSpec k_programs[] = {
    {"slice2d", "fullscreen.vert", "slice2d.frag"},
    {"raymarch3d", "fullscreen.vert", "raymarch3d.frag"},
    {"slice2d_perturb", "fullscreen.vert", "slice2d_perturb.frag"},
    {"present", "fullscreen.vert", "present.frag"}, // Renderer::present
    // Variants of raymarch3d, index 3 + (optics 1 | lens 2 | ghost 4):
    {"raymarch3d_optics", "fullscreen.vert", "raymarch3d.frag", "MJ_OPTICS 1"},
    {"raymarch3d_lens", "fullscreen.vert", "raymarch3d.frag", "MJ_LENS 1"},
    {"raymarch3d_optics_lens", "fullscreen.vert", "raymarch3d.frag",
     "MJ_OPTICS 1\n#define MJ_LENS 1"},
    {"raymarch3d_ghost", "fullscreen.vert", "raymarch3d.frag", "MJ_GHOST 1"},
    {"raymarch3d_optics_ghost", "fullscreen.vert", "raymarch3d.frag",
     "MJ_OPTICS 1\n#define MJ_GHOST 1"},
    {"raymarch3d_lens_ghost", "fullscreen.vert", "raymarch3d.frag",
     "MJ_LENS 1\n#define MJ_GHOST 1"},
    {"raymarch3d_optics_lens_ghost", "fullscreen.vert", "raymarch3d.frag",
     "MJ_OPTICS 1\n#define MJ_LENS 1\n#define MJ_GHOST 1"},
    // ... and | lighting 8 (lighting.glsl: ambient occlusion, soft shadows, global illumination):
    {"raymarch3d_lighting", "fullscreen.vert", "raymarch3d.frag", "MJ_LIGHTING 1"},
    {"raymarch3d_optics_lighting", "fullscreen.vert", "raymarch3d.frag",
     "MJ_OPTICS 1\n#define MJ_LIGHTING 1"},
    {"raymarch3d_lens_lighting", "fullscreen.vert", "raymarch3d.frag",
     "MJ_LENS 1\n#define MJ_LIGHTING 1"},
    {"raymarch3d_optics_lens_lighting", "fullscreen.vert", "raymarch3d.frag",
     "MJ_OPTICS 1\n#define MJ_LENS 1\n#define MJ_LIGHTING 1"},
    {"raymarch3d_ghost_lighting", "fullscreen.vert", "raymarch3d.frag",
     "MJ_GHOST 1\n#define MJ_LIGHTING 1"},
    {"raymarch3d_optics_ghost_lighting", "fullscreen.vert", "raymarch3d.frag",
     "MJ_OPTICS 1\n#define MJ_GHOST 1\n#define MJ_LIGHTING 1"},
    {"raymarch3d_lens_ghost_lighting", "fullscreen.vert", "raymarch3d.frag",
     "MJ_LENS 1\n#define MJ_GHOST 1\n#define MJ_LIGHTING 1"},
    {"raymarch3d_optics_lens_ghost_lighting", "fullscreen.vert", "raymarch3d.frag",
     "MJ_OPTICS 1\n#define MJ_LENS 1\n#define MJ_GHOST 1\n#define MJ_LIGHTING 1"},
};

// Programs of the command-line tools, which build their own; validated like k_programs.
inline constexpr ProgramSpec k_tool_programs[] = {
    {"voxel_field", "fullscreen.vert", "voxel_field.frag"}, // mjmesh
};

} // namespace mj
