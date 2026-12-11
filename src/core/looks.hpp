#pragma once

// Looks: partial states applied onto the view that is shown, not onto the defaults (DESIGN.md,
// "UI: state files first"). A look is a state file without a frame, such as Jan's material
// presets in looks/ (built in: embedded_looks()); it changes the fields it names and keeps the
// rest, the view first of all.
//
// Any state also splits into its view, where it looks from (the slice and the frame), and its
// look, everything else. Saved views (core/view_store.hpp) are applied as either or both, as
// Jan's bookmarks were: "go to" takes the view and keeps the look, "apply look" (his "apply
// settings only") the other way round.

#include "core/state.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace mj {

enum class StatePart {
    all,  // every field
    view, // the slice and the frame
    look, // everything but the slice and the frame
};

// Applies `part` of the fields `json` names onto `state`; the fields it does not name, and with
// view or look the other part, stay as they are. On error `state` is left unchanged.
Result<void> apply_state_part(ViewState& state, std::string_view json, StatePart part);
// Copies `part` of `from` into `state`.
void take_part(ViewState& state, const ViewState& from, StatePart part);
// Whether `json` is a look: an object without a frame. False if it is not a JSON object.
bool is_look(std::string_view json);

// The text of a built-in look by name ("gold"), and how menus name it ("Gold", "Brushed metal").
std::optional<std::string_view> look_json(std::string_view name);
std::string look_title(std::string_view name);
// The state text of a file: a state file's, or the one a PNG from mj or mjrender carries.
Result<std::string> read_state_text(const std::filesystem::path& file);

} // namespace mj
