#pragma once

// A GL program that compiles in the background (KHR/ARB_parallel_shader_compile where
// available) and keeps the last good build. A failed rebuild leaves the old program in use.

#include "gpu/gl.hpp"
#include "gpu/shader_source.hpp"

#include <string>

namespace mj {

// Turns on background compiles where the driver or browser has them (Renderer does this).
void enable_parallel_shader_compile();
// Whether builds run in the background; else Program::poll blocks until a build is done.
bool parallel_shader_compile();

class Program {
public:
    Program() = default;
    Program(const Program&) = delete;
    Program& operator=(const Program&) = delete;
    ~Program();

    // Start a build. A build still in flight is abandoned.
    void build(ShaderSource vertex, ShaderSource fragment);

    // Finish a build if the driver is done. Returns true when `id()` changed.
    bool poll();

    GLuint id() const { return current_; }
    bool building() const { return pending_ != 0; }
    const std::string& error() const { return error_; } // of the latest finished build
    double last_build_seconds() const { return last_build_seconds_; }

private:
    void discard_pending();

    GLuint current_ = 0;
    GLuint pending_ = 0;
    GLuint pending_shaders_[2] = {0, 0};
    ShaderSource pending_sources_[2];
    double pending_started_ = 0.0;
    double last_build_seconds_ = 0.0;
    std::string error_;
};

} // namespace mj
