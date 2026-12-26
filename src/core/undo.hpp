#pragma once

// Undo for the view: the states before each change, watched rather than reported. Whatever
// changes the state (a drag, a held key, a slider, a command), the viewer shows it here once a
// frame; changes that follow each other are one step until the view rests.

#include "core/state.hpp"

#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace mj {

class UndoHistory {
public:
    static constexpr size_t k_max_steps = 100;
    // A pause this long (seconds) ends a gesture made of single events: wheel steps, key taps.
    static constexpr double k_pause = 0.5;

    // The state after everything the user did so far. `holding`: a button or key that steers is
    // down, so that a pause within a drag does not split it.
    void observe(const ViewState& state, double now, bool holding);
    // The next change starts a new step.
    void end_gesture() { open_ = false; }
    // A change that is no step of its own: what mj adjusts by itself, a path playing.
    void absorb(const ViewState& state);
    // The state before the last step, or nothing. Observe first.
    std::optional<ViewState> undo();

    size_t steps() const { return before_.size(); }

    // For hot reload: the steps as states, oldest first.
    std::vector<std::string> save() const;
    // Text that does not parse is left out.
    void restore(const std::vector<std::string>& steps, const ViewState& state);

private:
    std::deque<ViewState> before_;
    std::optional<ViewState> current_; // as last seen
    bool open_ = false;                // the last step still grows
    bool held_ = false;
    double changed_ = 0.0;
};

} // namespace mj
