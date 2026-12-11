#pragma once

// Adaptive iterations (`iterations_mode: adaptive`, 2D slices of z^2 + c only): the viewer
// sets `iterations` itself from what the view shows, instead of keeping the state's count.
//
// A probe draws the view small with probe_iterations(n) and records each pixel's escape count.
// The count kept is the one below which all but k_adaptive_share of the probe's pixels escape,
// times k_adaptive_margin: pixels drawn as inside that would still escape at a higher count
// are then rarer than that share. If too many pixels escape in the upper half of the probe's
// range, the probe was too short: the count goes up to the probe's and the next probe looks
// four times further. The count drops only when it is more than twice what is needed, so it
// does not flicker between probes, and stays when next to nothing escapes in the probe.
//
// Only the viewer adapts. The count it arrives at is the state's `iterations`, so a saved
// state, a screenshot's metadata and mjrender reproduce the image it showed.

#include "core/state.hpp"

#include <vector>

namespace mj {

inline constexpr double k_adaptive_share = 1e-3; // of the pixels may escape beyond the count
inline constexpr double k_adaptive_margin = 1.25;
inline constexpr int k_adaptive_min = 100;
inline constexpr int k_adaptive_max = 1'000'000;
inline constexpr int k_adaptive_probe_factor = 4;

// Whether `state` adapts its iterations: iterations_mode adaptive, a 2D slice of z^2 + c
// (power 2; k_adaptive_share was measured on it).
bool adapts_iterations(const ViewState& state);

// The iteration limit of a probe for a view drawn with `iterations`.
int probe_iterations(int iterations);

struct IterationProbe {
    int limit = 0;            // the probe's iteration limit
    int pixels = 0;           // pixels drawn
    std::vector<int> escapes; // the escape counts of those that escaped
};

// The count to draw with next, given the current one and a probe made with
// probe_iterations(current).
int adapted_iterations(int current, const IterationProbe& probe);

// Rounds up to two significant digits (a count that reads well and changes in steps).
int round_up_count(double count);

} // namespace mj
