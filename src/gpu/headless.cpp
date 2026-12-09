#include "gpu/headless.hpp"

#include "gpu/gl.hpp"

#include <format>

#if defined(__linux__)
#include <glad/egl.h>
#else
#include <SDL3/SDL.h>
#endif

namespace mj {
namespace {

struct GlVersion {
    int major, minor;
    GlslTarget target;
};
constexpr GlVersion k_versions[] = {{4, 6, GlslTarget::gl460}, {4, 1, GlslTarget::gl410}};

} // namespace

#if defined(__linux__)

struct HeadlessContext::Platform {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;

    ~Platform() {
        if (display == EGL_NO_DISPLAY) return;
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
        eglTerminate(display);
        gladLoaderUnloadEGL();
    }
};

namespace {

EGLDisplay initialize(EGLDisplay display) {
    if (display == EGL_NO_DISPLAY) return EGL_NO_DISPLAY;
    EGLint major = 0, minor = 0;
    return eglInitialize(display, &major, &minor) ? display : EGL_NO_DISPLAY;
}

// Mesa: surfaceless platform. NVIDIA: the first device. Last resort: the default display.
EGLDisplay open_display() {
    if (GLAD_EGL_MESA_platform_surfaceless && GLAD_EGL_EXT_platform_base)
        if (EGLDisplay display = initialize(eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA,
                                                                     EGL_DEFAULT_DISPLAY, nullptr)))
            return display;
    if (GLAD_EGL_EXT_device_enumeration && GLAD_EGL_EXT_platform_device) {
        EGLDeviceEXT devices[8];
        EGLint count = 0;
        eglQueryDevicesEXT(8, devices, &count);
        for (EGLint i = 0; i < count; ++i)
            if (EGLDisplay display = initialize(
                    eglGetPlatformDisplayEXT(EGL_PLATFORM_DEVICE_EXT, devices[i], nullptr)))
                return display;
    }
    return initialize(eglGetDisplay(EGL_DEFAULT_DISPLAY));
}

} // namespace

Result<std::unique_ptr<HeadlessContext>> HeadlessContext::create() {
    std::unique_ptr<HeadlessContext> result(new HeadlessContext);
    if (!gladLoaderLoadEGL(EGL_NO_DISPLAY)) return std::unexpected(Error{"cannot load libEGL"});
    auto platform = std::make_unique<Platform>();
    platform->display = open_display();
    if (platform->display == EGL_NO_DISPLAY) {
        gladLoaderUnloadEGL();
        return std::unexpected(Error{"no usable EGL display"});
    }
    Platform& p = *platform;
    result->platform_ = std::move(platform);
    gladLoaderLoadEGL(p.display); // display extensions
    if (!GLAD_EGL_KHR_surfaceless_context)
        return std::unexpected(Error{"EGL_KHR_surfaceless_context missing"});
    if (!eglBindAPI(EGL_OPENGL_API)) return std::unexpected(Error{"EGL has no desktop OpenGL"});

    const EGLint config_attributes[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_SURFACE_TYPE, 0,
                                        EGL_NONE};
    EGLConfig config = nullptr;
    EGLint count = 0;
    if (!eglChooseConfig(p.display, config_attributes, &config, 1, &count) || count == 0)
        config = nullptr; // EGL_KHR_no_config_context, which Mesa has

    for (const GlVersion& version : k_versions) {
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION,
                                     version.major,
                                     EGL_CONTEXT_MINOR_VERSION,
                                     version.minor,
                                     EGL_CONTEXT_OPENGL_PROFILE_MASK,
                                     EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
                                     EGL_NONE};
        p.context = eglCreateContext(p.display, config, EGL_NO_CONTEXT, attributes);
        if (p.context != EGL_NO_CONTEXT) {
            result->target_ = version.target;
            break;
        }
    }
    if (p.context == EGL_NO_CONTEXT)
        return std::unexpected(Error{"EGL: no OpenGL 4.1+ core context"});
    if (!eglMakeCurrent(p.display, EGL_NO_SURFACE, EGL_NO_SURFACE, p.context))
        return std::unexpected(Error{"eglMakeCurrent failed"});
    if (!gladLoadGL(reinterpret_cast<GLADloadfunc>(eglGetProcAddress)))
        return std::unexpected(Error{"cannot load OpenGL functions"});
    return result;
}

#else

struct HeadlessContext::Platform {
    SDL_Window* window = nullptr;
    SDL_GLContext context = nullptr;

    ~Platform() {
        if (context) SDL_GL_DestroyContext(context);
        if (window) SDL_DestroyWindow(window);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
};

Result<std::unique_ptr<HeadlessContext>> HeadlessContext::create() {
    std::unique_ptr<HeadlessContext> result(new HeadlessContext);
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
        return std::unexpected(Error{std::format("SDL_Init: {}", SDL_GetError())});
    result->platform_ = std::make_unique<Platform>();
    Platform& p = *result->platform_;
    p.window = SDL_CreateWindow("mjrender", 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!p.window)
        return std::unexpected(Error{std::format("SDL_CreateWindow: {}", SDL_GetError())});
    for (const GlVersion& version : k_versions) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, version.major);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, version.minor);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
        p.context = SDL_GL_CreateContext(p.window);
        if (p.context) {
            result->target_ = version.target;
            break;
        }
    }
    if (!p.context) return std::unexpected(Error{"no OpenGL 4.1+ core context"});
    if (!gladLoadGL(reinterpret_cast<GLADloadfunc>(SDL_GL_GetProcAddress)))
        return std::unexpected(Error{"cannot load OpenGL functions"});
    return result;
}

#endif

HeadlessContext::~HeadlessContext() = default;

std::string HeadlessContext::description() const {
    return std::format("GL {}, {}", reinterpret_cast<const char*>(glGetString(GL_VERSION)),
                       reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
}

} // namespace mj
