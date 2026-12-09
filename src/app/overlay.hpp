#pragma once

// The overlay: a fixed strip along the right edge (no floating windows). Shows the state
// file and its status, the values that differ from the defaults, the 4D cursor and timings;
// allows a few simple edits, which stay in memory until saved.

#include "core/state.hpp"

#include <string>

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
    int samples = 1; // accumulated samples per pixel
    double move_speed = 0.0;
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

} // namespace mj
