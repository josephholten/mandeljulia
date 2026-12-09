// mj: interactive viewer. SDL3 callback main loop (also the shape the browser needs).
//
//   mj [state.json | anim.path.json] [--shaders DIR]
//   mj --export-shaders DIR       write the built-in shaders to DIR, for editing with --shaders
//
// Without a state file, ./state.json is used (created by Ctrl+S). The state file is watched
// and hot-reloaded; overlay edits stay in memory until Ctrl+S. A state file can also be
// dropped onto the window, or a PNG saved by F12 or mjrender to restore its view.
// A path file (core/path.hpp) plays; its state file is the one next to it without ".path".
// Errors and warnings go to stderr as well as to the overlay.
//
// The web build (Emscripten, WebGL2) opens ?state=NAME or ?path=NAME from the preloaded
// states/ and paths/, or a state link (#{json}); Ctrl+S makes such a link and downloads the
// state file, F12 downloads the screenshot. The overlay has buttons for both.
//
// Shaders come from, in order: --shaders DIR; the source tree this binary was built from,
// if it still exists (development builds, MJ_SOURCE_SHADERS); the copies built into the
// executable. Only the first two are hot-reloaded.

#define SDL_MAIN_USE_CALLBACKS 1
#include "app/controls.hpp"
#include "app/file_watch.hpp"
#include "app/overlay.hpp"
#include "app/reference_job.hpp"
#include "core/embedded.hpp"
#include "core/image.hpp"
#include "core/path.hpp"
#include "gpu/accumulator.hpp"
#include "gpu/gl.hpp"
#include "gpu/offscreen.hpp"
#include "gpu/renderer.hpp"
#ifdef __EMSCRIPTEN__
#include "app/web.hpp"
#endif

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <memory>
#include <numbers>
#include <optional>
#include <string_view>

namespace {

using namespace mj;

constexpr double k_zoom_per_wheel_step = 0.85;
constexpr int k_screenshot_supersample = 2;
constexpr double k_light_follow_distance = 1.5; // Jan's LIGHT_FOLLOW_DISTANCE
constexpr const char* k_default_state_file = "state.json";
#ifdef __EMSCRIPTEN__
constexpr const char* k_web_start_state = "states/jan_look.json";
#endif

struct App {
    SDL_Window* window = nullptr;
    SDL_GLContext gl = nullptr;
    std::unique_ptr<Renderer> renderer;
    std::unique_ptr<Accumulator> accumulator;
    ReferenceJob reference_job;
    FileWatch watch;
    Controls controls;

    std::filesystem::path state_path;
    ViewState state;      // what is drawn
    ViewState file_state; // what the file on disk says (or defaults without a file)
    std::string state_error;
    bool conflict = false;

    bool overlay_visible = true;
    Uint64 last_frame_ns = 0;
    double frame_ms = 0.0;
    std::string logged_shader_error;
    std::string message; // last screenshot / dropped file

    // An open path: P plays and pauses, R restarts, Esc leaves it. While paused the view can
    // be moved freely; playing overrides it.
    struct Playback {
        Path path;
        std::filesystem::path file;
        double time = 0.0;
        bool running = true;
        ViewState before; // the view to return to on Esc
    };
    std::optional<Playback> playback;
    std::string path_error; // the open path file does not load; the last good one plays
};

double now_seconds() {
    return static_cast<double>(SDL_GetTicksNS()) * 1e-9;
}

// Shown in the overlay's message line and printed to stderr.
void report_error(App& app, std::string text) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", text.c_str());
    app.message = std::move(text);
}

void watch_files(App& app);

bool is_path_file(const std::filesystem::path& file) {
    return file.filename().string().ends_with(".path.json");
}

// <stem>.path.json belongs to <stem>.json, and the other way round.
std::filesystem::path path_file_for(const std::filesystem::path& state_file) {
    std::filesystem::path file = state_file;
    return file.replace_extension(".path.json");
}

std::filesystem::path state_file_for(const std::filesystem::path& path_file) {
    std::filesystem::path file = path_file;
    return file.replace_extension().replace_extension(".json"); // drop .json, then .path
}

