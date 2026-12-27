// mj: interactive viewer. SDL3 callback main loop (also the shape the browser needs).
//
//   mj [state.json | anim.path.json | view.png | example] [--shaders DIR] [--settings FILE]
//   mj --export-shaders DIR       write the built-in shaders to DIR, for editing with --shaders
//
// Keys and mouse buttons are bindings of the actions of core/actions.hpp, read with the other
// user settings from settings.json (core/settings.hpp says where it is; --settings FILE or
// $MJ_SETTINGS name one, the web build keeps it in localStorage) and changed in the overlay.
// app/controls.hpp has the rules they follow. The console's commands (app/console.hpp) steer
// too, the mouse wheel changes a value one of them named (core/dial.hpp), and Ctrl+Z takes back
// what any of these did to the view (core/undo.hpp).
//
// Without a state file, ./state.json is used (created by Ctrl+S). The state file is watched
// and hot-reloaded; overlay edits stay in memory until Ctrl+S. A state file can also be
// opened with Ctrl+O or dropped onto the window, and so can a PNG saved by F12 or mjrender,
// which restores its view (as the first argument too). So does a built-in example state,
// chosen from the overlay's menu or named as the argument ("deep_spiral", "tour/seahorse").
// A state file without a frame, opened or dropped, is a look (core/looks.hpp): it applies
// onto the view shown. Built-in looks and saved views come from the overlay
// (app/views_overlay.hpp).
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
//
// With MJ_HOT_RELOAD (development) this is the module mj_app instead of an executable: it has no
// main, and mj_hot_reload_module, at the end, hands SDL's callbacks to the host, which reloads
// the module whenever the build replaces it (app/hot_reload.hpp).

#ifndef MJ_HOT_RELOAD
#define SDL_MAIN_USE_CALLBACKS 1
#endif
#include "app/console.hpp"
#include "app/controls.hpp"
#include "app/file_watch.hpp"
#include "app/image_export.hpp"
#include "app/mesh_export.hpp"
#include "app/overlay.hpp"
#include "app/reference_job.hpp"
#include "app/user_settings.hpp"
#ifdef MJ_VIDEO_EXPORT
#include "app/video_export.hpp"
#endif
#include "core/commands.hpp"
#include "core/compat.hpp"
#include "core/dial.hpp"
#include "core/embedded.hpp"
#include "core/formulas.hpp"
#include "core/image.hpp"
#include "core/iterations.hpp"
#include "core/looks.hpp"
#include "core/navigation.hpp"
#include "core/path.hpp"
#include "core/undo.hpp"
#include "core/view_store.hpp"
#include "gpu/accumulator.hpp"
#include "gpu/gl.hpp"
#include "gpu/offscreen.hpp"
#include "gpu/renderer.hpp"
#ifdef __EMSCRIPTEN__
#include "app/web.hpp"
#endif
#ifdef MJ_HOT_RELOAD
#include "app/hot_reload.hpp"
#endif

#include <SDL3/SDL.h>
#ifndef MJ_HOT_RELOAD
#include <SDL3/SDL_main.h>
#endif
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>
#ifdef MJ_HOT_RELOAD
#include <yyjson.h>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <memory>
#include <numbers>
#include <optional>
#include <string_view>
#ifdef MJ_HOT_RELOAD
#include <cstdlib>
#include <stdexcept>
#endif
#include <utility>
#include <vector>

namespace {

using namespace mj;

constexpr double k_zoom_per_wheel_step = 0.85;
constexpr int k_screenshot_supersample = 2;
constexpr double k_light_follow_distance = 1.5; // Jan's LIGHT_FOLLOW_DISTANCE
constexpr float k_tap_travel = 8.0f;            // points a click or tap may move and still pick
constexpr double k_double_tap_seconds = 0.35;
constexpr float k_double_tap_distance = 30.0f; // points
constexpr double k_fine = 0.1;                 // Ctrl with a drag, flying or the wheel
constexpr double k_speed_readout = 1.5;        // seconds
constexpr double k_save_speeds_after = 0.5;    // seconds after a dial last changed one
// Flying turns this many radians per point of mouse motion, times the sensitivity (Jan's
// MOUSE_SENSITIVITY), and a wheel step bound to it turns this far into the fourth dimension
// (Jan's SCROLL_ROTATION_SPEED).
constexpr double k_fly_per_point = 0.003;
constexpr double k_wheel_rotation = 0.04;
#ifdef __EMSCRIPTEN__
// The browser grants pointer lock asynchronously, after a key press or click; without it after
// this many seconds, flying gives up.
constexpr double k_pointer_lock_wait = 2.0;
#endif
// Adaptive resolution (update_resolution): the frame time aimed at, both while the view moves
// and for each slice of a sample at rest; the share of the time the view has rested that one
// sample may take; and the lowest fraction of the window's pixels per axis.
constexpr double k_frame_seconds = 1.0 / 30.0;
constexpr double k_rest_share = 0.5;
constexpr double k_min_resolution = 0.2;
// Frame times are kept for this many bands of rows of the image: in 3D the rows of the
// background take far less than those of the set, so a slice is sized by the rows it covers.
constexpr int k_profile_bands = 32;
// 3D views skip bisection (Renderer::DrawOptions::preview) until the view has stayed the
// same for this many frames, so that a drag slower than the frame rate does not alternate.
constexpr int k_preview_frames = 3;
constexpr const char* k_default_state_file = "state.json";
#ifdef __EMSCRIPTEN__
constexpr const char* k_web_start_state = "states/jan_distance.json";
#endif

struct App {
    SDL_Window* window = nullptr;
    SDL_GLContext gl = nullptr;
    std::unique_ptr<Renderer> renderer;
    std::unique_ptr<Accumulator> accumulator;
    ReferenceJob reference_job;
    MeshExport mesh_export;
    ImageExport image_export;
#ifdef MJ_VIDEO_EXPORT
    VideoExport video_export;
    // The path file the video export renders when no path is open: as last read.
    struct ExportPath {
        std::filesystem::path file;
        std::filesystem::file_time_type time{};
        std::optional<Path> path;
        std::string error;
    } export_path;
#endif
    GlslTarget target = GlslTarget::gl460;
    FileWatch watch;
    Controls controls;
    UserSettings settings;          // and the key and mouse bindings built from them
    double speed_shown_until = 0.0; // now_seconds(): the readout after + and -
    double save_speeds_at = 0.0;    // 0: nothing to save

    // Flying (controls.fly; the action mouse_look): the pointer is captured (relative mouse mode;
    // on the web pointer lock) and turns the view about the eye. Leaves on Esc, in 2D, and when
    // the browser ends the lock.
    double fly_since = 0.0;   // now_seconds() when it started
    bool fly_locked = false;  // web: the browser granted the lock (losing it ends flying)
    Uint8 light_button = 0;   // the button carrying the light while held (manipulator light)
    bool carry_light = false; // the command "light carry"
    float press_x = 0.0f, press_y = 0.0f; // where the last button went down (roll, zoom to it)

    Dials dials; // a value the wheel changes instead of zooming
    UndoHistory history;
    bool focus_console = false;              // in the next frame
    std::vector<SDL_Scancode> shortcut_keys; // down since a shortcut with Ctrl or Alt

    std::filesystem::path state_path;
    ViewState state;      // what is drawn
    ViewState file_state; // what the file on disk says (or defaults without a file)
    std::string state_error;
    bool conflict = false;

    bool overlay_visible = true;
    bool swallow_text = false; // the text event of the backtick that toggled the overlay
    TouchPad pad;
    // Fingers on the view (not on the overlay or a button), in window points, and how far
    // each has moved: one that barely moved picks a point.
    struct Finger {
        SDL_FingerID id;
        float x, y;
        float travel = 0.0f;
    };
    std::vector<Finger> fingers;
    bool pinched = false;       // since the first finger went down
    float mouse_travel = -1.0f; // since the left button went down on the view; -1: up
    bool double_click = false;  // that was the second press of a double click
    struct Tap {
        double time = -1.0;
        float x = 0.0f, y = 0.0f;
    } tap;                        // the last one, for a double tap
    std::optional<Point4> picked; // the last click or tap on a 2D view, for "Julia at tap"
    // The overlay's "pick point": the next click or tap on the view sets lens.focus_point,
    // and the view does not move until that button is up.
    bool picking_focus = false;
    bool focus_click = false;
    // The autofocus lock last ran on this view, at this size (follow_focus).
    struct Focused {
        ViewState view;
        int width = 0, height = 0;
    } focused;
    Uint64 last_frame_ns = 0;
    double frame_ms = 0.0;
    // Adaptive resolution: the fractal is drawn at `scale` times the window's pixels per axis.
    struct Resolution {
        double scale = k_min_resolution;  // until a frame has been timed
        double moving = k_min_resolution; // what keeps a moving view near k_frame_seconds
        int settle = 0; // frames to wait before the next change shows in the frame time
        // Seconds a sample at full resolution would take if all rows cost what those of each
        // band cost when last timed (bottom up; 0: not yet), and their mean.
        std::array<double, k_profile_bands> profile{};
        double cost = 0.0;
        double slice = 1.0;     // the share of a sample's rows the next frame draws
        double drew = 0.0;      // the share of a sample the last frame drew
        double drew_from = 0.0; // from this share of the rows on
        ViewState drawn;        // what it drew: the view rests while this stays the same
        int still = 0;          // frames since `drawn` last changed
        double changed = 0.0;   // now_seconds() when `drawn` last changed
    } resolution;
    // MJ_FRAME_LOG (web: ?frame_log=1) logs every frame: when it ended, the seconds since the
    // view last changed, the frame time, the resolution and the samples.
    bool frame_log = false;
    std::string logged_shader_error;
    std::string gpu;       // GL_RENDERER, or on the web the name WebGL hides behind it
    std::string message;   // last screenshot / dropped file
    Uint32 open_event = 0; // the native file dialog's choice (or error) comes back as this
    // F12 waits for the worker's reference orbit (web, deep zoom).
    bool screenshot_waiting = false;

    // Adaptive iterations (core/iterations.hpp): a values renderer for the probes, built on
    // first use, the view as last probed (with the count it kept) and when.
    struct Adaptive {
        std::unique_ptr<Renderer> probe;
        ViewState probed;
        double at = -1.0;
    } adaptive;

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

    // Saved views (core/view_store.hpp): natively views/ next to settings.json, on the web
    // localStorage; none without a place for them. The overlay's list is read again after
    // each change. The dialogs for a look from a file and for saving the view to a file
    // answer as these events, like open_event.
    std::unique_ptr<ViewStore> views;
    ViewsInfo views_info;
    Uint32 look_event = 0, save_view_event = 0;
};

#ifdef MJ_HOT_RELOAD
MjHost* hot_host = nullptr; // the host that loaded this module
bool hot_reloading = false; // init after a reload: failures go to the host, not to a dialog
std::string hot_error;      // why init failed
#endif

double now_seconds() {
    return static_cast<double>(SDL_GetTicksNS()) * 1e-9;
}

// Shown in the overlay's message line and printed to stderr.
void report_error(App& app, std::string text) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", text.c_str());
    app.message = std::move(text);
}

void watch_files(App& app);

// --- undo (core/undo.hpp) --------------------------------------------------------------------

// The movement and turning keys held. Not one pressed for a shortcut whose Ctrl was let go first:
// Ctrl+S does not end in a step back.
ActionSet held_keys(const App& app) {
    if (ImGui::GetIO().WantCaptureKeyboard) return {};
    std::array<bool, SDL_SCANCODE_COUNT> keys{};
    std::copy_n(SDL_GetKeyboardState(nullptr), keys.size(), keys.begin());
    for (const SDL_Scancode key : app.shortcut_keys) keys[key] = false;
    return app.settings.bindings.held(keys.data(), SDL_GetModState());
}

