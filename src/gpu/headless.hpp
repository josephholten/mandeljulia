#pragma once

// A GL context without a window, for mjrender and the render tests.
//   Linux: EGL, surfaceless (Mesa) or a device (NVIDIA); needs no display server.
//   Elsewhere: a hidden SDL window.
// Tries OpenGL 4.6 core, then 4.1 core (macOS; Mesa's llvmpipe offers 4.5).

#include "core/state.hpp"
#include "gpu/shader_source.hpp"

#include <memory>
#include <string>

namespace mj {

class HeadlessContext {
public:
    // Creates the context, makes it current and loads GL.
    static Result<std::unique_ptr<HeadlessContext>> create();
    ~HeadlessContext();
    HeadlessContext(const HeadlessContext&) = delete;
    HeadlessContext& operator=(const HeadlessContext&) = delete;

    GlslTarget target() const { return target_; }
    std::string description() const; // GL version and renderer

    struct Platform; // EGL or SDL objects

private:
    HeadlessContext() = default;
    std::unique_ptr<Platform> platform_;
    GlslTarget target_ = GlslTarget::gl460;
};

} // namespace mj
