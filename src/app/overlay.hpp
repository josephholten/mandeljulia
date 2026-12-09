#pragma once

// The overlay: a fixed strip along the right edge (no floating windows). Shows the state
// file and its status, the values that differ from the defaults, the 4D cursor and timings;
// allows a few simple edits, which stay in memory until saved.

#include "core/state.hpp"

#include <SDL3/SDL_events.h>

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
    int samples = 1;         // accumulated samples per pixel
    double resolution = 1.0; // fraction of the window's pixels per axis
    double move_speed = 0.0;
    std::string gpu;              // the renderer's name
    std::string shader_source;    // directory or "built in"
    std::string precision;        // one line, e.g. "precision: perturbation, ref 1234 it, 0.4 s"
    std::string precision_detail; // one line: arithmetic, progress or a warning
    bool precision_warning = false;
};

// What a button asked for (the web build has buttons for what keys do natively).
enum class OverlayAction { none, save, screenshot };

// Returns true if the user edited `state`. With `action`, shows the buttons and reports a
// click there.
bool draw_overlay(ViewState& state, const OverlayInfo& info, OverlayAction* action = nullptr);

// On-screen controls for touch screens: buttons standing in for the navigation keys.
struct TouchPad {
    bool visible = false;
    std::vector<SDL_Scancode> held;      // movement buttons held down this frame
    std::vector<SDL_KeyboardEvent> keys; // other buttons pressed (and repeating) this frame
};

// The buttons in the top left corner, always shown: the overlay and the pad on or off; then
// the pad, if it is on.
void draw_view_buttons(bool& overlay_visible, TouchPad& pad);

// Whether window point (x, y) was on the overlay or a button in the last frame, so that a
// touch there is not also a drag of the view.
bool ui_contains(float x, float y);

} // namespace mj
