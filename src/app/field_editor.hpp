#pragma once

// The overlay's "fields" tab: a widget for every field of the state, generated from the
// field descriptions (core/state_fields.hpp) as the JSON reader and writer are, so a new
// field appears here without UI work. Numbers get sliders over their bounds (logarithmic
// where the bounds span decades) or drags, small integer ranges, booleans and enumerations
// combos or checkboxes, colours and 4-vectors drags, objects collapsible trees. Fields that
// differ from the defaults are highlighted; a right click resets one.

#include "core/state.hpp"

#include <string_view>

namespace mj {

// Only fields whose dotted path contains `filter` (case-insensitive), and objects holding
// such fields. Returns true if the user edited `state`.
bool edit_all_fields(ViewState& state, std::string_view filter);

} // namespace mj