// Whether something that steers is held: a drag, a finger, a movement key, a slider.
bool steering_held(const App& app) {
    const ImGuiIO& io = ImGui::GetIO();
    if (!app.fingers.empty() || app.pad.held.any()) return true;
    if (!io.WantCaptureMouse && SDL_GetMouseState(nullptr, nullptr) != 0) return true;
    if (ImGui::IsAnyItemActive() && !io.WantTextInput) return true;
    return held_keys(app).any();
}

// The user's changes so far; a path that plays or is stepped through is none of theirs.
void observe(App& app) {
    app.history.observe(app.state, now_seconds(), steering_held(app));
}

// Before and after a change that is a step of its own (a command, a reset, a double click).
void end_step(App& app) {
    observe(app);
    app.history.end_gesture();
}

void undo(App& app) {
    end_step(app);
    if (auto before = app.history.undo()) {
        app.state = std::move(*before);
        app.message = "undone";
    } else {
        app.message = "nothing to undo";
    }
}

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
    app.message = mj::format("key at {:g} s in {}", *time, file.string());
    if (app.playback && app.playback->file == file)
        if (auto reloaded = load_path_file(file)) app.playback->path = std::move(*reloaded);
}

void open_path(App& app, const std::filesystem::path& file) {
    auto path = load_path_file(file);
    if (!path) return report_error(app, path.error().message);
    end_step(app); // what the path shows from here on is no step
    const ViewState before = app.playback ? app.playback->before : app.state;
    const double start = path->start();
    app.playback = App::Playback{std::move(*path), file, start, true, before};
    app.path_error.clear();
    app.message.clear();
    watch_files(app);
}

void close_path(App& app) {
    if (!app.playback) return;
    end_step(app); // what was done while it was paused
    app.state = app.playback->before;
    app.history.absorb(app.state);
    app.playback.reset();
    app.path_error.clear();
    app.message.clear();
    watch_files(app);
}

// P: open the state file's path, or pause and resume (at the end: from the start).
void play_pause(App& app) {
    if (!app.playback) return open_path(app, path_file_for(app.state_path));
    auto& p = *app.playback;
    end_step(app);
    if (!p.running && p.time >= p.path.end()) p.time = p.path.start();
    p.running = !p.running;
}

void step_path(App& app, double seconds) {
    end_step(app);
    auto& p = *app.playback;
    p.running = false;
    p.time = std::clamp(p.time + seconds, p.path.start(), p.path.end());
    app.state = state_at(p.path, p.time);
    app.history.absorb(app.state);
}

void advance_playback(App& app, double dt) {
    auto& p = *app.playback;
    if (p.running) {
        p.time = std::min(p.time + dt, p.path.end());
        app.state = state_at(p.path, p.time);
        app.history.absorb(app.state);
        if (p.time >= p.path.end()) p.running = false; // hold the last view
    }
    app.message = mj::format("{} {:.1f} / {:g} s {}   P: {}  R: restart  ,/.: step  Esc: leave",
                             p.file.filename().string(), p.time, p.path.end(),
                             p.running ? "playing" : "paused", p.running ? "pause" : "play");
}

#ifdef MJ_VIDEO_EXPORT
// The path the video export renders: the open one, or else the keys K recorded next to the
// state file (read again when the file changes). Null and `problem` if there is none.
const Path* export_path(App& app, std::string& name, std::string& problem) {
    if (app.playback) {
        name = app.playback->file.filename().string();
        return &app.playback->path;
    }
    auto& cache = app.export_path;
    const std::filesystem::path file = path_file_for(app.state_path);
    name = file.filename().string();
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(file, ec);
    if (ec) {
        problem = mj::format("no path: K records the view as a keyframe into {}, P plays them; "
                             "or open a path",
                             name);
        return nullptr;
    }
    if (file != cache.file || time != cache.time || (!cache.path && cache.error.empty())) {
        cache.file = file;
        cache.time = time;
        auto loaded = load_path_file(file);
        cache.path.reset();
        cache.error.clear();
        if (loaded)
            cache.path = std::move(*loaded);
        else
            cache.error = loaded.error().message;
    }
    problem = cache.error;
    return cache.path ? &*cache.path : nullptr;
}
#endif

