#pragma once

// Draws a ViewState into the current framebuffer. Owns the shader programs; shader files are
// re-read and rebuilt on request (hot reload) while the previous build keeps drawing.

#include "core/state.hpp"
#include "gpu/program.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace mj {

class Renderer {
public:
    explicit Renderer(std::filesystem::path shader_root, GlslTarget target);
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    ~Renderer();

    // Re-read shader files and start background builds. Errors reading files are reported
    // through error(); the running programs stay in use.
    void reload_shaders();
    void poll();

    void draw(const ViewState& state, int width, int height);

    // Files the current programs were built from (for the file watcher).
    const std::vector<std::filesystem::path>& shader_files() const { return shader_files_; }
    const std::filesystem::path& shader_root() const { return shader_root_; }
    std::string error() const;
    bool building() const { return slice2d_.building(); }
    double last_build_seconds() const { return slice2d_.last_build_seconds(); }

private:
    struct Slice2dUniforms {
        GLint origin = -1, axes = -1, scale = -1, resolution = -1;
        GLint max_iterations = -1, bailout2 = -1, palette = -1;
    };

    std::filesystem::path shader_root_;
    GlslTarget target_;
    Program slice2d_;
    Slice2dUniforms slice2d_uniforms_;
    GLuint empty_vao_ = 0;
    std::vector<std::filesystem::path> shader_files_;
    std::string assemble_error_;
};

} // namespace mj
