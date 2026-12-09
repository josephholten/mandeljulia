// mj: interactive viewer. SDL3 callback main loop (also the shape the browser needs).
//
//   mj [state.json] [--shaders DIR]
//
// The state file is watched and hot-reloaded; overlay edits stay in memory until Ctrl+S.

#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>

#include <cmath>
#include <format>
#include <memory>
#include <numbers>
#include <optional>
#include <string_view>

#include "app/file_watch.hpp"
#include "app/overlay.hpp"
#include "gpu/gl.hpp"
#include "gpu/renderer.hpp"

namespace {

using namespace mj;

constexpr double k_rotation_step = 5.0 * std::numbers::pi / 180.0;
constexpr double k_zoom_per_wheel_step = 0.85;

struct App {
    SDL_Window* window = nullptr;
    SDL_GLContext gl = nullptr;
    std::unique_ptr<Renderer> renderer;
    FileWatch watch;

    std::filesystem::path state_path;
    ViewState state;      // what is drawn
    ViewState file_state; // what the file on disk says (or defaults without a file)
    std::string state_error;
    bool conflict = false;

    bool overlay_visible = true;
    Uint64 last_frame_ns = 0;
    double frame_ms = 0.0;
};

double now_seconds() { return static_cast<double>(SDL_GetTicksNS()) * 1e-9; }

void watch_files(App& app) {
    std::vector<std::filesystem::path> paths;
    if (!app.state_path.empty()) paths.push_back(app.state_path);
    for (const auto& file : app.renderer->shader_files())
        paths.push_back(app.renderer->shader_root() / file);
    app.watch.watch(std::move(paths));
}

void load_state(App& app) {
    if (app.state_path.empty() || !std::filesystem::exists(app.state_path)) return;
    auto loaded = load_state_file(app.state_path);
    if (!loaded) {
        app.state_error = loaded.error().message; // keep drawing the last good state
        return;
    }
    app.state = app.file_state = *loaded;
    app.state_error.clear();
    app.conflict = false;
}

void save_state(App& app) {
    if (app.state_path.empty()) {
        app.state_error = "no state file given on the command line";
        return;
    }
    if (auto saved = save_state_file(app.state_path, app.state); !saved) {
        app.state_error = saved.error().message;
        return;
    }
    app.file_state = app.state;
    app.state_error.clear();
    app.conflict = false;
}

// Slice coordinates (u, v) of a window position: u right, v up, v in [-1, 1].
std::pair<double, double> slice_coordinates(SDL_Window* window, float x, float y) {
    int w = 1, h = 1;
    SDL_GetWindowSize(window, &w, &h);
    return {(2.0 * x - w) / h, (h - 2.0 * y) / h};
}

Vec4 world_point(const Frame& frame, double u, double v) {
    return frame.origin + (frame.scale * u) * frame.axes[0] + (frame.scale * v) * frame.axes[1];
}

void handle_key(App& app, const SDL_KeyboardEvent& key) {
    const bool ctrl = key.mod & SDL_KMOD_CTRL;
    const bool shift = key.mod & SDL_KMOD_SHIFT;
    Frame& frame = app.state.frame;
    switch (key.key) {
    case SDLK_TAB: app.overlay_visible = !app.overlay_visible; break;
    case SDLK_S:
        if (ctrl) save_state(app);
        break;
    case SDLK_R:
        if (ctrl) load_state(app);
        break;
    case SDLK_HOME: frame = Frame{}; break;
    default:
        // 1..6: rotate the frame in its local planes 01 02 03 12 13 23.
        if (key.key >= SDLK_1 && key.key <= SDLK_6) {
            static constexpr int planes[6][2] = {{0, 1}, {0, 2}, {0, 3}, {1, 2}, {1, 3}, {2, 3}};
            const auto* plane = planes[key.key - SDLK_1];
            frame.axes = rotate_local(frame.axes, plane[0], plane[1],
                                      shift ? -k_rotation_step : k_rotation_step);
        }
    }
}

} // namespace

