#include "core/undo.hpp"

namespace mj {

void UndoHistory::observe(const ViewState& state, double now, bool holding) {
    if (!current_) current_ = state;
    // Letting go ends a drag's step at once.
    const bool rested = held_ ? !holding : !holding && now - changed_ > k_pause;
    if (state != *current_) {
        if (!open_) {
            before_.push_back(std::move(*current_));
            if (before_.size() > k_max_steps) before_.pop_front();
        }
        current_ = state;
        open_ = true;
        changed_ = now;
        // The last motion of a drag may arrive together with the release.
        if (held_ && !holding) open_ = false;
    } else if (rested) {
        open_ = false;
    }
    held_ = holding;
}

void UndoHistory::absorb(const ViewState& state) {
    if (!current_ || *current_ != state) current_ = state;
}

std::optional<ViewState> UndoHistory::undo() {
    // A drag there and back is a step without a difference.
    while (!before_.empty() && current_ && before_.back() == *current_) before_.pop_back();
    if (before_.empty()) return std::nullopt;
    current_ = std::move(before_.back());
    before_.pop_back();
    open_ = false;
    return current_;
}

std::vector<std::string> UndoHistory::save() const {
    std::vector<std::string> steps;
    for (const ViewState& state : before_) steps.push_back(to_json(state));
    return steps;
}

void UndoHistory::restore(const std::vector<std::string>& steps, const ViewState& state) {
    before_.clear();
    for (const std::string& text : steps) {
        ViewState step;
        if (apply_json(step, text)) before_.push_back(std::move(step));
    }
    current_ = state;
    open_ = held_ = false;
}

} // namespace mj
