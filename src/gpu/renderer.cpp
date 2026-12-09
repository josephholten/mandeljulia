#include "gpu/renderer.hpp"

#include <algorithm>
#include <chrono>
#include <thread>

namespace mj {

Renderer::Renderer(ShaderFiles shader_files, GlslTarget target, RenderOutput output)
    : shader_source_(std::move(shader_files)), target_(target), output_(output) {
    enable_parallel_shader_compile();
    glGenVertexArrays(1, &empty_vao_); // core profile: drawing needs a bound VAO
    reload_shaders();
}

Renderer::~Renderer() {
    if (empty_vao_) glDeleteVertexArrays(1, &empty_vao_);
}

void Renderer::reload_shaders() {
    std::vector<std::string> defines;
    if (output_ == RenderOutput::values) defines.push_back("MJ_OUTPUT_VALUES 1");
    auto vertex = assemble_shader(shader_source_, "fullscreen.vert", target_);
    auto fragment = assemble_shader(shader_source_, "slice2d.frag", target_, defines);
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

std::string Renderer::wait_for_shaders() {
    while (building()) {
        poll();
        if (building()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return error();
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
