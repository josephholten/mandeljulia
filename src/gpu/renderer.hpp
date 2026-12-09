#pragma once

// Draws a ViewState into the current framebuffer. Owns the shader programs; shader files are
// re-read and rebuilt on request (hot reload) while the previous build keeps drawing.

#include "core/state.hpp"
#include "gpu/program.hpp"

#include <filesystem>
#include <iterator>
#include <string>
#include <vector>

namespace mj {

enum class RenderOutput {
    color,  // display / PNG colours
    values, // RGBA32F, for testing against the CPU. 2D: (smooth escape count or -1, steps,
            // 0, 1); 3D: (t or -1, diffuse, shadow visibility, march steps)
};

class Renderer {
public:
    Renderer(ShaderFiles shader_files, GlslTarget target,
             RenderOutput output = RenderOutput::color);
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    ~Renderer();

    // Re-read shader files and start background builds. Errors reading files are reported
    // through error(); the running programs stay in use.
    void reload_shaders();
    void poll();
    // Block until no build is in flight (headless rendering). Returns error().
    std::string wait_for_shaders();

    void draw(const ViewState& state, int width, int height);

    // Files the current programs were built from (for the file watcher).
    const std::vector<std::filesystem::path>& shader_files() const { return shader_files_; }
    const ShaderFiles& shader_source() const { return shader_source_; }
    std::string error() const;
    bool building() const;
    double last_build_seconds() const;

    // Uniform names, one table for all programs; a program lacking one gets location -1,
    // which glUniform* ignores.
    enum Uniform {
        u_origin,
        u_eye,
        u_axes,
        u_scale,
        u_resolution,
        u_max_iterations,
        u_bailout2,
        u_palette,
        u_tan_half_fov,
        u_max_distance,
        u_bound_radius,
        u_max_steps,
        u_step,
        u_shading_iterations,
        u_shadow_steps,
        u_shadow_bias,
        u_detail_scale,
        u_surface_glow,
        u_flags,
        u_light,
        u_light_radius,
        uniform_count
    };

private:
    static constexpr int k_program_count = std::size(k_programs);

    ShaderFiles shader_source_;
    GlslTarget target_;
    RenderOutput output_;
    Program programs_[k_program_count];
    GLint locations_[k_program_count][uniform_count];
    GLuint empty_vao_ = 0;
    std::vector<std::filesystem::path> shader_files_;
    std::string assemble_error_;
};

} // namespace mj
