#include "gpu/renderer.hpp"

#include <algorithm>

namespace mj {

Renderer::Renderer(std::filesystem::path shader_root, GlslTarget target)
    : shader_root_(std::move(shader_root)), target_(target) {
    enable_parallel_shader_compile();
    glGenVertexArrays(1, &empty_vao_); // core profile: drawing needs a bound VAO
    reload_shaders();
}

Renderer::~Renderer() {
    if (empty_vao_) glDeleteVertexArrays(1, &empty_vao_);
}

void Renderer::reload_shaders() {
    auto vertex = assemble_shader(shader_root_, "fullscreen.vert", target_);
    auto fragment = assemble_shader(shader_root_, "slice2d.frag", target_);
    if (!vertex || !fragment) {
        assemble_error_ = !vertex ? vertex.error().message : fragment.error().message;
        return;
    }
    assemble_error_.clear();
    shader_files_.clear();
    for (const ShaderSource* source : {&*vertex, &*fragment})
        for (const auto& file : source->files)
            if (std::ranges::find(shader_files_, file) == shader_files_.end())
                shader_files_.push_back(file);
    slice2d_.build(std::move(*vertex), std::move(*fragment));
}

void Renderer::poll() {
    if (!slice2d_.poll()) return;
    const GLuint program = slice2d_.id();
    Slice2dUniforms& u = slice2d_uniforms_;
    u.origin = glGetUniformLocation(program, "u_origin");
    u.axes = glGetUniformLocation(program, "u_axes");
    u.scale = glGetUniformLocation(program, "u_scale");
    u.resolution = glGetUniformLocation(program, "u_resolution");
    u.max_iterations = glGetUniformLocation(program, "u_max_iterations");
    u.bailout2 = glGetUniformLocation(program, "u_bailout2");
    u.palette = glGetUniformLocation(program, "u_palette");
}

std::string Renderer::error() const {
    return assemble_error_.empty() ? slice2d_.error() : assemble_error_;
}

void Renderer::draw(const ViewState& state, int width, int height) {
    glViewport(0, 0, width, height);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!slice2d_.id()) return;

    const Frame& f = state.frame;
    float axes[16];
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row)
            axes[4 * col + row] = static_cast<float>(f.axes[col][row]);

    const Slice2dUniforms& u = slice2d_uniforms_;
    glUseProgram(slice2d_.id());
    // TODO(deep zoom): fp32 absolute coordinates; switch to origin-relative deltas.
    glUniform4f(u.origin, static_cast<float>(f.origin[0]), static_cast<float>(f.origin[1]),
                static_cast<float>(f.origin[2]), static_cast<float>(f.origin[3]));
    glUniformMatrix4fv(u.axes, 1, GL_FALSE, axes);
    glUniform1f(u.scale, static_cast<float>(f.scale));
    glUniform2f(u.resolution, static_cast<float>(width), static_cast<float>(height));
    glUniform1i(u.max_iterations, state.max_iterations);
    glUniform1f(u.bailout2, static_cast<float>(state.bailout * state.bailout));
    glUniform2f(u.palette, static_cast<float>(state.palette.frequency),
                static_cast<float>(state.palette.phase));
    glBindVertexArray(empty_vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

} // namespace mj