// For people who start mj by double-click: there is no console to read errors from.
SDL_AppResult fail(SDL_Window* window, const std::string& message) {
    SDL_Log("%s", message.c_str());
#ifdef MJ_HOT_RELOAD
    if (hot_reloading) {
        hot_error = message; // the host shows it, and goes back to the old code
        return SDL_APP_FAILURE;
    }
#endif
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
            return mj::unexpected(
                Error{mj::format("{}: cannot write", (directory / file.name).string())});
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
    place_section(*loaded);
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

// A click or tap on a 2D view picks the world point under it.
void pick(App& app, float x, float y) {
    if (app.state.slice_dim != 2) return;
    const Frame& frame = app.state.frame;
    const auto [u, v] = slice_coordinates(app.window, x, y);
    app.picked =
        add(frame.origin, (frame.scale * u) * frame.axes[0] + (frame.scale * v) * frame.axes[1],
            origin_places(frame.scale));
}

// A double click or tap: the point there becomes the centre, without turning; in 3D the point of
// the surface, if there is one.
void centre_point(App& app, float x, float y) {
    if (app.playback && app.playback->running) return;
    end_step(app);
    if (app.state.slice_dim == 2) {
        const auto [u, v] = slice_coordinates(app.window, x, y);
        const Frame& f = app.state.frame;
        app.state.frame.move((f.scale * u) * f.axes[0] + (f.scale * v) * f.axes[1]);
    } else {
        ViewState view = app.state;
        place_section(view); // as it is drawn
        int w = 1, h = 1, width = 1, height = 1;
        SDL_GetWindowSize(app.window, &w, &h);
        SDL_GetWindowSizeInPixels(app.window, &width, &height);
        const auto hit = surface_point_at(
            view, width, height, {static_cast<double>(x) / w, 1.0 - static_cast<double>(y) / h});
        if (!hit) {
            app.message = "double click: no surface there";
            return;
        }
        app.state.frame.move(*hit - to_vec4(app.state.frame.origin));
    }
    end_step(app);
}

// Next to the state file: <stem>-<local date>-<time><extension>.
std::filesystem::path dated_file(const App& app, std::string_view extension) {
    SDL_Time now = 0;
    SDL_DateTime t{};
    SDL_GetCurrentTime(&now);
    SDL_TimeToDateTime(now, &t, true);
    std::filesystem::path path = app.state_path;
    return path.replace_filename(mj::format("{}-{:04}{:02}{:02}-{:02}{:02}{:02}{}",
                                            app.state_path.stem().string(), t.year, t.month, t.day,
                                            t.hour, t.minute, t.second, extension));
}

// Whether a screenshot should wait for the reference job: the view needs a reference this
// module cannot compute itself (the web page, whose MPFR runs in a worker) and the exact one
// is still being computed.
bool screenshot_needs_reference(const App& app) {
    if (!use_perturbation(app.state) || computes_reference_here(app.state.frame.scale))
        return false;
    const auto& reference = app.renderer->reference();
    return app.reference_job.running() &&
           !(reference && reference_fit(*reference, app.state) == ReferenceFit::exact);
}

// A dated PNG next to the state file, carrying the state.
void screenshot(App& app) {
    app.screenshot_waiting = screenshot_needs_reference(app);
    if (app.screenshot_waiting) {
        app.message = "screenshot: waiting for the reference orbit";
        return;
    }
    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(app.window, &width, &height);
    auto image = render_image(*app.renderer, app.state, width, height, k_screenshot_supersample);
    const std::filesystem::path path = dated_file(app, ".png");
    auto written = image ? write_png(path, *image, to_json(app.state))
                         : Result<void>(mj::unexpected(image.error()));
    if (!written)
        return report_error(app, mj::format("screenshot failed: {}", written.error().message));
    app.message = mj::format("saved {}", path.string());
    SDL_Log("%s", app.message.c_str());
#ifdef __EMSCRIPTEN__
    web::download(path, "image/png");
#endif
}

// The command focus: depth of field, focused on what the autofocus point (lens.focus_point, the
// centre unless picked) of a 3D view shows (core/formulas.hpp).
void autofocus(App& app) {
    if (app.state.slice_dim != 3 || app.state.formula == Formula::surface) return;
    ViewState view = app.state;
    place_section(view); // as it will be drawn
    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(app.window, &width, &height);
    const auto focus = focus_distance_at(view, width, height, view.lens.focus_point);
    if (!focus) {
        app.message = "focus: nothing at the autofocus point";
        return;
    }
    app.state.lens.depth_of_field = true;
    app.state.lens.focus_distance = *focus;
    app.message = mj::format("focus {:.4g}", *focus);
}

// The command focus lock: the autofocus lock on (with depth of field) or off.
void lock_focus(App& app) {
    Lens& lens = app.state.lens;
    lens.autofocus = !lens.autofocus;
    lens.depth_of_field |= lens.autofocus;
    app.message = lens.autofocus ? "autofocus locked" : "autofocus unlocked";
}

// The autofocus lock, before drawing: the CPU march runs again only when the view or the
// window's size changed since it last ran, so a resting view keeps its samples (a new focus
// distance restarts them).
void follow_focus(App& app, int width, int height) {
    if (!app.state.lens.autofocus) return;
    auto& f = app.focused;
    if (width == f.width && height == f.height && app.state == f.view) return;
    apply_autofocus(app.state, width, height);
    f = {app.state, width, height};
}

// The click after the overlay's "pick point": the autofocus point under it, in window points.
void pick_focus_point(App& app, float x, float y) {
    int w = 1, h = 1;
    SDL_GetWindowSize(app.window, &w, &h);
    app.state.lens.focus_point = {std::clamp(static_cast<double>(x) / w, 0.0, 1.0),
                                  std::clamp(1.0 - static_cast<double>(y) / h, 0.0, 1.0)};
    app.picking_focus = false;
    app.message = mj::format("autofocus point {:.2f}, {:.2f}", app.state.lens.focus_point.x,
                             app.state.lens.focus_point.y);
}

// A view without a file of its own (a PNG's state, a built-in example): the watched state
// file stays, and Ctrl+S writes the view into it.
void show_view(App& app, const Result<ViewState>& view, std::string_view from) {
    if (!view) return report_error(app, view.error().message);
    app.state = *view;
    app.message = mj::format("view from {}", from);
}

// `part` of a state onto the view shown (core/looks.hpp): an unsaved edit, as the overlay's.
void apply_look(App& app, std::string_view json, StatePart part, std::string_view from) {
    if (auto applied = apply_state_part(app.state, json, part); !applied)
        return report_error(app, mj::format("{}: {}", from, applied.error().message));
    app.message = mj::format("{} from {}", part == StatePart::view ? "view" : "look", from);
}

// The look of a state file or PNG; a file without a frame is a look and applies whole.
void apply_look_file(App& app, const std::filesystem::path& file) {
    const auto text = read_state_text(file);
    if (!text) return report_error(app, text.error().message);
    apply_look(app, *text, is_look(*text) ? StatePart::all : StatePart::look,
               file.filename().string());
}

// A state file becomes the watched file, a path file plays, a PNG from F12 or mjrender shows
// its view. A state file without a frame is a look: it applies onto the view shown, and the
// state file stays.
void open_dropped(App& app, const std::filesystem::path& path) {
    if (is_path_file(path)) return open_path(app, path);
    if (path.extension() == ".png")
        return show_view(app, load_view(path), path.filename().string());
    if (const auto text = read_state_text(path); text && is_look(*text))
        return apply_look(app, *text, StatePart::all, path.filename().string());
    close_path(app);
    app.state_path = path;
    app.state_error.clear();
    app.message.clear();
    load_state(app);
    watch_files(app);
}

#if !defined(__EMSCRIPTEN__) && !defined(MJ_HOT_RELOAD) // the host has its own
// SDL may call this from another thread, so the choice goes back to the main loop as an
// event: data1 the chosen file, or data2 the error; both from SDL_strdup.
void SDLCALL file_chosen(void* event_type, const char* const* files, int) {
    if (files && !files[0]) return; // cancelled
    SDL_Event event{};
    event.type = static_cast<Uint32>(reinterpret_cast<std::uintptr_t>(event_type));
    if (files)
        event.user.data1 = SDL_strdup(files[0]);
    else
        event.user.data2 = SDL_strdup(SDL_GetError());
    SDL_PushEvent(&event);
}
#endif

void open_file([[maybe_unused]] App& app) { // unused on the web
#ifdef __EMSCRIPTEN__
    web::choose_file(); // comes back through web::opened_file()
#else
    static constexpr SDL_DialogFileFilter filters[] = {
        {"states, paths and PNGs", "json;png"},
        {"all files", "*"},
    };
    // The trailing separator makes it the folder to start in (zenity selects it otherwise).
    const std::string folder =
        (std::filesystem::absolute(app.state_path).parent_path() / "").string();
#ifdef MJ_HOT_RELOAD
    // The dialog may answer after this module was replaced; the host's callback is still there.
    const SDL_DialogFileCallback chosen = hot_host->file_chosen;
#else
    const SDL_DialogFileCallback chosen = file_chosen;
#endif
    SDL_ShowOpenFileDialog(chosen, reinterpret_cast<void*>(std::uintptr_t{app.open_event}),
                           app.window, filters, 2, folder.c_str(), false);
#endif
}

// --- looks and saved views (core/looks.hpp, core/view_store.hpp, app/views_overlay.hpp) ------

// Once per process; reloaded code keeps them (save_app).
void register_view_events(App& app) {
    if (!app.look_event) app.look_event = SDL_RegisterEvents(1);
    if (!app.save_view_event) app.save_view_event = SDL_RegisterEvents(1);
}

#ifndef __EMSCRIPTEN__
// The dialogs answer through the host's callback with hot reload, as in open_file.
SDL_DialogFileCallback dialog_callback() {
#ifdef MJ_HOT_RELOAD
    return hot_host->file_chosen;
#else
    return file_chosen;
#endif
}
#endif

// A state file or PNG to take the look of: the open dialog, or the browser's file chooser.
void choose_look_file([[maybe_unused]] App& app) {
#ifdef __EMSCRIPTEN__
    web::choose_look_file(); // comes back through web::look_file()
#else
    static constexpr SDL_DialogFileFilter filters[] = {
        {"states and PNGs", "json;png"},
        {"all files", "*"},
    };
    const std::string folder =
        (std::filesystem::absolute(app.state_path).parent_path() / "").string();
    SDL_ShowOpenFileDialog(dialog_callback(),
                           reinterpret_cast<void*>(std::uintptr_t{app.look_event}), app.window,
                           filters, 2, folder.c_str(), false);
#endif
}

// "save to file": the save dialog, offering a dated name next to the state file. The web has
// Ctrl+S's download instead.
void choose_view_file([[maybe_unused]] App& app) {
#ifndef __EMSCRIPTEN__
    static constexpr SDL_DialogFileFilter filters[] = {{"states", "json"}};
    const std::string suggested = std::filesystem::absolute(dated_file(app, ".json")).string();
    SDL_ShowSaveFileDialog(dialog_callback(),
                           reinterpret_cast<void*>(std::uintptr_t{app.save_view_event}), app.window,
                           filters, 1, suggested.c_str());
#endif
}

// The view to a state file of its own; the watched state file stays the one it is.
void save_view_file(App& app, std::filesystem::path file) {
    if (file.extension().empty()) file += ".json";
    if (auto saved = save_state_file(file, app.state); !saved)
        return report_error(app, saved.error().message);
    app.message = mj::format("view saved to {}", file.string());
}

void refresh_views(App& app) {
    app.views_info.names = app.views ? app.views->names() : std::vector<std::string>{};
    app.views_info.location = app.views ? app.views->location() : std::string();
}

void open_views(App& app) {
#ifdef __EMSCRIPTEN__
    auto store =
        std::make_unique<TextViewStore>(web::load_views(), web::store_views, "browser storage");
    if (!store->error.empty()) report_error(app, store->error);
    app.views = std::move(store);
#else
    if (!app.settings.file.empty())
        app.views = std::make_unique<DirectoryViewStore>(views_directory(app.settings.file));
#endif
    refresh_views(app);
}

void run_views_request(App& app, const ViewsRequest& request) {
    using Kind = ViewsRequest::Kind;
    const std::string& name = request.name;
    switch (request.kind) {
    case Kind::none:
        return;
    case Kind::look:
        if (const auto json = look_json(name))
            apply_look(app, *json, StatePart::all, look_title(name));
        return;
    case Kind::look_file:
        return choose_look_file(app);
    case Kind::save_file:
        return choose_view_file(app);
    default:
        break;
    }
    if (!app.views) return;
    Result<void> done;
    std::string message;
    if (request.kind == Kind::save) {
        done = app.views->write(name, app.state);
        message = mj::format("saved view \"{}\"", name);
    } else if (request.kind == Kind::rename) {
        done = app.views->rename(name, request.new_name);
        message = mj::format("renamed \"{}\" to \"{}\"", name, request.new_name);
    } else if (request.kind == Kind::remove) {
        done = app.views->remove(name);
        message = mj::format("deleted view \"{}\"", name);
    } else if (auto json = app.views->read(name); !json) {
        done = mj::unexpected(json.error());
    } else {
        const StatePart part = request.kind == Kind::go_to        ? StatePart::view
                               : request.kind == Kind::apply_look ? StatePart::look
                                                                  : StatePart::all;
        if (auto applied = apply_state_part(app.state, *json, part); !applied)
            done = mj::unexpected(Error{mj::format("{}: {}", name, applied.error().message)});
        message = part == StatePart::view   ? mj::format("went to \"{}\"", name)
                  : part == StatePart::look ? mj::format("look of \"{}\"", name)
                                            : mj::format("view and look of \"{}\"", name);
    }
    app.views_info.error = done ? std::string() : done.error().message;
    if (done)
        app.message = std::move(message);
    else
        report_error(app, done.error().message);
    refresh_views(app);
}

constexpr std::string_view k_fly_message = "flying: Esc or M leaves";

// Captures the pointer for flying (3D only), or lets it go and orbits: about the surface at the
// middle of the screen, if there is one, with the picture as it was. ImGui gets no mouse
// meanwhile.
void set_fly(App& app, bool on) {
    if (on == app.controls.fly) return;
    if (on && app.state.slice_dim != 3) {
        app.message = "flying is for the 3D view";
        return;
    }
    if (!on && app.state.slice_dim == 3 && !(app.playback && app.playback->running)) {
        observe(app);
        place_section(app.state);
        centre_on_surface(app.state);
        app.history.absorb(app.state);
    }
    app.controls.fly = on;
    app.fly_since = now_seconds();
    app.fly_locked = false;
    app.mouse_travel = -1.0f;
    SDL_SetWindowRelativeMouseMode(app.window, on);
    ImGuiIO& io = ImGui::GetIO();
    constexpr ImGuiConfigFlags no_mouse =
        ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange;
    io.ConfigFlags = on ? io.ConfigFlags | no_mouse : io.ConfigFlags & ~no_mouse;
    if (on)
        app.message = k_fly_message;
    else if (app.message == k_fly_message)
        app.message.clear();
}

// Ends flying when the view is no longer 3D or the pointer was let go: by the browser
// (Esc, a lost focus) or because it never granted the lock.
void check_fly(App& app) {
    if (!app.controls.fly) return;
    bool captured = app.state.slice_dim == 3;
#ifdef __EMSCRIPTEN__
    if (web::pointer_locked())
        app.fly_locked = true;
    else if (app.fly_locked || now_seconds() - app.fly_since > k_pointer_lock_wait)
        captured = false;
#else
    captured = captured && SDL_GetWindowRelativeMouseMode(app.window);
#endif
    if (!captured) set_fly(app, false);
}

constexpr std::string_view k_approach_message = "approach: stopped before the set";

// After the navigation settings changed: the controls follow; switching upright on
// straightens a 3D view (Jan's lock: a rolled or upside-down view comes upright).
void apply_navigation(App& app) {
    const NavigationSettings& navigation = app.settings.settings.navigation;
    if (navigation.upright && !app.controls.upright && app.state.slice_dim == 3)
        app.state.frame.axes = level_roll(app.state.frame.axes, true);
    app.controls.approach = navigation.approach;
    app.controls.upright = navigation.upright;
}

void apply_settings(App& app, bool force_save = false);

// The navigation aids (the actions and commands approach and upright), saved in the settings.
void toggle_navigation(App& app, bool NavigationSettings::* aid, std::string_view name,
                       std::string_view what) {
    bool& on = app.settings.settings.navigation.*aid;
    on = !on;
    end_step(app);
    apply_settings(app); // upright may straighten the view
    end_step(app);
    app.message = on ? mj::format("{} on: {} (3D)", name, what) : mj::format("{} off", name);
}

void toggle_approach(App& app) {
    toggle_navigation(app, &NavigationSettings::approach, "approach",
                      "moving stops before the set");
}

void toggle_upright(App& app) {
    toggle_navigation(app, &NavigationSettings::upright, "upright", "world +y stays up");
}

// Speeds from a command or a dial: the settings' from now on, + and - starting from there.
void set_speeds(App& app, const Speeds& speeds) {
    if (speeds == app.controls.speeds()) return;
    app.controls.speed = speeds;
    app.controls.speed_factor = 1.0;
    app.settings.settings.move_speed = speeds.move;
    app.settings.settings.turn_speed = speeds.turn;
}

// In front of the eye, where Jan's light grab carries it.
void light_before_eye(App& app) {
    if (app.state.slice_dim != 3) return;
    app.state.light.position = camera_ray(app.state, 1, 1, 0, 0).origin +
                               k_light_follow_distance * app.state.frame.axes[2];
}

// Tab: the wheel on the last dial, or the next.
void next_dial(App& app) {
    if (app.dials.next())
        app.message = "wheel: " + dial_command(*app.dials.active());
    else
        app.message = "no dial yet: a command without a value starts one, e.g. set fov";
}

// The overlay with the cursor in the console's input.
void show_console(App& app) {
    app.overlay_visible = app.focus_console = true;
}

// What key presses, the overlay's and the pad's buttons asked for.
void run_actions(App& app, const ActionSet& fired) {
    if (fired.none()) return;
    if (has(fired, Action::play)) return play_pause(app);
    if (app.playback) {
        const double frame = 1.0 / app.playback->path.fps;
        if (has(fired, Action::path_restart)) {
            app.playback->time = app.playback->path.start();
            app.playback->running = true;
            return;
        }
        if (has(fired, Action::path_leave)) return close_path(app);
        if (has(fired, Action::path_back)) return step_path(app, -1.0);
        if (has(fired, Action::path_forward)) return step_path(app, 1.0);
        if (has(fired, Action::path_back_frame)) return step_path(app, -frame);
        if (has(fired, Action::path_forward_frame)) return step_path(app, frame);
        // While it plays, the path drives the view; these still work.
        ActionSet allowed;
        for (const Action a : {Action::keyframe, Action::screenshot, Action::fullscreen,
                               Action::overlay, Action::console, Action::overlay_anywhere,
                               Action::dial, Action::reload, Action::export_video})
            add(allowed, a);
        if (app.playback->running && (fired & allowed).none()) return;
    }
    if (has(fired, Action::undo)) return undo(app);
    const bool* keys = SDL_GetKeyboardState(nullptr);
    ActionSet steps; // one after the other they are one step: held buttons repeat them
    for (const Action a :
         {Action::rotate_xy, Action::rotate_xy_back, Action::rotate_xz, Action::rotate_xz_back,
          Action::rotate_xw, Action::rotate_xw_back, Action::rotate_yz, Action::rotate_yz_back,
          Action::rotate_yw, Action::rotate_yw_back, Action::rotate_zw, Action::rotate_zw_back})
        add(steps, a);
    if ((fired & steps).none()) end_step(app);
    if (handle_navigation(app.state, app.file_state.frame, app.controls, fired,
                          app.settings.bindings, keys)) {
        // Jan: facing an axis also lets the mouse go.
        for (const Action face :
             {Action::face_x, Action::face_y, Action::face_z, Action::face_w, Action::face_x_minus,
              Action::face_y_minus, Action::face_z_minus, Action::face_w_minus, Action::face_cut})
            if (has(fired, face)) set_fly(app, false);
        if (has(fired, Action::faster) || has(fired, Action::slower))
            app.speed_shown_until = now_seconds() + k_speed_readout;
        if ((fired & steps).none()) end_step(app);
        return;
    }
    if (has(fired, Action::overlay) || has(fired, Action::overlay_anywhere))
        app.overlay_visible = !app.overlay_visible;
    if (has(fired, Action::console)) show_console(app);
    if (has(fired, Action::dial)) next_dial(app);
    if (has(fired, Action::screenshot)) screenshot(app);
    if (has(fired, Action::export_image)) {
        app.overlay_visible = true;
        export_image_key();
    }
    if (has(fired, Action::export_video)) {
#ifdef MJ_VIDEO_EXPORT
        app.overlay_visible = true;
        export_video_key();
#else
        app.message = "video export: not in the browser";
#endif
    }
    if (has(fired, Action::fullscreen))
        SDL_SetWindowFullscreen(app.window,
                                !(SDL_GetWindowFlags(app.window) & SDL_WINDOW_FULLSCREEN));
    if (has(fired, Action::save)) save_state(app);
    if (has(fired, Action::reload)) load_state(app);
    if (has(fired, Action::open)) open_file(app);
    if (has(fired, Action::keyframe)) append_key(app);
    if (has(fired, Action::autofocus)) autofocus(app);
    if (has(fired, Action::autofocus_lock)) lock_focus(app);
    if (has(fired, Action::mouse_look)) set_fly(app, !app.controls.fly);
    if (has(fired, Action::approach)) toggle_approach(app);
    if (has(fired, Action::upright)) toggle_upright(app);
#ifdef MJ_HOT_RELOAD
    if (has(fired, Action::reload_code)) hot_host->reload_requested = true;
#endif
}

// After the settings changed: bindings, saving, the speeds, navigation.
void apply_settings(App& app, bool force_save) {
    settings_changed(app.settings, force_save);
    app.save_speeds_at = 0.0;
    // New speeds are what + and - start from.
    const Speeds speeds{app.settings.settings.move_speed, app.settings.settings.turn_speed};
    if (speeds != app.controls.speed) {
        app.controls.speed = speeds;
        app.controls.speed_factor = 1.0;
    }
    apply_navigation(app);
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

// SDL, the window, the GL context and its functions; with hot reload after the first load the
// host's window and context.
SDL_AppResult open_window(App& app, GlslTarget& target) {
#ifdef MJ_HOT_RELOAD
    if (hot_host->window) {
        app.window = hot_host->window;
        app.gl = hot_host->gl;
        // GL's functions are this module's own.
        if (!SDL_GL_MakeCurrent(app.window, app.gl) ||
            !gladLoadGL(reinterpret_cast<GLADloadfunc>(SDL_GL_GetProcAddress)))
            return fail(app.window, mj::format("GL after reloading: {}", SDL_GetError()));
        target = GLAD_GL_VERSION_4_6 ? GlslTarget::gl460 : GlslTarget::gl410;
        app.gpu = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
        return SDL_APP_CONTINUE;
    }
#endif
    if (!SDL_Init(SDL_INIT_VIDEO)) return fail(nullptr, mj::format("SDL_Init: {}", SDL_GetError()));
    app.open_event = SDL_RegisterEvents(1);
    register_view_events(app);
    SDL_WindowFlags window_flags =
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#ifdef __EMSCRIPTEN__
    window_flags |= SDL_WINDOW_FILL_DOCUMENT; // the canvas follows the browser window
#endif
    // 1280x800, shrunk to fit the screen without the taskbar (with room for the title bar), so
    // a small or scaled-up screen shows the whole window.
    int width = 1280, height = 800;
    if (SDL_Rect usable; SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable)) {
        width = std::clamp(usable.w * 9 / 10, 320, width);
        height = std::clamp(usable.h * 9 / 10, 240, height);
    }
    app.window = SDL_CreateWindow("mj", width, height, window_flags);
    if (!app.window) return fail(nullptr, mj::format("SDL_CreateWindow: {}", SDL_GetError()));
#ifdef MJ_HOT_RELOAD
    hot_host->window = app.window; // the host's from now on
#endif
#ifdef __EMSCRIPTEN__
    if (!create_gl_context(app, target))
        return fail(app.window,
                    mj::format("This browser does not provide WebGL 2 ({}).", SDL_GetError()));
#else
    const bool created = create_gl_context(app, target);
#ifdef MJ_HOT_RELOAD
    hot_host->gl = app.gl;
#endif
    if (!created || !gladLoadGL(reinterpret_cast<GLADloadfunc>(SDL_GL_GetProcAddress)))
        return fail(app.window,
                    mj::format("This computer's graphics driver does not provide OpenGL 4.1 or "
                               "newer ({}). Updating the graphics driver usually helps.",
                               SDL_GetError()));
#endif
    SDL_GL_SetSwapInterval(1);
#ifdef __EMSCRIPTEN__
    app.gpu = web::gpu_name();
#else
    app.gpu = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
#endif
    SDL_Log("GL %s, %s", reinterpret_cast<const char*>(glGetString(GL_VERSION)), app.gpu.c_str());
    return SDL_APP_CONTINUE;
}

} // namespace

