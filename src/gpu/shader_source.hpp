#pragma once

// GLSL assembly: version header per target, defines, and `#include "file"` resolved relative
// to the shader root. Each file gets a source-string number via `#line <n> <file>`, so driver
// errors can be mapped back to file:line.

#include "core/state.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace mj {

enum class GlslTarget {
    gl460, // desktop OpenGL 4.6 core
    gl410, // OpenGL 4.1 core: macOS
    es300, // OpenGL ES 3.0 / WebGL2
};

struct ShaderSource {
    std::string text;
    std::vector<std::filesystem::path> files; // index = GLSL source-string number
};

Result<ShaderSource> assemble_shader(const std::filesystem::path& root,
                                     const std::filesystem::path& file, GlslTarget target,
                                     std::span<const std::string> defines = {});

// Replace "<n>:<line>" / "<n>(<line>)" source-string references in a driver log by file names.
std::string map_log_to_files(const std::string& log, const ShaderSource& source);

// Every shader program the renderer uses; shared with the shader validation test.
struct ProgramSpec {
    const char* name;
    const char* vertex;
    const char* fragment;
};

inline constexpr ProgramSpec k_programs[] = {
    {"slice2d", "fullscreen.vert", "slice2d.frag"},
};

} // namespace mj