// K appends to the open path, or else to the state file's path.
void append_key(App& app) {
    const auto file = app.playback ? app.playback->file : path_file_for(app.state_path);
    auto time = append_keyframe(file, app.state);
    if (!time) return report_error(app, time.error().message);
    app.message = std::format("key at {:g} s in {}", *time, file.string());
    if (app.playback && app.playback->file == file)
        if (auto reloaded = load_path_file(file)) app.playback->path = std::move(*reloaded);
}

void open_path(App& app, const std::filesystem::path& file) {
    auto path = load_path_file(file);
    if (!path) return report_error(app, path.error().message);
    const ViewState before = app.playback ? app.playback->before : app.state;
    const double start = path->start();
    app.playback = App::Playback{std::move(*path), file, start, true, before};
    app.path_error.clear();
    app.message.clear();
    watch_files(app);
}

void close_path(App& app) {
    if (!app.playback) return;
    app.state = app.playback->before;
    app.playback.reset();
    app.path_error.clear();
    app.message.clear();
    watch_files(app);
}

// P: open the state file's path, or pause and resume (at the end: from the start).
void play_pause(App& app) {
    if (!app.playback) return open_path(app, path_file_for(app.state_path));
    auto& p = *app.playback;
    if (!p.running && p.time >= p.path.end()) p.time = p.path.start();
    p.running = !p.running;
}

void step_path(App& app, double seconds) {
    auto& p = *app.playback;
    p.running = false;
    p.time = std::clamp(p.time + seconds, p.path.start(), p.path.end());
    app.state = state_at(p.path, p.time);
}

void advance_playback(App& app, double dt) {
    auto& p = *app.playback;
    if (p.running) {
        p.time = std::min(p.time + dt, p.path.end());
        app.state = state_at(p.path, p.time);
        if (p.time >= p.path.end()) p.running = false; // hold the last view
    }
    app.message = std::format("{} {:.1f} / {:g} s {}   P: {}  R: restart  ,/.: step  Esc: leave",
                              p.file.filename().string(), p.time, p.path.end(),
                              p.running ? "playing" : "paused", p.running ? "pause" : "play");
}

// For people who start mj by double-click: there is no console to read errors from.
SDL_AppResult fail(SDL_Window* window, const std::string& message) {
    SDL_Log("%s", message.c_str());
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "mj", message.c_str(), window);
    return SDL_APP_FAILURE;
}

Result<void> export_shaders(const std::filesystem::path& directory) {
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    for (const EmbeddedFile& file : embedded_shaders()) {
        std::ofstream out(directory / file.name, std::ios::binary);
        out.write(file.data.data(), static_cast<std::streamsize>(file.data.size()));
        if (!out)
            return std::unexpected(
                Error{std::format("{}: cannot write", (directory / file.name).string())});
    }
    return {};
}

void watch_files(App& app) {
    std::vector<std::filesystem::path> paths{app.state_path};
    if (app.playback) paths.push_back(app.playback->file);
    for (const auto& file : app.renderer->shader_files())
        if (auto path = app.renderer->shader_source().disk_path(file)) paths.push_back(*path);
    app.watch.watch(std::move(paths));
}

void load_state(App& app) {
    if (!std::filesystem::exists(app.state_path)) return;
    auto loaded = load_state_file(app.state_path);
    if (!loaded) {
        app.state_error = loaded.error().message; // keep drawing the last good state
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", app.state_error.c_str());
        return;
    }
    app.state = app.file_state = *loaded;
    app.state_error.clear();
    app.conflict = false;
}

void save_state(App& app) {
    if (auto saved = save_state_file(app.state_path, app.state); !saved) {
        app.state_error = saved.error().message;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", app.state_error.c_str());
        return;
    }
    app.file_state = app.state;
    app.state_error.clear();
    app.conflict = false;
#ifdef __EMSCRIPTEN__
    web::set_link(to_json(app.state), to_json(ViewState{}));
    web::download(app.state_path, "application/json");
    app.message = "link copied, state downloaded";
#endif
}