SDL_AppResult SDL_AppInit(void** appstate, int argc, char** argv) {
    install_console_log();
    auto app = std::make_unique<App>();
    std::filesystem::path shader_dir, view, settings_file;
    // A PNG or an example name is a view; the state file stays the default one.
    const auto open_argument = [&](std::string_view arg) {
        const bool is_view = std::filesystem::path(arg).extension() == ".png" ||
                             (!std::filesystem::exists(arg) && example_json(arg));
        (is_view ? view : app->state_path) = arg;
    };
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--shaders" && i + 1 < argc) {
            shader_dir = argv[++i];
        } else if (arg == "--settings" && i + 1 < argc) {
            settings_file = utf8_path(argv[++i]);
        } else if (arg == "--export-shaders" && i + 1 < argc) {
            if (auto exported = export_shaders(argv[++i]); !exported)
                return fail(nullptr, exported.error().message);
            return SDL_APP_SUCCESS;
        } else if (!arg.starts_with("--")) {
            open_argument(arg);
        } else {
            return fail(nullptr, "usage: mj [state.json | anim.path.json | view.png | example] "
                                 "[--shaders DIR] [--settings FILE]\n"
                                 "       mj --export-shaders DIR");
        }
    }
    // Settings come below the command line: "start" only without a file named there.
    load_user_settings(app->settings, process_settings_environment(settings_file));
    open_views(*app); // next to the settings
    const Settings& settings = app->settings.settings;
    app->controls.speed = {settings.move_speed, settings.turn_speed};
    app->controls.approach = settings.navigation.approach;
    app->controls.upright = settings.navigation.upright;
    app->overlay_visible = settings.overlay;
#ifdef __EMSCRIPTEN__
    const std::string link = web::state_from_link();
    if (const std::string path = web::query_parameter("path"); !path.empty())
        app->state_path = mj::format("paths/{}.path.json", path);
    else if (const std::string state = web::query_parameter("state"); !state.empty())
        app->state_path = mj::format("states/{}.json", state);
    else if (link.empty() && !settings.start.empty())
        open_argument(settings.start);
    else
        app->state_path = link.empty() ? k_web_start_state : k_default_state_file;
#else
    if (app->state_path.empty() && view.empty() && !settings.start.empty())
        open_argument(settings.start);
#endif
    if (app->state_path.empty()) app->state_path = k_default_state_file;
    std::filesystem::path open_path_file;
    if (is_path_file(app->state_path)) {
        open_path_file = app->state_path;
        app->state_path = state_file_for(open_path_file);
    }

    GlslTarget target = GlslTarget::gl460;
    if (const SDL_AppResult opened = open_window(*app, target); opened != SDL_APP_CONTINUE)
        return opened;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr; // no hidden state next to the binary
    ImGui::StyleColorsDark();
    ImGui::GetStyle().WindowBorderHoverPadding = 8.0f; // the panel's resizing edge, for fingers
    ImGui_ImplSDL3_InitForOpenGL(app->window, app->gl);
    ImGui_ImplOpenGL3_Init(target == GlslTarget::es300   ? "#version 300 es"
                           : target == GlslTarget::gl410 ? "#version 410 core"
                                                         : "#version 460 core");

    app->renderer = std::make_unique<Renderer>(ShaderFiles::find(shader_dir), target);
    app->target = target;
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
    if (!view.empty())
        show_view(*app, load_view(view),
                  view.extension() == ".png" ? view.filename().string() : view.generic_string());
    watch_files(*app);
    if (!open_path_file.empty()) open_path(*app, open_path_file);
    app->last_frame_ns = SDL_GetTicksNS();
#ifdef __EMSCRIPTEN__
    app->frame_log = !web::query_parameter("frame_log").empty();
#else
    app->frame_log = SDL_getenv("MJ_FRAME_LOG") != nullptr;
#endif
    // Phones: the overlay would cover the view; the menu button shows it.
    if (int w = 0, h = 0; SDL_GetWindowSize(app->window, &w, &h) && w < 700)
        app->overlay_visible = false;

    *appstate = app.release();
    return SDL_APP_CONTINUE;
}

// Whether the 4th dimension's key (Shift) is down, with whatever else.
bool fourth_held(const App& app) {
    return !ImGui::GetIO().WantCaptureKeyboard &&
           app.settings.bindings.is_down(Action::fourth, SDL_GetKeyboardState(nullptr));
}

// A turning drag by (dx, dy) window points, grabbing what is seen: half a turn per height at
// sensitivity 1.
void turn_by_drag(App& app, double dx, double dy) {
    int w = 1, h = 1;
    SDL_GetWindowSize(app.window, &w, &h);
    const double radians_per_point = std::numbers::pi / h * app.settings.settings.mouse.sensitivity;
    turn_by_mouse(app.state, dx * radians_per_point, dy * radians_per_point, fourth_held(app),
                  app.controls.steering());
}

// A pan. The view height at the centre is 2 scale in 3D as in 2D, so the plane through the
// centre follows the pointer.
void pan_view(App& app, double dx, double dy) {
    Frame& frame = app.state.frame;
    int w = 1, h = 1;
    SDL_GetWindowSize(app.window, &w, &h);
    const double world_per_point = 2.0 * frame.scale / h;
    frame.move((-dx * world_per_point) * frame.axes[0] + (dy * world_per_point) * frame.axes[1]);
}

// Zoom by `factor` (< 1: in) about window point (x, y), which stays put; in 3D a dolly
// towards the focus point, or with `to_cursor` towards the point of the focus plane under
// (x, y) (ParaView's zoom to mouse; the eye's distance goes with the scale). With approach on,
// the eye stops before the set as it does moving.
void zoom_view(App& app, double factor, float x, float y, bool to_cursor = false) {
    const bool dolly = app.state.slice_dim == 3 && !to_cursor;
    auto [u, v] = dolly ? std::pair{0.0, 0.0} : slice_coordinates(app.window, x, y);
    if (app.state.slice_dim == 3 && app.controls.approach) {
        const double limited = approach_zoom(app.state, factor, u, v);
        if (limited != factor)
            app.message = k_approach_message;
        else if (app.message == k_approach_message)
            app.message.clear();
        factor = limited;
    }
    if (dolly) {
        app.state.frame.scale *= factor;
        return;
    }
    app.state.frame.zoom(factor, u, v);
}

