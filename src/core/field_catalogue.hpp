#pragma once

// What every field and group of the state does to the picture, in words, and for numbers the range
// worth trying: for the console's help and completion, the dials' steps and the overlay's
// tooltips. The catalogue is a table without any user interface; the fields themselves, their
// names, limits and values are core/state_fields.hpp's and core/fields.hpp's. A new field needs an
// entry here, in the order of the descriptions (tests/unit/help_test.cpp checks that).

#include "core/state.hpp"

#include <span>
#include <string>
#include <string_view>

namespace mj {

// Where a number makes a difference one can see, inside its limits, which are often far wider.
// With `logarithmic` (min > 0) a slider or dial goes by ratios. min == max: no number.
struct UsefulRange {
    double min = 0.0, max = 0.0;
    bool logarithmic = false;
};

struct FieldInfo {
    std::string_view path;    // "raymarch.march", or a group, "raymarch"
    std::string_view summary; // one line, without a full stop
    UsefulRange useful{};     // numbers and integers
    std::string_view unit{};  // "degrees"
    // When the field makes a difference, beyond its group's own condition; empty: always. Terms
    // PATH=VALUE|VALUE or PATH!=VALUE|VALUE, all of which must hold, and " or " between
    // alternatives: "surface.color_mode=palette|ghost or material.mode=glass".
    std::string_view when{};
    std::string_view detail{};                    // more, in full sentences
    std::span<const std::string_view> meanings{}; // enumerations: of each choice, in order
    std::string_view example{};                   // a value to try; empty: help makes one up
};

// Every field and group, each group before its fields, in the order of the descriptions.
std::span<const FieldInfo> field_catalogue();
// Null for a path that is no field or group.
const FieldInfo* field_info(std::string_view path);

// Whether the field makes a difference in this view: its condition and its groups' hold.
bool field_applies(const ViewState& state, std::string_view path);
// Those conditions in words, "3D; raymarch.shadows=true"; empty: always. With `state`, only those
// that do not hold there; with `own`, without the groups'.
std::string field_condition(std::string_view path, const ViewState* state = nullptr,
                            bool own = false);

// The speeds of the keys, set as fields are ("set speed.move=2") but settings of the viewer:
// "speed", "speed.move" and "speed.turn". Not in field_catalogue().
const FieldInfo* speed_info(std::string_view name);

} // namespace mj