// Slice coordinates (u, v) of a window position: u right, v up, v in [-1, 1].
std::pair<double, double> slice_coordinates(SDL_Window* window, float x, float y) {
    int w = 1, h = 1;
    SDL_GetWindowSize(window, &w, &h);
    return {(2.0 * x - w) / h, (h - 2.0 * y) / h};
}

Vec4 world_point(const Frame& frame, double u, double v) {
    return to_vec4(frame.origin) + (frame.scale * u) * frame.axes[0] +
           (frame.scale * v) * frame.axes[1];
}

// Next to the state file: <stem>-<local date>-<time>.png, carrying the state.
void screenshot(App& app) {
    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(app.window, &width, &height);
    auto image = render_image(*app.renderer, app.state, width, height, k_screenshot_supersample);
    SDL_Time now = 0;
    SDL_DateTime t{};
    SDL_GetCurrentTime(&now);
    SDL_TimeToDateTime(now, &t, true);
    std::filesystem::path path = app.state_path;
    path.replace_filename(std::format("{}-{:04}{:02}{:02}-{:02}{:02}{:02}.png",
                                      app.state_path.stem().string(), t.year, t.month, t.day,
                                      t.hour, t.minute, t.second));
    auto written = image ? write_png(path, *image, to_json(app.state))
                         : Result<void>(std::unexpected(image.error()));
    if (!written)
        return report_error(app, std::format("screenshot failed: {}", written.error().message));
    app.message = std::format("saved {}", path.string());
    SDL_Log("%s", app.message.c_str());
#ifdef __EMSCRIPTEN__
    web::download(path, "image/png");
#endif
}

// A state file becomes the watched file, a path file plays. A PNG from F12 or mjrender only
// restores its view; the watched file stays (Ctrl+S writes the view into it).
void open_dropped(App& app, const std::filesystem::path& path) {
    if (is_path_file(path)) return open_path(app, path);
    if (path.extension() == ".png") {
        auto json = read_png_state(path);
        ViewState state;
        auto applied = json ? apply_json(state, *json) : std::unexpected(json.error());
        if (!applied) return report_error(app, applied.error().message);
        app.state = state;
        app.message = std::format("view from {}", path.filename().string());
        return;
    }
    close_path(app);
    app.state_path = path;
    app.state_error.clear();
    app.message.clear();
    load_state(app);
    watch_files(app);
}

void handle_key(App& app, const SDL_KeyboardEvent& key) {
    const bool ctrl = key.mod & SDL_KMOD_CTRL;
    if (key.key == SDLK_P) return play_pause(app);
    if (app.playback) {
        const double step = key.mod & SDL_KMOD_SHIFT ? 1.0 / app.playback->path.fps : 1.0;
        switch (key.key) {
        case SDLK_R:
            if (ctrl) break; // reload the state file, below
            app.playback->time = app.playback->path.start();
            app.playback->running = true;
            return;
        case SDLK_ESCAPE:
            return close_path(app);
        case SDLK_COMMA:
            return step_path(app, -step);
        case SDLK_PERIOD:
            return step_path(app, step);
        default:
            if (app.playback->running && key.key != SDLK_K && key.key != SDLK_F12 &&
                key.key != SDLK_F11 && key.key != SDLK_TAB && key.key != SDLK_RETURN)
                return; // the path drives the view
        }
    }
    if (handle_navigation_key(app.state, app.file_state.frame, app.controls, key.key, key.mod,
                              SDL_GetKeyboardState(nullptr)))
        return;
    switch (key.key) {
    case SDLK_TAB:
    case SDLK_RETURN:
        app.overlay_visible = !app.overlay_visible;
        break;
    case SDLK_F12:
        screenshot(app);
        break;
    case SDLK_F11:
        SDL_SetWindowFullscreen(app.window,
                                !(SDL_GetWindowFlags(app.window) & SDL_WINDOW_FULLSCREEN));
        break;
    case SDLK_S:
        if (ctrl) save_state(app);
        break;
    case SDLK_R:
        if (ctrl) load_state(app);
        break;
    case SDLK_K:
        append_key(app);
        break;
    default:
        break;
    }
}