// A mouse drag to (x, y) by (dx, dy) window points, with a manipulator of core/actions.hpp, which
// moves the view by `fine` of that.
void manipulate(App& app, Manipulator manipulator, float dx, float dy, float x, float y,
                double fine) {
    int w = 1, h = 1;
    SDL_GetWindowSize(app.window, &w, &h);
    const bool flat = app.state.slice_dim == 2;
    const double right = fine * dx, down = fine * dy;
    const double per_point = std::numbers::pi / h; // half a turn per height
    const double zoom = std::exp(2.0 * down / h);  // up: in, e^2 per height
    switch (manipulator) {
    case Manipulator::orbit:
        return flat ? pan_view(app, right, down) : turn_by_drag(app, right, down);
    case Manipulator::tilt:
        return flat ? turn_by_drag(app, right, down) : pan_view(app, right, down);
    case Manipulator::look: // in 3D a click starts flying
    case Manipulator::pan:
        return pan_view(app, right, down);
    case Manipulator::roll: {
        // The angle the pointer sweeps around the centre of the view (ParaView's roll),
        // counter-clockwise on the screen.
        const double cx = 0.5 * w, cy = 0.5 * h;
        const double ax = x - dx - cx, ay = cy - (y - dy), bx = x - cx, by = cy - y;
        if (std::hypot(ax, ay) < 1.0 || std::hypot(bx, by) < 1.0) return;
        const double angle = fine * std::atan2(ax * by - ay * bx, ax * bx + ay * by);
        if (!turn_view(app.state, {.roll = angle}, app.controls.steering()))
            app.message = "upright: the view does not roll";
        return;
    }
    case Manipulator::zoom:
        return zoom_view(app, zoom, 0.5f * static_cast<float>(w), 0.5f * static_cast<float>(h));
    case Manipulator::zoom_to_mouse:
        return zoom_view(app, zoom, app.press_x, app.press_y, true);
    case Manipulator::rotate_4d_y:
        turn_view(app.state, {.pitch4 = down * per_point}, app.controls.steering());
        return;
    case Manipulator::rotate_4d_x:
        turn_view(app.state, {.yaw4 = -right * per_point}, app.controls.steering());
        return;
    case Manipulator::light:
    case Manipulator::count:
        return;
    }
}

// The dial's turn of the wheel.
void turn_active_dial(App& app, double steps) {
    Speeds speeds = app.controls.speeds();
    if (const auto done =
            turn_dial(*app.dials.active(), app.state, speeds, app.controls.steering(), steps);
        !done)
        app.message = done.error().message;
    if (speeds != app.controls.speeds()) {
        set_speeds(app, speeds);
        app.save_speeds_at = now_seconds() + k_save_speeds_after;
    }
}

// The wheel turned by `steps` (> 0: away from the user) with the pointer at (x, y).
void turn_wheel(App& app, Manipulator manipulator, double steps, float x, float y) {
    switch (manipulator) {
    case Manipulator::zoom:
    case Manipulator::zoom_to_mouse:
        // 2D always about the cursor; 3D a dolly, or towards the cursor.
        return zoom_view(app, std::pow(k_zoom_per_wheel_step, steps), x, y,
                         manipulator == Manipulator::zoom_to_mouse);
    case Manipulator::rotate_4d_y: // Jan's wheel: his apply_rotation(.., 1, 3, y * 0.04)
        turn_view(app.state, {.pitch4 = -steps * k_wheel_rotation}, app.controls.steering());
        return;
    case Manipulator::rotate_4d_x: // with his middle button held: (0, 3)
        turn_view(app.state, {.yaw4 = -steps * k_wheel_rotation}, app.controls.steering());
        return;
    default:
        return;
    }
}

// Jan's right button: held, the light rides in front of the eye; a double click puts it there.
void press_light(App& app, Uint8 button, int clicks) {
    if (app.state.slice_dim != 3) return;
    if (clicks >= 2) {
        light_before_eye(app);
        app.light_button = 0;
    } else {
        app.light_button = button;
    }
}

// The buttons that may start a drag, in the order they are looked up.
constexpr Uint8 k_drag_buttons[] = {SDL_BUTTON_LEFT, SDL_BUTTON_MIDDLE, SDL_BUTTON_RIGHT,
                                    SDL_BUTTON_X1, SDL_BUTTON_X2};

// The settings tab waits for a key or mouse button to bind: takes it, or Esc. Returns whether
// the event was taken.
bool capture_binding(App& app, const SDL_Event& event) {
    UserSettings& user = app.settings;
    const bool modifier =
        event.key.scancode >= SDL_SCANCODE_LCTRL && event.key.scancode <= SDL_SCANCODE_RGUI;
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
        if (user.capture->mouse) {
            if (event.key.scancode == SDL_SCANCODE_ESCAPE) user.capture.reset();
            return event.key.scancode == SDL_SCANCODE_ESCAPE;
        }
        // A modifier waits: for a key pressed with it, or its release, binding it alone.
        if (modifier || event.key.repeat) return true;
        if (finish_key_capture(user, event.key)) apply_settings(app);
        return true;
    case SDL_EVENT_KEY_UP:
        if (user.capture->mouse || !modifier) return false;
        if (finish_key_capture(user, event.key)) apply_settings(app);
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_WHEEL: {
        const bool wheel = event.type == SDL_EVENT_MOUSE_WHEEL;
        if (!user.capture->mouse ||
            (wheel ? event.wheel.which : event.button.which) == SDL_TOUCH_MOUSEID)
            return false;
        ButtonChord chord;
        chord.button = wheel ? k_wheel : event.button.button;
        chord.mods = plain_modifiers(SDL_GetModState());
        const SDL_MouseButtonFlags held = SDL_GetMouseState(nullptr, nullptr);
        for (const Uint8 other : k_drag_buttons)
            if (other != chord.button && (held & SDL_BUTTON_MASK(other))) {
                chord.with = other;
                break;
            }
        if (finish_button_capture(user, chord)) apply_settings(app);
        return true;
    }
    default:
        return false;
    }
}

// Touch: one finger drags like the left mouse button; two pinch to zoom about their midpoint
// and pan with it.
void handle_finger(App& app, const SDL_TouchFingerEvent& finger) {
    int w = 1, h = 1;
    SDL_GetWindowSize(app.window, &w, &h);
    const float x = finger.x * static_cast<float>(w), y = finger.y * static_cast<float>(h);
    auto& fingers = app.fingers;
    const auto found = std::ranges::find(fingers, finger.fingerID, &App::Finger::id);
    if (finger.type == SDL_EVENT_FINGER_DOWN) {
        if (found == fingers.end() && !ui_contains(x, y)) {
            if (app.picking_focus) return pick_focus_point(app, x, y); // not a drag
            if (fingers.empty()) app.pinched = false;
            fingers.push_back({finger.fingerID, x, y});
            app.pinched |= fingers.size() > 1;
        }
        return;
    }
    if (found == fingers.end()) return;
    if (finger.type != SDL_EVENT_FINGER_MOTION) {
        const bool tapped =
            finger.type == SDL_EVENT_FINGER_UP && !app.pinched && found->travel < k_tap_travel;
        fingers.erase(found);
        if (!tapped) return;
        pick(app, x, y);
        // SDL counts clicks for mice only.
        const double now = now_seconds();
        const bool again = now - app.tap.time < k_double_tap_seconds &&
                           std::hypot(x - app.tap.x, y - app.tap.y) < k_double_tap_distance;
        app.tap = {again ? -1.0 : now, x, y};
        if (again) centre_point(app, x, y);
        return;
    }
    const App::Finger before = *found;
    found->x = x;
    found->y = y;
    found->travel += std::hypot(x - before.x, y - before.y);
    if (app.playback && app.playback->running) return; // the path drives the view
    if (fingers.size() == 1)
        return manipulate(app, Manipulator::orbit, x - before.x, y - before.y, x, y, 1.0);
    const auto index = found - fingers.begin();
    if (index > 1) return;
    const App::Finger& other = fingers[1 - index];
    const auto distance = [&](float ax, float ay) {
        return std::hypot(ax - other.x, ay - other.y);
    };
    const float old_distance = distance(before.x, before.y), new_distance = distance(x, y);
    if (old_distance < 1.0f || new_distance < 1.0f) return;
    const float old_mid_x = 0.5f * (before.x + other.x), old_mid_y = 0.5f * (before.y + other.y);
    zoom_view(app, old_distance / new_distance, old_mid_x, old_mid_y);
    pan_view(app, 0.5 * (x - before.x), 0.5 * (y - before.y));
}

// The mouse moved with buttons down: the first of them bound to a manipulator, with the
// modifiers and other buttons held, drags.
void drag(App& app, const SDL_MouseMotionEvent& motion) {
    const Bindings& bindings = app.settings.bindings;
    for (const Uint8 button : k_drag_buttons) {
        if (!(motion.state & SDL_BUTTON_MASK(button))) continue;
        if (const auto grip = bindings.grip(button, SDL_GetModState(), motion.state))
            return manipulate(app, grip->manipulator, motion.xrel, motion.yrel, motion.x, motion.y,
                              grip->fine ? k_fine : 1.0);
    }
}

