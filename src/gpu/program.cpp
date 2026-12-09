#include "gpu/program.hpp"

#include <chrono>
#include <format>

namespace mj {
namespace {

constexpr GLenum k_completion_status = 0x91B1; // GL_COMPLETION_STATUS_KHR == _ARB

bool parallel_compile_available() {
#ifdef __EMSCRIPTEN__
    return false; // TODO(web): KHR_parallel_shader_compile via emscripten_webgl_enable_extension
#else
    return GLAD_GL_KHR_parallel_shader_compile || GLAD_GL_ARB_parallel_shader_compile;
#endif
}

double now_seconds() {
    using clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}

std::string shader_log(GLuint shader) {
    GLint length = 0;
    glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
    std::string log(static_cast<size_t>(length > 0 ? length : 0), '\0');
    if (length > 0) glGetShaderInfoLog(shader, length, nullptr, log.data());
    while (!log.empty() && (log.back() == '\0' || log.back() == '\n')) log.pop_back();
    return log;
}

std::string program_log(GLuint program) {
    GLint length = 0;
    glGetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
    std::string log(static_cast<size_t>(length > 0 ? length : 0), '\0');
    if (length > 0) glGetProgramInfoLog(program, length, nullptr, log.data());
    while (!log.empty() && (log.back() == '\0' || log.back() == '\n')) log.pop_back();
    return log;
}

} // namespace

void enable_parallel_shader_compile() {
#ifndef __EMSCRIPTEN__
    // 0xFFFFFFFF lets the driver choose the number of compiler threads.
    if (GLAD_GL_KHR_parallel_shader_compile) glMaxShaderCompilerThreadsKHR(0xFFFFFFFFu);
    else if (GLAD_GL_ARB_parallel_shader_compile) glMaxShaderCompilerThreadsARB(0xFFFFFFFFu);
#endif
}

Program::~Program() {
    discard_pending();
    if (current_) glDeleteProgram(current_);
}

void Program::discard_pending() {
    for (GLuint& shader : pending_shaders_) {
        if (shader) glDeleteShader(shader);
        shader = 0;
    }
    if (pending_) glDeleteProgram(pending_);
    pending_ = 0;
}

void Program::build(ShaderSource vertex, ShaderSource fragment) {
    discard_pending();
    pending_started_ = now_seconds();
    pending_sources_[0] = std::move(vertex);
    pending_sources_[1] = std::move(fragment);
    const GLenum stages[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    pending_ = glCreateProgram();
    for (int i = 0; i < 2; ++i) {
        pending_shaders_[i] = glCreateShader(stages[i]);
        const char* text = pending_sources_[i].text.c_str();
        glShaderSource(pending_shaders_[i], 1, &text, nullptr);
        glCompileShader(pending_shaders_[i]);
        glAttachShader(pending_, pending_shaders_[i]);
    }
    // With parallel compile this returns immediately; otherwise it blocks here.
    glLinkProgram(pending_);
}

bool Program::poll() {
    if (!pending_) return false;
    if (parallel_compile_available()) {
        GLint done = GL_FALSE;
        glGetProgramiv(pending_, k_completion_status, &done);
        if (!done) return false;
    }
    last_build_seconds_ = now_seconds() - pending_started_;

    GLint linked = GL_FALSE;
    glGetProgramiv(pending_, GL_LINK_STATUS, &linked);
    if (!linked) {
        error_.clear();
        const char* stage_names[2] = {"vertex", "fragment"};
        for (int i = 0; i < 2; ++i) {
            GLint compiled = GL_FALSE;
            glGetShaderiv(pending_shaders_[i], GL_COMPILE_STATUS, &compiled);
            if (!compiled)
                error_ += std::format("{} shader:\n{}\n", stage_names[i],
                                      map_log_to_files(shader_log(pending_shaders_[i]),
                                                       pending_sources_[i]));
        }
        if (error_.empty()) error_ = std::format("link:\n{}\n", program_log(pending_));
        discard_pending();
        return false;
    }

    for (GLuint& shader : pending_shaders_) {
        glDetachShader(pending_, shader);
        glDeleteShader(shader);
        shader = 0;
    }
    if (current_) glDeleteProgram(current_);
    current_ = pending_;
    pending_ = 0;
    error_.clear();
    return true;
}

} // namespace mj