// macOS stops at OpenGL 4.1; everything else gets 4.6. The browser gives WebGL2 (ES 3.0).
bool create_gl_context(App& app, GlslTarget& target) {
#ifdef __EMSCRIPTEN__
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    app.gl = SDL_GL_CreateContext(app.window);
    target = GlslTarget::es300;
    return app.gl != nullptr;
#endif
    struct Version {
        int major, minor;
        GlslTarget target;
    };
    for (const Version version :
         {Version{4, 6, GlslTarget::gl460}, Version{4, 1, GlslTarget::gl410}}) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, version.major);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, version.minor);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
        app.gl = SDL_GL_CreateContext(app.window);
        if (app.gl) {
            target = version.target;
            return true;
        }
    }
    return false;
}

} // namespace

SDL_AppResult SDL_AppInit(void** appstate, int argc, char** argv) {
    auto app = std::make_unique<App>();
    std::filesystem::path shader_dir;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--shaders" && i + 1 < argc) {
            shader_dir = argv[++i];
        } else if (arg == "--export-shaders" && i + 1 < argc) {
            if (auto exported = export_shaders(argv[++i]); !exported)
                return fail(nullptr, exported.error().message);
            return SDL_APP_SUCCESS;
        } else if (!arg.starts_with("--")) {
            app->state_path = arg;
        } else {
            return fail(nullptr, "usage: mj [state.json | anim.path.json] [--shaders DIR]\n"
                                 "       mj --export-shaders DIR");
        }
    }
#ifdef __EMSCRIPTEN__
    const std::string link = web::state_from_link();
    if (const std::string path = web::query_parameter("path"); !path.empty())
        app->state_path = std::format("paths/{}.path.json", path);
    else if (const std::string state = web::query_parameter("state"); !state.empty())
        app->state_path = std::format("states/{}.json", state);
    else
        app->state_path = link.empty() ? k_web_start_state : k_default_state_file;
#endif
    if (app->state_path.empty()) app->state_path = k_default_state_file;
    std::filesystem::path open_path_file;
    if (is_path_file(app->state_path)) {
        open_path_file = app->state_path;
        app->state_path = state_file_for(open_path_file);
    }

    if (!SDL_Init(SDL_INIT_VIDEO))
        return fail(nullptr, std::format("SDL_Init: {}", SDL_GetError()));
    SDL_WindowFlags window_flags =
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#ifdef __EMSCRIPTEN__
    window_flags |= SDL_WINDOW_FILL_DOCUMENT; // the canvas follows the browser window
#endif
    app->window = SDL_CreateWindow("mj", 1280, 800, window_flags);
    if (!app->window) return fail(nullptr, std::format("SDL_CreateWindow: {}", SDL_GetError()));
    GlslTarget target = GlslTarget::gl460;
#ifdef __EMSCRIPTEN__
    if (!create_gl_context(*app, target))
        return fail(app->window,
                    std::format("This browser does not provide WebGL 2 ({}).", SDL_GetError()));
#else
    if (!create_gl_context(*app, target) ||
        !gladLoadGL(reinterpret_cast<GLADloadfunc>(SDL_GL_GetProcAddress)))
        return fail(app->window,
                    std::format("This computer's graphics driver does not provide OpenGL 4.1 or "
                                "newer ({}). Updating the graphics driver usually helps.",
                                SDL_GetError()));
#endif
    SDL_GL_SetSwapInterval(1);
    SDL_Log("GL %s, %s", reinterpret_cast<const char*>(glGetString(GL_VERSION)),
            reinterpret_cast<const char*>(glGetString(GL_RENDERER)));

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr; // no hidden state next to the binary
    ImGui::StyleColorsDark();
    ImGui_ImplSDL3_InitForOpenGL(app->window, app->gl);
    ImGui_ImplOpenGL3_Init(target == GlslTarget::es300   ? "#version 300 es"
                           : target == GlslTarget::gl410 ? "#version 410 core"
                                                         : "#version 460 core");

    app->renderer = std::make_unique<Renderer>(ShaderFiles::find(shader_dir), target);
    app->accumulator = std::make_unique<Accumulator>();
    SDL_Log("shaders: %s", app->renderer->shader_source().description().c_str());
    load_state(*app);