SDL_AppResult SDL_AppInit(void** appstate, int argc, char** argv) {
    auto app = std::make_unique<App>();
    std::filesystem::path shader_root = MJ_SHADER_DIR;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--shaders" && i + 1 < argc) shader_root = argv[++i];
        else if (!arg.starts_with("--")) app->state_path = arg;
        else {
            SDL_Log("usage: mj [state.json] [--shaders DIR]");
            return SDL_APP_FAILURE;
        }
    }

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 6);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    app->window = SDL_CreateWindow("mj", 1280, 800,
                                   SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
                                       SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!app->window) {
        SDL_Log("SDL_CreateWindow: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }
    app->gl = SDL_GL_CreateContext(app->window);
    if (!app->gl || !gladLoadGL(reinterpret_cast<GLADloadfunc>(SDL_GL_GetProcAddress))) {
        SDL_Log("OpenGL 4.6 core context: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }
    SDL_GL_SetSwapInterval(1);
    SDL_Log("GL %s, %s", reinterpret_cast<const char*>(glGetString(GL_VERSION)),
            reinterpret_cast<const char*>(glGetString(GL_RENDERER)));

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr; // no hidden state next to the binary
    ImGui::StyleColorsDark();
    ImGui_ImplSDL3_InitForOpenGL(app->window, app->gl);
    ImGui_ImplOpenGL3_Init("#version 460 core");

    app->renderer = std::make_unique<Renderer>(shader_root, GlslTarget::gl460);
    load_state(*app);
    watch_files(*app);
    app->last_frame_ns = SDL_GetTicksNS();

    *appstate = app.release();
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event) {
    App& app = *static_cast<App*>(appstate);
    ImGui_ImplSDL3_ProcessEvent(event);
    const ImGuiIO& io = ImGui::GetIO();
    Frame& frame = app.state.frame;

    switch (event->type) {
    case SDL_EVENT_QUIT: return SDL_APP_SUCCESS;
    case SDL_EVENT_KEY_DOWN:
        if (!io.WantCaptureKeyboard) handle_key(app, event->key);
        break;
    case SDL_EVENT_MOUSE_MOTION:
        if (!io.WantCaptureMouse && (event->motion.state & SDL_BUTTON_LMASK)) {
            int w = 1, h = 1;
            SDL_GetWindowSize(app.window, &w, &h);
            const double world_per_point = 2.0 * frame.scale / h;
            frame.origin = frame.origin + (-event->motion.xrel * world_per_point) * frame.axes[0] +
                           (event->motion.yrel * world_per_point) * frame.axes[1];
        }
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (!io.WantCaptureMouse) {
            // Zoom about the point under the cursor.
            const auto [u, v] = slice_coordinates(app.window, event->wheel.mouse_x,
                                                  event->wheel.mouse_y);
            const Vec4 anchor = world_point(frame, u, v);
            frame.scale *= std::pow(k_zoom_per_wheel_step, static_cast<double>(event->wheel.y));
            frame.origin = anchor + (-frame.scale * u) * frame.axes[0] +
                           (-frame.scale * v) * frame.axes[1];
        }
        break;
    default: break;
    }
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void* appstate) {
    App& app = *static_cast<App*>(appstate);

    const Uint64 now_ns = SDL_GetTicksNS();
    app.frame_ms = 0.9 * app.frame_ms + 0.1 * static_cast<double>(now_ns - app.last_frame_ns) * 1e-6;
    app.last_frame_ns = now_ns;

    for (const auto& changed : app.watch.poll(now_seconds())) {
        if (changed == app.state_path) {
            if (app.state == app.file_state) load_state(app);
            else app.conflict = true;
        } else {
            app.renderer->reload_shaders();
            watch_files(app); // includes may have changed
        }
    }
    app.renderer->poll();

    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(app.window, &width, &height);
    app.renderer->draw(app.state, width, height);

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    if (app.overlay_visible) {
        OverlayInfo info;
        info.state_path = app.state_path.string();
        info.dirty = app.state != app.file_state;
        info.conflict = app.conflict;
        info.state_error = app.state_error;
        info.shader_error = app.renderer->error();
        info.shaders_building = app.renderer->building();
        info.shader_build_seconds = app.renderer->last_build_seconds();
        float x = 0, y = 0;
        SDL_GetMouseState(&x, &y);
        const auto [u, v] = slice_coordinates(app.window, x, y);
        info.cursor = world_point(app.state.frame, u, v);
        info.cursor_valid = !ImGui::GetIO().WantCaptureMouse;
        info.frame_ms = app.frame_ms;
        draw_overlay(app.state, info);
    }
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    SDL_GL_SwapWindow(app.window);
    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void* appstate, SDL_AppResult) {
    std::unique_ptr<App> app(static_cast<App*>(appstate));
    if (!app) return;
    if (app->gl) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        app->renderer.reset(); // GL objects die while the context is alive
        SDL_GL_DestroyContext(app->gl);
    }
    if (app->window) SDL_DestroyWindow(app->window);
}