bool is_mouse_event(Uint32 type) {
    return type == SDL_EVENT_MOUSE_MOTION || type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
           type == SDL_EVENT_MOUSE_BUTTON_UP || type == SDL_EVENT_MOUSE_WHEEL;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event) {
    App& app = *static_cast<App*>(appstate);
    if (app.settings.capture && capture_binding(app, *event)) return SDL_APP_CONTINUE;
    // A key press fires the actions bound to it (app/bindings.hpp). The overlay's own key (the
    // backtick, by scancode: the key left of 1 on every layout) toggles it even while typing in
    // it (a Quake console); its text event, which follows, is dropped. Esc goes back one step
    // at a time: typing (ImGui's), the dial, flying, an open path (its action).
    ActionSet fired;
    if (event->type == SDL_EVENT_KEY_DOWN) {
        fired = app.settings.bindings.pressed(event->key);
        if (has(fired, Action::overlay_anywhere)) {
            if (app.overlay_visible)
                app.overlay_visible = false;
            else
                show_console(app);
            app.swallow_text = true;
            return SDL_APP_CONTINUE;
        }
        if (fired.any() && (event->key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT)))
            app.shortcut_keys.push_back(event->key.scancode);
        const bool typing = ImGui::GetIO().WantCaptureKeyboard;
        if (!typing && event->key.scancode == SDL_SCANCODE_ESCAPE) {
            if (app.dials.active()) {
                app.dials.release();
                return SDL_APP_CONTINUE;
            }
            if (app.controls.fly) {
                set_fly(app, false);
                return SDL_APP_CONTINUE;
            }
        }
        // Not ImGui's: it would go to an input with Tab, and enter the console's empty line.
        if (!typing && (has(fired, Action::dial) || has(fired, Action::console))) {
            run_actions(app, fired);
            return SDL_APP_CONTINUE;
        }
    }
    if (event->type == SDL_EVENT_KEY_UP) std::erase(app.shortcut_keys, event->key.scancode);
    if (event->type == SDL_EVENT_TEXT_INPUT && std::exchange(app.swallow_text, false))
        return SDL_APP_CONTINUE;
    if (event->type == SDL_EVENT_KEY_DOWN) app.swallow_text = false;
    // While flying holds the pointer, the overlay gets no mouse: except a button coming
    // up. It saw the press that started it, and without the release it takes the button
    // for held since a click on the view, and leaves every later click over it to the view.
    if (!(app.controls.fly && is_mouse_event(event->type)) ||
        event->type == SDL_EVENT_MOUSE_BUTTON_UP)
        ImGui_ImplSDL3_ProcessEvent(event);
    const ImGuiIO& io = ImGui::GetIO();
    const Bindings& bindings = app.settings.bindings;

    switch (event->type) {
    case SDL_EVENT_QUIT:
        return SDL_APP_SUCCESS;
    case SDL_EVENT_KEY_DOWN:
        if (!io.WantCaptureKeyboard) run_actions(app, fired);
        break;
    case SDL_EVENT_DROP_FILE:
        open_dropped(app, event->drop.data);
        break;
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
        handle_finger(app, event->tfinger);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        // Touches come as fingers (above) and also as a mouse, for the overlay only.
        const SDL_MouseButtonEvent& b = event->button;
        if (io.WantCaptureMouse || b.which == SDL_TOUCH_MOUSEID) break;
        // The click after "pick point" only picks: no bindings, no drag until it is up.
        if (app.picking_focus && b.button == SDL_BUTTON_LEFT) {
            pick_focus_point(app, b.x, b.y);
            app.focus_click = true;
            break;
        }
        app.press_x = b.x;
        app.press_y = b.y;
        end_step(app); // a drag is a step of its own
        const auto manipulator =
            bindings.manipulator(b.button, SDL_GetModState(), SDL_GetMouseState(nullptr, nullptr));
        if (manipulator == Manipulator::look && app.state.slice_dim == 3)
            set_fly(app, true);
        else if (manipulator == Manipulator::light)
            press_light(app, b.button, b.clicks);
        if (b.button == SDL_BUTTON_LEFT && !app.controls.fly) {
            app.mouse_travel = 0.0f;
            app.double_click = b.clicks == 2;
        }
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (event->button.button == app.light_button) app.light_button = 0;
        if (event->button.button == SDL_BUTTON_LEFT && app.mouse_travel >= 0.0f &&
            app.mouse_travel < k_tap_travel) {
            pick(app, event->button.x, event->button.y);
            if (app.double_click) centre_point(app, event->button.x, event->button.y);
        }
        if (event->button.button == SDL_BUTTON_LEFT) app.focus_click = false;
        app.mouse_travel = -1.0f;
        break;
    case SDL_EVENT_MOUSE_MOTION: {
        const SDL_MouseMotionEvent& m = event->motion;
        if (app.mouse_travel >= 0.0f) app.mouse_travel += std::hypot(m.xrel, m.yrel);
        if (m.which == SDL_TOUCH_MOUSEID || app.focus_click) break;
        if (app.controls.fly) {
            // Jan's look: yaw by -dx, pitch by dy, 0.003 radians per point.
            if (app.playback && app.playback->running) break;
            const MouseSettings& mouse = app.settings.settings.mouse;
            const double k = k_fly_per_point * mouse.sensitivity *
                             (SDL_GetModState() & SDL_KMOD_CTRL ? k_fine : 1.0);
            turn_by_mouse(app.state, m.xrel * k, (mouse.invert_y ? -k : k) * m.yrel,
                          fourth_held(app), app.controls.steering());
            break;
        }
        if (!io.WantCaptureMouse && m.state) drag(app, m);
        break;
    }
    case SDL_EVENT_MOUSE_WHEEL: {
        const SDL_MouseWheelEvent& w = event->wheel;
        if (io.WantCaptureMouse || w.which == SDL_TOUCH_MOUSEID) break;
        // Shift+wheel arrives as a sideways wheel on some systems (macOS, browsers on Windows).
        const double steps = w.y != 0.0f ? w.y : (SDL_GetModState() & SDL_KMOD_SHIFT) ? w.x : 0.0f;
        if (steps == 0.0) break;
        const SDL_Keymod mods = SDL_GetModState();
        const SDL_MouseButtonFlags buttons = SDL_GetMouseState(nullptr, nullptr);
        if (app.dials.active() && bindings.wheel_turns_dial(mods, buttons))
            turn_active_dial(app, mods & SDL_KMOD_CTRL ? k_fine * steps : steps);
        else if (const auto grip = bindings.grip(k_wheel, mods, buttons))
            turn_wheel(app, grip->manipulator, grip->fine ? k_fine * steps : steps, w.mouse_x,
                       w.mouse_y);
        break;
    }
    default:
        if (event->type == app.open_event) {
            if (auto* file = static_cast<char*>(event->user.data1)) open_dropped(app, file);
            if (auto* error = static_cast<char*>(event->user.data2))
                report_error(app, mj::format("file dialog: {}", error));
            SDL_free(event->user.data1);
            SDL_free(event->user.data2);
        }
        if (event->type == app.look_event || event->type == app.save_view_event) {
            if (auto* file = static_cast<char*>(event->user.data1)) {
                if (event->type == app.look_event)
                    apply_look_file(app, file);
                else
                    save_view_file(app, file);
            }
            if (auto* error = static_cast<char*>(event->user.data2))
                report_error(app, mj::format("file dialog: {}", error));
            SDL_free(event->user.data1);
            SDL_free(event->user.data2);
        }
        break;
    }
    return SDL_APP_CONTINUE;
}

// Adaptive resolution. A moving view is drawn with as many pixels as keep a frame near
// k_frame_seconds (the cost goes with the pixel count, the square of the scale). Once it
// rests, the resolution steps up towards the window's: a sample may take k_rest_share of the
// time the view has rested so far, so a view that is slow to draw still reaches full
// resolution, only later. The accumulator refines each resolution, and a sample that takes
// longer than k_frame_seconds is drawn in slices over several frames, so that input never
// waits long. Frame times include waiting for vsync, so a view that is cheap enough simply
// stays at full resolution.
void update_resolution(App& app, double dt) {
    auto& r = app.resolution;
    const bool resting = app.state == r.drawn;
    // Time the last frame. A whole sample only tells the mean, so the profile keeps its shape.
    // A frame faster than aimed at may have waited for vsync, so it can only lower a band's
    // estimate. Estimates are averaged with the last ones: a GPU that runs behind shows a
    // frame's work in the time of a later one.
    if (r.drew > 0.0) {
        const double rate = std::max(dt, 1e-3) / (r.drew * r.scale * r.scale);
        if (r.drew > 0.999 || r.cost == 0.0) {
            const double mean = r.cost > 0.0 ? 0.5 * (r.cost + rate) : rate;
            for (double& band : r.profile) band = r.cost > 0.0 ? band * mean / r.cost : rate;
        } else {
            const int first = static_cast<int>(r.drew_from * k_profile_bands);
            const int last = static_cast<int>(std::ceil((r.drew_from + r.drew) * k_profile_bands));
            for (int b = std::max(first, 0); b < std::min(last, k_profile_bands); ++b)
                r.profile[b] = dt < 0.7 * k_frame_seconds ? std::min(r.profile[b], rate)
                                                          : 0.5 * (r.profile[b] + rate);
        }
        r.cost = 0.0;
        for (const double band : r.profile) r.cost += band / k_profile_bands;
    }
    if (!resting) {
        r.slice = 1.0;
        // Moving again: start from the resolution the estimate says fits.
        if (r.still > 0 && r.cost > 0.0) {
            r.moving = std::clamp(std::sqrt(k_frame_seconds / r.cost), k_min_resolution, 1.0);
            r.settle = 0;
        }
        if (r.settle > 0) {
            --r.settle;
            return;
        }
        if (r.scale != r.moving) { // dt is from another resolution
            r.scale = r.moving;
            r.settle = 2;
            return;
        }
        double next = r.moving;
        if (dt > 1.25 * k_frame_seconds)
            next = r.moving * std::sqrt(k_frame_seconds / dt);
        else if (dt < 0.7 * k_frame_seconds)
            next = r.moving * 1.15;
        next = std::clamp(next, k_min_resolution, 1.0);
        if (next != r.moving) {
            r.moving = r.scale = next;
            r.settle = 2;
        }
        return;
    }
    if (r.cost == 0.0) return;
    // A step up restarts the samples, so it waits for the current sample to finish and is
    // taken only if it is worth it: to 1.25 times the resolution at least, and to the full
    // one from 0.8 on. A sample that took less than a frame may have waited for vsync, so
    // the cost is only an upper bound then: the resolution may double.
    const double budget = std::max(k_frame_seconds, k_rest_share * (now_seconds() - r.changed));
    double fits = std::sqrt(budget / r.cost);
    if (r.cost * r.scale * r.scale < k_frame_seconds) fits = std::max(fits, 2.0 * r.scale);
    const double from = app.accumulator->progress();
    if (from == 0.0 && r.scale < 1.0 && fits >= 1.25 * r.scale) r.scale = fits >= 0.8 ? 1.0 : fits;
    // The next slice: the rows from `from` on that the profile says take k_frame_seconds.
    double left = k_frame_seconds / (r.scale * r.scale), at = from;
    for (int b = static_cast<int>(from * k_profile_bands); b < k_profile_bands; ++b) {
        const double end = (b + 1.0) / k_profile_bands, needs = r.profile[b] * (end - at);
        if (needs >= left) {
            at += left / r.profile[b];
            break;
        }
        left -= needs;
        at = end;
    }
    r.slice = std::min(1.0, at - from);
}

// Deep 2D views: hands finished reference orbits to the renderer and asks for a new one when
// the current one no longer fits the view exactly. An image export waiting for one comes
// first; its reference also serves the view if that stayed where it was.
void update_reference(App& app) {
    if (auto finished = app.reference_job.take()) app.renderer->set_reference(std::move(finished));
    if (const ViewState* exported = app.image_export.wants_reference()) {
        ViewState wanted = *exported;
        if (app.state.frame == exported->frame)
            wanted.max_iterations = std::max(wanted.max_iterations, app.state.max_iterations);
        const auto& reference = app.renderer->reference();
        if (!reference || reference_fit(*reference, *exported) != ReferenceFit::exact)
            app.reference_job.request(wanted);
        return;
    }
    app.reference_job.anticipate(app.state);
    if (!use_perturbation(app.state)) return;
    // With adaptive iterations, long enough for the probes too.
    ViewState target = app.state;
    if (adapts_iterations(target)) target.max_iterations = probe_iterations(target.max_iterations);
    const auto& reference = app.renderer->reference();
    if (!reference || reference_fit(*reference, target) != ReferenceFit::exact)
        app.reference_job.request(target);
}

// Adaptive iterations: once the view has changed, at most every k_probe_seconds, a small
// probe of it sets app.state.max_iterations (core/iterations.hpp). Not while a path plays:
// its keyframes set the count.
void update_iterations(App& app, int width, int height) {
    constexpr double k_probe_seconds = 0.15;
    constexpr int k_probe_lines = 135;
    if (!adapts_iterations(app.state) || (app.playback && app.playback->running)) return;
    ViewState view = app.state;
    view.max_iterations = app.adaptive.probed.max_iterations;
    if (view == app.adaptive.probed && app.state.max_iterations == view.max_iterations) return;
    const double now = now_seconds();
    if (now - app.adaptive.at < k_probe_seconds) return;
    ViewState probe = app.state;
    probe.max_iterations = probe_iterations(app.state.max_iterations);
    if (!app.adaptive.probe)
        app.adaptive.probe = std::make_unique<Renderer>(app.renderer->shader_source(), app.target,
                                                        RenderOutput::values);
    Renderer& values = *app.adaptive.probe;
    values.poll();
    values.prepare(probe);
    if (values.building()) return; // never wait for a compile in the frame loop
    if (use_perturbation(probe)) { // the probe needs a reference that long (update_reference)
        const auto& reference = app.renderer->reference();
        if (!reference || reference_fit(*reference, probe) != ReferenceFit::exact) return;
        values.set_reference(reference);
    }
    const int lines = std::min(k_probe_lines, std::max(1, height));
    const int columns = std::max(
        1, static_cast<int>(std::lround(lines * static_cast<double>(width) / std::max(1, height))));
    app.adaptive.at = now;
    auto adapted = probe_and_adapt(values, app.state, columns, lines);
    if (!adapted) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "adaptive iterations: %s",
                     adapted.error().message.c_str());
        app.adaptive.probed = app.state; // not again for this view
        return;
    }
    // A count that stays ends the probing until the view changes; one that moved is checked
    // by the next probe, which looks further.
    if (*adapted == app.state.max_iterations) app.adaptive.probed = app.state;
    app.state.max_iterations = *adapted;
}