#ifdef __EMSCRIPTEN__
    if (!link.empty()) {
        ViewState linked;
        if (auto applied = apply_json(linked, link); applied)
            app->state = linked; // unsaved: the link is the source, Ctrl+S makes a new one
        else
            report_error(*app, "state link: " + applied.error().message);
    }
#endif
    watch_files(*app);
    if (!open_path_file.empty()) open_path(*app, open_path_file);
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
    case SDL_EVENT_QUIT:
        return SDL_APP_SUCCESS;
    case SDL_EVENT_KEY_DOWN:
        if (!io.WantCaptureKeyboard) handle_key(app, event->key);
        break;
    case SDL_EVENT_DROP_FILE:
        open_dropped(app, event->drop.data);
        break;
    case SDL_EVENT_MOUSE_MOTION:
        if (!io.WantCaptureMouse &&
            (event->motion.state & (SDL_BUTTON_LMASK | SDL_BUTTON_MMASK | SDL_BUTTON_RMASK))) {
            int w = 1, h = 1;
            SDL_GetWindowSize(app.window, &w, &h);
            const bool shift = SDL_GetModState() & SDL_KMOD_SHIFT;
            if (app.state.slice_dim == 3 && event->motion.state == SDL_BUTTON_LMASK && !shift) {
                // Half a turn per window height.
                const double radians_per_point = std::numbers::pi / h;
                orbit(frame, event->motion.xrel * radians_per_point,
                      event->motion.yrel * radians_per_point);
                break;
            }
            // Pan: the view height at the focus point is 2 scale in 3D as in 2D, so the
            // focus plane follows the mouse.
            const double world_per_point = 2.0 * frame.scale / h;
            frame.move((-event->motion.xrel * world_per_point) * frame.axes[0] +
                       (event->motion.yrel * world_per_point) * frame.axes[1]);
        }
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (!io.WantCaptureMouse) {
            const double factor =
                std::pow(k_zoom_per_wheel_step, static_cast<double>(event->wheel.y));
            if (app.state.slice_dim == 3) { // dolly towards the focus point
                frame.scale *= factor;
                break;
            }
            // Zoom about the point under the cursor: it stays at (u, v) on screen.
            const auto [u, v] =
                slice_coordinates(app.window, event->wheel.mouse_x, event->wheel.mouse_y);
            frame.zoom(factor, u, v);
        }
        break;
    default:
        break;
    }
    return SDL_APP_CONTINUE;
}

// Deep 2D views: hands finished reference orbits to the renderer and asks for a new one when
// the current one no longer fits the view exactly.
void update_reference(App& app) {
    if (auto finished = app.reference_job.take()) app.renderer->set_reference(std::move(finished));
    if (!use_perturbation(app.state)) return;
    const auto& reference = app.renderer->reference();
    if (!reference || reference_fit(*reference, app.state) != ReferenceFit::exact)
        app.reference_job.request(app.state);
}

// The two fixed precision lines of the overlay.
void precision_status(const App& app, OverlayInfo& info) {
    const auto& reference = app.renderer->reference();
    if (app.renderer->last_draw_mode() == DrawMode::float32) {
        info.precision = "precision: float";
        info.precision_detail =
            app.state.slice_dim == 2 && app.state.precision == Precision::automatic
                ? std::format("perturbation below scale {:g}", k_perturbation_scale)
                : " ";
    } else if (app.renderer->last_draw_mode() == DrawMode::perturbation && reference) {
        const double seconds = reference->seconds;
        info.precision =
            std::format("precision: perturbation, ref {} it, {}",
                        std::max(reference->primary_length, reference->critical_length) - 1,
                        seconds < 1.0 ? std::format("{:.2g} ms", 1000.0 * seconds)
                                      : std::format("{:.1f} s", seconds));
        info.precision_detail = reference->arithmetic;
    } else {
        info.precision = "precision: perturbation, waiting for reference";
        info.precision_detail = " ";
    }
    if (app.reference_job.running())
        info.precision_detail =
            std::format("computing reference ... {:.1f} s", app.reference_job.running_seconds());
    if (too_deep_for_build(app.state)) {
        info.precision_detail = "too deep for this build (no MPFR): blocky";
        info.precision_warning = true;
    }
}

