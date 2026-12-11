#pragma once

// The overlay: one panel with tabs, a strip along the right edge of a landscape window and a
// drop-down from the top of a portrait one (phones), resizable at its free edge; no floating
// windows. Above the tabs: the state file, its status and errors, save and screenshot, the
// examples and the looks. Tabs:
//   quick    2D/3D, Mandelbrot/Julia, the 4D offset, rotations and views, saved views, the
//            common look settings, section mode and the divider, status
//   fields   every field of the state (app/field_editor.hpp), with a filter
//   console  commands in mjrender's --set syntax and the log (app/console.hpp)
//   settings key and mouse bindings, presets, sensitivity (app/settings_overlay.hpp)
//   help     keys (from the bindings), the non-default fields, credits and licences
// Edits of the state stay in memory until saved; edits of the settings are saved at once.

#include "app/bindings.hpp"
#include "app/export_overlay.hpp"
#include "app/mesh_export.hpp"
#include "app/user_settings.hpp"
#include "app/views_overlay.hpp"
#include "core/state.hpp"
#ifdef MJ_VIDEO_EXPORT
#include "app/video_overlay.hpp"
#endif

#include <optional>
#include <string>
#include <vector>

namespace mj {

struct OverlayInfo {
    std::string state_path; // empty: no file
    bool dirty = false;     // in-memory edits not saved
    bool conflict = false;  // file changed on disk while dirty
    std::string state_error;
    std::string shader_error;
    std::string message; // e.g. where a screenshot went
    bool shaders_building = false;
    double shader_build_seconds = 0.0;
    Vec4 cursor{};
    bool cursor_valid = false;
    double frame_ms = 0.0;
    int samples = 1;              // accumulated samples per pixel
    double sample_progress = 0.0; // of the next sample, drawn in slices over several frames
    double resolution = 1.0;      // fraction of the window's pixels per axis
    double move_speed = 0.0;
    std::string gpu;              // the renderer's name
    std::string shader_source;    // directory or "built in"
    std::string precision;        // one line, e.g. "precision: perturbation, ref 1234 it, 0.4 s"
    std::string precision_detail; // one line: arithmetic, progress or a warning
    bool precision_warning = false;
    std::optional<Point4> picked; // the last click or tap on a 2D view
    bool picking_focus = false;   // the next click on the view sets lens.focus_point
    std::string mesh_status;      // the mesh export's line
    bool mesh_busy = false, mesh_failed = false;
    double mesh_progress = 0.0; // while busy: 0 to 1, in mesh_stage
    std::string mesh_stage;
    ViewsInfo views; // the saved views (app/views_overlay.hpp)
    ImageExportInfo image_export;
#ifdef MJ_VIDEO_EXPORT
    VideoExportInfo video_export;
#endif
};

// What a button asked for (the web build has no keys for these: browsers keep F12); focus
// is the autofocus of the F key, pick_focus arms (or disarms) the next click on the view to
// set the autofocus point.
enum class OverlayAction { none, open, save, screenshot, focus, pick_focus };

struct OverlayRequests {
    OverlayAction action = OverlayAction::none;
    ActionSet actions; // buttons standing in for keys (rotations, views)
    std::optional<MeshExportOptions> export_mesh;
    bool cancel_mesh = false;
    ImageExportRequest image_export;
#ifdef MJ_VIDEO_EXPORT
    VideoExportRequest video_export;
#endif
    std::string example;           // a built-in example state to show
    bool settings_changed = false; // the settings tab changed `settings`: apply and save
    bool save_settings = false;    // save them even over a file that did not load
    ViewsRequest views;            // a look or a saved view (app/views_overlay.hpp)
};

// Returns true if the user edited `state`. The settings tab edits `settings` and starts
// captures of keys in it.
bool draw_overlay(ViewState& state, UserSettings& settings, const OverlayInfo& info,
                  OverlayRequests& requests);

// On-screen controls for touch screens: buttons standing in for the navigation keys.
struct TouchPad {
    bool visible = false;
    ActionSet held;    // movement buttons held down this frame
    ActionSet pressed; // other buttons pressed (and repeating) this frame
};

// The buttons in the top left corner, always shown: the overlay and the pad on or off; then
// the pad, if it is on.
void draw_view_buttons(bool& overlay_visible, TouchPad& pad);

// Whether window point (x, y) was on the overlay or a button in the last frame, so that a
// touch there is not also a drag of the view.
bool ui_contains(float x, float y);

} // namespace mj