// The two fixed precision lines of the overlay.
void precision_status(const App& app, OverlayInfo& info) {
    const auto& reference = app.renderer->reference();
    const bool automatic = app.state.slice_dim == 2 && app.state.precision == Precision::automatic;
    if (app.renderer->last_draw_mode() == DrawMode::float32) {
        info.precision = "precision: float";
        info.precision_detail =
            !automatic ? " "
            : k_have_double_float
                ? mj::format("float pairs below scale {:g}, perturbation below {:g}",
                             k_perturbation_scale, k_double_float_scale)
                : mj::format("perturbation below scale {:g}", k_perturbation_scale);
        if (algebra(app.state) != Algebra::none) {
            // Pairs of floats and perturbation are z^2 + c's only (core/perturbation.hpp).
            const bool deep = app.state.frame.scale < k_perturbation_scale;
            info.precision_detail = deep ? "no deep zoom for this formula: pixels below float"
                                         : "no deep zoom for this formula";
            info.precision_warning = deep;
        }
    } else if (app.renderer->last_draw_mode() == DrawMode::double_float) {
        info.precision = "precision: float pairs (~44 bits)";
        info.precision_detail =
            automatic ? mj::format("perturbation below scale {:g}", k_double_float_scale) : " ";
    } else if (app.renderer->last_draw_mode() == DrawMode::perturbation && reference) {
        const double seconds = reference->seconds;
        info.precision =
            mj::format("precision: perturbation, ref {} it, {}",
                       std::max(reference->primary_length, reference->critical_length) - 1,
                       seconds < 1.0 ? mj::format("{:.2g} ms", 1000.0 * seconds)
                                     : mj::format("{:.1f} s", seconds));
        info.precision_detail = reference->arithmetic;
    } else {
        info.precision = "precision: perturbation, waiting for reference";
        info.precision_detail = " ";
    }
    if (app.reference_job.running())
        info.precision_detail =
            mj::format("computing reference ... {:.1f} s", app.reference_job.running_seconds());
    if (too_deep_for_build(app.state)) {
        info.precision_detail = "too deep without MPFR: the view drifts off its coordinates";
        info.precision_warning = true;
    }
}

namespace {

// What the overlay or a command asked for; the window's size in pixels.
void run_requests(App& app, const OverlayRequests& requests, int width, int height) {
    if (requests.action == OverlayAction::open) open_file(app);
    if (!requests.example.empty()) show_view(app, load_example(requests.example), requests.example);
    run_views_request(app, requests.views);
    if (requests.action == OverlayAction::save) save_state(app);
    if (requests.action == OverlayAction::screenshot) screenshot(app);
    if (requests.action == OverlayAction::focus) autofocus(app);
    if (requests.action == OverlayAction::light) light_before_eye(app);
    if (requests.action == OverlayAction::carry_light) {
        app.carry_light = !app.carry_light;
        app.message = app.carry_light ? "the light rides in front of the eye (3D)"
                                      : "the light stays where it is";
    }
    if (requests.action == OverlayAction::pick_focus) {
        app.picking_focus = !app.picking_focus;
        set_fly(app, false); // the click needs the pointer
    }
    if (requests.cancel_mesh) app.mesh_export.cancel();
    if (requests.export_mesh)
        app.mesh_export.start(app.state, *requests.export_mesh, dated_file(app, ".stl"));
    if (requests.image_export.cancel) app.image_export.cancel();
    if (requests.image_export.start)
        app.image_export.start(app.state, width, height, *requests.image_export.start,
                               dated_file(app, ".png"));
#ifdef MJ_VIDEO_EXPORT
    if (requests.video_export.cancel) app.video_export.cancel();
    if (const auto& settings = requests.video_export.start) {
        std::string name, problem;
        if (const Path* path = export_path(app, name, problem)) {
            const bool frames = settings->png_frames || !video_libraries_linked();
            app.video_export.start(*path, *settings, width, height,
                                   dated_file(app, frames ? "-frames" : settings->container),
                                   app.renderer->shader_source(), app.target);
            if (!app.video_export.busy()) app.message = app.video_export.status();
        } else {
            report_error(app, "export video: " + problem);
        }
    }
#endif
    if (requests.dial) app.dials.start(*requests.dial);
    const NavigationSettings& navigation = app.settings.settings.navigation;
    if (requests.approach && *requests.approach != navigation.approach) toggle_approach(app);
    if (requests.upright && *requests.upright != navigation.upright) toggle_upright(app);
    run_actions(app, requests.actions);
    if (requests.settings_changed || requests.save_settings)
        apply_settings(app, requests.save_settings);
}

// A click on a choice in the console: one step of undo, and no line in the log, so that the list
// stays under the pointer; its mark shows the change.
void set_choice(App& app, std::string_view setting) {
    end_step(app);
    const ViewState before = app.state;
    if (const auto done = apply_setting(app.state, setting); !done)
        app.message = done.error().message;
    if (app.playback && app.playback->running && app.state != before) play_pause(app);
    end_step(app);
}

// A line entered in the console: its commands one after the other, up to the first error, as one
// step of undo.
void run_command_line(App& app, std::string_view line, int width, int height) {
    log_command(line);
    end_step(app);
    const ViewState before = app.state;
    for (const std::string& command : split_commands(line)) {
        OverlayRequests requests;
        Speeds speeds = app.controls.speeds();
        const bool done = run_command(command, app.state, speeds, app.controls.steering(),
                                      mesh_export_options(), requests);
        if (speeds != app.controls.speeds()) {
            set_speeds(app, speeds);
            apply_settings(app);
        }
        run_requests(app, requests, width, height);
        if (!done) break;
    }
    // A path that plays would overwrite it at once.
    if (app.playback && app.playback->running && app.state != before) play_pause(app);
    end_step(app);
}

} // namespace

SDL_AppResult SDL_AppIterate(void* appstate) {
    App& app = *static_cast<App*>(appstate);

    const Uint64 now_ns = SDL_GetTicksNS();
    const double dt = static_cast<double>(now_ns - app.last_frame_ns) * 1e-9;
    app.frame_ms = 0.9 * app.frame_ms + 0.1 * 1000.0 * dt;
    app.last_frame_ns = now_ns;
#ifdef __EMSCRIPTEN__
    if (const std::filesystem::path file = web::opened_file(); !file.empty())
        open_dropped(app, file);
    if (const std::filesystem::path file = web::look_file(); !file.empty())
        apply_look_file(app, file);
#endif

    if (app.playback) advance_playback(app, std::min(dt, 0.1));
    check_fly(app);
    if (!app.playback || !app.playback->running) {
        // The keys held, and the pad's buttons held in the last frame.
        ActionSet held = app.pad.held;
        held |= held_keys(app);
        const Movement moved = apply_held_actions(app.state, app.controls, held, std::min(dt, 0.1));
        if (moved == Movement::stopped)
            app.message = k_approach_message;
        else if (moved == Movement::free && app.message == k_approach_message)
            app.message.clear();
        // Jan's light grab: while its key (or his right button) is held, or after the command
        // "light carry", the light rides in front of the eye; it stays where it is after.
        if (has(held, Action::carry_light) || app.light_button || app.carry_light)
            light_before_eye(app);
        observe(app);
    }
    if (app.save_speeds_at > 0.0 && now_seconds() > app.save_speeds_at) apply_settings(app);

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
                app.history.absorb(app.state);
            }
        } else {
            app.renderer->reload_shaders();
            if (app.adaptive.probe) app.adaptive.probe->reload_shaders();
            watch_files(app); // includes may have changed
        }
    }
    app.renderer->poll();
    if (std::string error = app.renderer->error(); error != app.logged_shader_error) {
        if (!error.empty()) SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", error.c_str());
        app.logged_shader_error = std::move(error);
    }

    app.mesh_export.update(app.renderer->shader_source(), app.target);
    if (!app.playback || !app.playback->running) observe(app); // a file loaded again
    place_section(app.state);                                  // the divider follows the camera
    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(app.window, &width, &height);
    follow_focus(app, width, height);
    update_reference(app);
    update_iterations(app, width, height);
    app.history.absorb(app.state); // what mj adjusted is no step
    if (app.screenshot_waiting && !screenshot_needs_reference(app)) screenshot(app);
    update_resolution(app, dt);
    const bool changed = app.state != app.resolution.drawn;
    if (changed) app.resolution.changed = now_seconds();
    app.resolution.still = changed ? 0 : app.resolution.still + 1;
    const bool preview = app.state.slice_dim == 3 && app.resolution.still < k_preview_frames;
#ifdef MJ_VIDEO_EXPORT
    const bool exporting = app.image_export.busy() || app.video_export.busy();
#else
    const bool exporting = app.image_export.busy();
#endif
    app.accumulator->hold(exporting); // the GPU's time goes to the export
    app.accumulator->draw(*app.renderer, app.state, width, height, app.resolution.scale, preview,
                          app.resolution.slice);
    // The slice drawn ended where the next one starts, or at the top.
    app.resolution.drew = app.accumulator->drawn();
    const double drew_to = app.accumulator->progress() > 0.0 ? app.accumulator->progress() : 1.0;
    app.resolution.drew_from = drew_to - app.resolution.drew;
    if (app.resolution.drawn != app.state) app.resolution.drawn = app.state;
    // Variants a toggle away compile in the background, but only once the image is complete:
    // in a browser a big compile can still hold up the GPU process for a moment.
    if (app.accumulator->samples() >= Accumulator::k_max_samples && !exporting)
        app.renderer->prewarm(app.state);
    if (app.image_export.update(*app.renderer)) app.message = app.image_export.status();
#ifdef MJ_VIDEO_EXPORT
    if (app.video_export.update()) app.message = app.video_export.status();
#endif

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    OverlayRequests requests;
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
        info.gpu = app.gpu;
        float x = 0, y = 0;
        SDL_GetMouseState(&x, &y);
        const auto [u, v] = slice_coordinates(app.window, x, y);
        info.cursor = world_point(app.state.frame, u, v);
        // In 3D the point under the cursor is wherever its ray hits; not shown (yet).
        info.cursor_valid = app.state.slice_dim == 2 && !ImGui::GetIO().WantCaptureMouse;
        info.frame_ms = app.frame_ms;
        info.samples = app.accumulator->samples();
        info.sample_progress = app.accumulator->progress();
        info.resolution = app.resolution.scale;
        info.speeds = app.controls.speeds();
        precision_status(app, info);
        info.picked = app.picked;
        info.picking_focus = app.picking_focus;
        info.mesh_status = app.mesh_export.status();
        info.mesh_busy = app.mesh_export.busy();
        info.mesh_failed = app.mesh_export.failed();
        info.mesh_progress = app.mesh_export.progress();
        info.mesh_stage = app.mesh_export.stage();
        info.views = app.views_info;
        info.image_export = {width,
                             height,
                             app.image_export.busy(),
                             app.image_export.failed(),
                             app.image_export.progress(),
                             std::string(app.image_export.stage()),
                             app.image_export.status()};
#ifdef MJ_VIDEO_EXPORT
        VideoExportInfo& video = info.video_export;
        video.window_width = width;
        video.window_height = height;
        video.path = export_path(app, video.path_name, video.path_problem);
        video.busy = app.video_export.busy();
        video.failed = app.video_export.failed();
        video.progress = app.video_export.progress();
        video.stage = app.video_export.stage();
        video.frame = app.video_export.frame();
        video.frames = app.video_export.frames();
        video.seconds_left = app.video_export.seconds_left();
        video.encoder = app.video_export.encoder();
        video.status = app.video_export.status();