SDL_AppResult SDL_AppIterate(void* appstate) {
    App& app = *static_cast<App*>(appstate);

    const Uint64 now_ns = SDL_GetTicksNS();
    const double dt = static_cast<double>(now_ns - app.last_frame_ns) * 1e-9;
    app.frame_ms = 0.9 * app.frame_ms + 0.1 * 1000.0 * dt;
    app.last_frame_ns = now_ns;

    if (app.playback) advance_playback(app, std::min(dt, 0.1));
    if ((!app.playback || !app.playback->running) && !ImGui::GetIO().WantCaptureKeyboard) {
        const bool* keys = SDL_GetKeyboardState(nullptr);
        apply_held_keys(app.state, app.controls, keys, std::min(dt, 0.1));
        // Jan's light grab: while L is held, the light rides in front of the eye; it stays
        // where it is on release.
        if (app.state.slice_dim == 3 && keys[SDL_SCANCODE_L])
            app.state.light.position = camera_ray(app.state, 1, 1, 0, 0).origin +
                                       k_light_follow_distance * app.state.frame.axes[2];
    }

    for (const auto& changed : app.watch.poll(now_seconds())) {
        if (changed == app.state_path) {
            if (app.state == app.file_state) {
                load_state(app);
            } else if (!app.conflict) {
                app.conflict = true;
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                            "%s changed on disk while edited here: Ctrl+S keeps these edits, "
                            "Ctrl+R takes the file",
                            app.state_path.string().c_str());
            }
        } else if (app.playback && changed == app.playback->file) {
            auto reloaded = load_path_file(changed); // keeps the time; a broken file keeps the last
            if (!reloaded) {
                app.path_error = reloaded.error().message;
                SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", app.path_error.c_str());
            } else {
                app.path_error.clear();
                app.playback->path = std::move(*reloaded);
                app.playback->time = std::clamp(app.playback->time, app.playback->path.start(),
                                                app.playback->path.end());
                app.state = state_at(app.playback->path, app.playback->time);
            }
        } else {
            app.renderer->reload_shaders();
            watch_files(app); // includes may have changed
        }
    }
    app.renderer->poll();
    if (std::string error = app.renderer->error(); error != app.logged_shader_error) {
        if (!error.empty()) SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", error.c_str());
        app.logged_shader_error = std::move(error);
    }

    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(app.window, &width, &height);
    update_reference(app);
    app.accumulator->draw(*app.renderer, app.state, width, height);

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    if (app.overlay_visible) {
        OverlayInfo info;
        info.state_path = app.state_path.string();
        info.dirty = app.state != app.file_state;
        info.conflict = app.conflict;
        info.state_error = app.state_error.empty() || app.path_error.empty()
                               ? app.state_error + app.path_error
                               : app.state_error + "\n" + app.path_error;
        info.message = app.message;
        info.shader_error = app.renderer->error();
        info.shaders_building = app.renderer->building();
        info.shader_build_seconds = app.renderer->last_build_seconds();
        info.shader_source = app.renderer->shader_source().description();
        float x = 0, y = 0;
        SDL_GetMouseState(&x, &y);
        const auto [u, v] = slice_coordinates(app.window, x, y);
        info.cursor = world_point(app.state.frame, u, v);
        // In 3D the point under the cursor is wherever its ray hits; not shown (yet).
        info.cursor_valid = app.state.slice_dim == 2 && !ImGui::GetIO().WantCaptureMouse;
        info.frame_ms = app.frame_ms;
        info.samples = app.accumulator->samples();
        info.move_speed = app.controls.move_speed;
        precision_status(app, info);
#ifdef __EMSCRIPTEN__
        OverlayAction action = OverlayAction::none;
        draw_overlay(app.state, info, &action);
        if (action == OverlayAction::save) save_state(app);
        if (action == OverlayAction::screenshot) screenshot(app);
#else
        draw_overlay(app.state, info);
#endif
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
        app->accumulator.reset(); // GL objects die while the context is alive
        app->renderer.reset();
        SDL_GL_DestroyContext(app->gl);
    }
    if (app->window) SDL_DestroyWindow(app->window);
}
