#pragma once

// Animation paths: keyframes of ViewState over time, and the state at any time between them.
// A path file is JSON:
//
//   {"schema": 1, "fps": 30, "base": "start.json",
//    "keys": [
//      {"t": 0},
//      {"t": 6, "rotate": [[0, 3, 90]], "ease": "in_out"},
//      {"t": 10, "move": [0, 0, 0, 0.4]},
//      {"t": 16, "zoom": 1000, "state": {"iterations": 2000}}]}
//
// Each key starts from the previous key's state (the first from `base`, a state file relative
// to the path file, or the defaults), then applies, in this order:
//   state    any partial state, as in a state file
//   rotate   [[i, j, degrees], ...]: rotations in the frame's local planes, in order
//   move     [a, b, c, d]: translate along the local axes, in world units
//   zoom     magnification: scale divided by this
// Between two keys: scale is interpolated geometrically (constant zoom speed); the origin moves
// in proportion to the change of scale when the scale changes, so a zoom towards a point keeps
// it in place on screen, else linearly; axes follow the shortest rotation to the key's axes,
// followed by the key's own `rotate` angles growing linearly (so 360 degrees work); other
// numbers are linear, integers rounded, enumerations and booleans switch at the key.
// `ease` (linear | in | out | in_out) shapes the time of the segment that ends at the key.

#include "core/state.hpp"

#include <filesystem>
#include <string_view>
#include <vector>

namespace mj {

enum class Ease { linear, in, out, in_out };

struct PlaneRotation {
    int i = 0, j = 1;
    double radians = 0.0;
};

struct Keyframe {
    double time = 0.0;
    ViewState state;              // the state at this key
    Mat4 axes_before_rotations{}; // state.frame.axes without this key's `rotate`
    std::vector<PlaneRotation> rotations;
    Ease ease = Ease::linear;
};

struct Path {
    double fps = 30.0;
    std::vector<Keyframe> keys; // at least one, times strictly increasing

    double start() const { return keys.front().time; }
    double end() const { return keys.back().time; }
    // Frames at start() + k / fps for k = 0 .. frame_count() - 1, the last at or before end().
    int frame_count() const;
    double frame_time(int frame) const { return start() + frame / fps; }
};

// `directory` resolves "base". Unknown keys and invalid values are errors.
Result<Path> parse_path(std::string_view json, const std::filesystem::path& directory);
Result<Path> load_path_file(const std::filesystem::path& file);

// Append `state` as a key `seconds` after the last one (in_out eased), creating the file with
// it as the first key at t = 0 if there is none. Returns the new key's time. (The viewer's K.)
Result<double> append_keyframe(const std::filesystem::path& file, const ViewState& state,
                               double seconds = 3.0);

// The state at `time`, clamped to the path's range.
ViewState state_at(const Path& path, double time);

// Interpolation between two states at s in [0, 1] (after easing), as described above;
// `rotations` are the end key's relative rotations, applied with angles scaled by s.
ViewState interpolate(const ViewState& a, const ViewState& b, const Mat4& b_axes_before_rotations,
                      const std::vector<PlaneRotation>& rotations, double s);

} // namespace mj