#endif
        draw_overlay(app.state, app.settings, info, app.focus_console, requests);
    }
    Steer steer;
    if (app.state.slice_dim == 3) steer.mode = app.controls.fly ? "fly" : "orbit";
    if (now_seconds() < app.speed_shown_until)
        steer.speed = mj::format("speed {:.2g}x", app.controls.speed_factor);
    if (const Dial* dial = app.dials.active())
        steer.dial = dial_text(*dial, app.state, app.controls.speeds());
    if (draw_view_buttons(app.overlay_visible, app.pad, steer)) app.dials.release();
    run_requests(app, requests, width, height);
    run_actions(app, app.pad.pressed);
    if (!requests.choice.empty()) set_choice(app, requests.choice);
    if (!requests.command.empty()) run_command_line(app, requests.command, width, height);
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    SDL_GL_SwapWindow(app.window);
    if (app.frame_log) {
        const double end =
            std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch())
                .count();
        SDL_Log("frame %.4f idle %.3f dt %.1f scale %.3f samples %d drew %d changed %d slice %.3f "
                "progress %.3f cost %.1f",
                end, now_seconds() - app.resolution.changed, 1000.0 * dt, app.resolution.scale,
                app.accumulator->samples(), app.resolution.drew > 0.0 ? 1 : 0, changed ? 1 : 0,
                app.resolution.drew, app.accumulator->progress(), 1000.0 * app.resolution.cost);
    }
    return SDL_APP_CONTINUE;
}

namespace {

// Everything the app made but SDL, the window and the GL context (which a hot-reload host
// keeps); the reference job's threads end with the App.
void close_app(App& app) {
    if (!app.gl) return;
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    app.mesh_export.shutdown(); // GL objects die while the context is alive
    app.image_export.shutdown();
#ifdef MJ_VIDEO_EXPORT
    app.video_export.shutdown(); // a code reload drops it, and its partial file
#endif
    app.accumulator.reset();
    app.renderer.reset();
}

} // namespace

void SDL_AppQuit(void* appstate, SDL_AppResult) {
    std::unique_ptr<App> app(static_cast<App*>(appstate));
    if (!app) return;
    if (app->save_speeds_at > 0.0) apply_settings(*app);
    close_app(*app);
    if (app->gl) SDL_GL_DestroyContext(app->gl);
    if (app->window) SDL_DestroyWindow(app->window);
}

#ifdef MJ_HOT_RELOAD
// --- hot reload: the module's side (app/hot_reload.hpp) ----------------------------------------
namespace {

std::string hot_saved;          // what unload returned, until this module is unloaded
std::uint32_t hot_seen = 0;     // the host's last message shown
constexpr int k_hot_format = 1; // of the saved text; a module that does not know it starts afresh

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

// What survives a reload, as JSON: the view, the state file and how it relates to the view,
// the message, the overlay, flying, what + and - made of the speeds, the dials, the undo steps,
// the navigation aids, the open path and where it is, the file dialogs' event types, and ImGui's
// window sizes. The settings come from their file again.
std::string save_app(const App& app) {
    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    const auto text = [&](const char* key, std::string_view value) {
        yyjson_mut_obj_add_strncpy(doc, root, key, value.data(), value.size());
    };
    yyjson_mut_obj_add_int(doc, root, "format", k_hot_format);
    text("state_path", utf8(app.state_path));
    text("state", to_json(app.state));
    text("file_state", to_json(app.file_state));
    text("state_error", app.state_error);
    yyjson_mut_obj_add_bool(doc, root, "conflict", app.conflict);
    text("message", app.message);
    yyjson_mut_obj_add_bool(doc, root, "overlay", app.overlay_visible);
    yyjson_mut_obj_add_bool(doc, root, "mouse_look", app.controls.fly);
    yyjson_mut_obj_add_real(doc, root, "speed_factor", app.controls.speed_factor);
    yyjson_mut_obj_add_bool(doc, root, "carry_light", app.carry_light);
    const auto list = [&](const char* key, const std::vector<std::string>& values) {
        yyjson_mut_val* array = yyjson_mut_obj_add_arr(doc, root, key);
        for (const std::string& v : values)
            yyjson_mut_arr_add_strncpy(doc, array, v.data(), v.size());
    };
    std::vector<std::string> dials; // as the commands that start them
    for (const Dial& dial : app.dials.all()) dials.push_back(dial_command(dial));
    list("dials", dials);
    yyjson_mut_obj_add_bool(doc, root, "dial_active", app.dials.active() != nullptr);
    list("undo", app.history.save());
    yyjson_mut_obj_add_bool(doc, root, "approach", app.controls.approach);
    yyjson_mut_obj_add_bool(doc, root, "upright", app.controls.upright);
    yyjson_mut_obj_add_uint(doc, root, "open_event", app.open_event);
    yyjson_mut_obj_add_uint(doc, root, "look_event", app.look_event);
    yyjson_mut_obj_add_uint(doc, root, "save_view_event", app.save_view_event);
    if (app.playback) {
        text("path_file", utf8(app.playback->file));
        yyjson_mut_obj_add_real(doc, root, "path_time", app.playback->time);
        yyjson_mut_obj_add_bool(doc, root, "path_running", app.playback->running);
        text("path_before", to_json(app.playback->before));
    }
    size_t ini_size = 0;
    const char* ini = ImGui::SaveIniSettingsToMemory(&ini_size);
    text("imgui", {ini, ini_size});
    size_t size = 0;
    char* json = yyjson_mut_write(doc, 0, &size);
    std::string saved = json ? std::string(json, size) : std::string();
    std::free(json);
    yyjson_mut_doc_free(doc);
    return saved;
}

// The other half: `app` has just started from the command line, as on the first load.
void restore_app(App& app, std::string_view saved) {
    const std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
        yyjson_read(saved.data(), saved.size(), 0), yyjson_doc_free);
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    if (yyjson_get_int(yyjson_obj_get(root, "format")) != k_hot_format) {
        app.message = "the old code's state was not understood: started afresh";
        return;
    }
    const auto value = [&](const char* key) { return yyjson_obj_get(root, key); };
    const auto text = [&](const char* key) {
        yyjson_val* v = value(key);
        return yyjson_is_str(v) ? std::string(yyjson_get_str(v), yyjson_get_len(v)) : std::string();
    };
    const auto view = [&](const char* key) {
        ViewState state;
        if (auto applied = apply_json(state, text(key)); !applied)
            throw std::runtime_error(mj::format("saved {}: {}", key, applied.error().message));
        return state;
    };
    close_path(app); // one the command line opened
    app.state_path = utf8_path(text("state_path"));
    app.state = view("state");
    app.file_state = view("file_state");
    app.state_error = text("state_error");
    app.conflict = yyjson_get_bool(value("conflict"));
    app.message = text("message");
    app.overlay_visible = yyjson_get_bool(value("overlay"));
    // Older code saved none of the following.
    if (yyjson_val* v = value("speed_factor"); yyjson_is_real(v))
        app.controls.speed_factor = yyjson_get_real(v);
    app.carry_light = yyjson_get_bool(value("carry_light"));
    const auto list = [&](const char* key) {
        std::vector<std::string> values;
        yyjson_val* array = value(key);
        for (size_t i = 0; i < yyjson_arr_size(array); ++i)
            if (yyjson_val* v = yyjson_arr_get(array, i); yyjson_is_str(v))
                values.emplace_back(yyjson_get_str(v), yyjson_get_len(v));
        return values;
    };
    const std::vector<std::string> dials = list("dials");
    for (size_t i = dials.size(); i-- > 0;) { // the latest last, which is then the active one
        ViewState scratch = app.state;
        scratch.slice_dim = 3; // for an eye dial
        Speeds speeds;
        const size_t space = dials[i].find(' ');
        if (space == std::string::npos) continue;
        const std::string_view command = dials[i];
        if (auto dial = run_view_command(scratch, speeds, {}, command.substr(0, space),
                                         command.substr(space)))
            if (dial->dial) app.dials.start(*dial->dial);
    }
    if (!yyjson_get_bool(value("dial_active"))) app.dials.release();
    // As the settings file says, unless saving them failed (a broken file is not saved over);
    // code from before them saved neither.
    NavigationSettings& navigation = app.settings.settings.navigation;
    if (yyjson_val* v = value("approach"); yyjson_is_bool(v))
        app.controls.approach = navigation.approach = yyjson_get_bool(v);
    if (yyjson_val* v = value("upright"); yyjson_is_bool(v))
        app.controls.upright = navigation.upright = yyjson_get_bool(v);
    app.open_event = static_cast<Uint32>(yyjson_get_uint(value("open_event")));
    // Older code saved none of these: registered now.
    app.look_event = static_cast<Uint32>(yyjson_get_uint(value("look_event")));
    app.save_view_event = static_cast<Uint32>(yyjson_get_uint(value("save_view_event")));
    register_view_events(app);
    if (const std::string file = text("path_file"); !file.empty()) {
        open_path(app, utf8_path(file));
        if (app.playback) {
            app.playback->time = std::clamp(yyjson_get_real(value("path_time")),
                                            app.playback->path.start(), app.playback->path.end());
            app.playback->running = yyjson_get_bool(value("path_running"));
            app.playback->before = view("path_before");
        }
    }
    watch_files(app);
    app.history.restore(list("undo"), app.state);
    if (yyjson_get_bool(value("mouse_look"))) set_fly(app, true);
    const std::string ini = text("imgui");
    ImGui::LoadIniSettingsFromMemory(ini.data(), ini.size());
}

// After a failed init: whatever it left behind that points into this module.
void hot_clean_up() {
    if (ImGui::GetCurrentContext()) {
        if (ImGui::GetIO().BackendRendererUserData) ImGui_ImplOpenGL3_Shutdown();
        if (ImGui::GetIO().BackendPlatformUserData) ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
    }
    uninstall_console_log();
}

SDL_AppResult hot_init(void** appstate, MjHost* host, const char* saved, std::size_t size) {
    hot_host = host;
    hot_reloading = size > 0;
    hot_error.clear();
    *appstate = nullptr;
    SDL_AppResult result = SDL_APP_FAILURE;
    try {
        result = SDL_AppInit(appstate, host->argc, host->argv);
        if (result == SDL_APP_CONTINUE && hot_reloading)
            restore_app(*static_cast<App*>(*appstate), {saved, size});
    } catch (const std::exception& e) {
        hot_error = e.what();
        result = SDL_APP_FAILURE;
    } catch (...) {
        hot_error = "unknown exception";
        result = SDL_APP_FAILURE;
    }
    if (result != SDL_APP_CONTINUE) {
        if (std::unique_ptr<App> app{static_cast<App*>(std::exchange(*appstate, nullptr))})
            close_app(*app);
        hot_clean_up();
        if (hot_error.empty()) hot_error = "init failed";
    }
    return result;
}

SDL_AppResult hot_iterate(void* appstate) {
    if (hot_host->message && hot_host->message_serial != hot_seen) {
        hot_seen = hot_host->message_serial;
        static_cast<App*>(appstate)->message = hot_host->message;
    }
    return SDL_AppIterate(appstate);
}

void hot_quit(void* appstate, SDL_AppResult) {
    if (std::unique_ptr<App> app{static_cast<App*>(appstate)}) close_app(*app);
    uninstall_console_log();
}

const char* hot_unload(void* appstate, std::size_t* size) {
    std::unique_ptr<App> app(static_cast<App*>(appstate));
    hot_saved = save_app(*app);
    close_app(*app);
    app.reset(); // joins the reference job's threads
    uninstall_console_log();
    *size = hot_saved.size();
    return hot_saved.c_str();
}

const char* hot_last_error() {
    return hot_error.c_str();
}

} // namespace

extern "C" MJ_HOT_RELOAD_EXPORT const MjModule* mj_hot_reload_module() {
    static constexpr MjModule module{MJ_HOT_RELOAD_VERSION, hot_init, hot_iterate,
                                     SDL_AppEvent,          hot_quit, hot_unload,
                                     hot_last_error};
    return &module;
}
#endif
