#pragma once

// The state's fields by name, for the console and the dials: every dotted path, the short names
// that stand for one, and the fields that hold one number.

#include "core/state.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mj {

// Every field and object as a dotted path, sorted.
const std::vector<std::string>& field_paths();

// The path that `name` means: itself, or the only path ending in ".name" ("fov" for
// "raymarch.fov"). Ambiguous names are an error that lists the candidates.
Result<std::string> resolve_field(std::string_view name);

// A field with a single value, as a number: booleans are 0 and 1, enumerations count their names.
struct NumberField {
    enum class Kind { real, integer, boolean, choice };
    Kind kind = Kind::real;
    double value = 0.0;
    double min = 0.0, max = 0.0;               // may be infinite
    std::span<const std::string_view> names{}; // choice
};
// Nothing for an unknown path, an object, a vector, a colour or a text.
std::optional<NumberField> number_field(const ViewState& state, std::string_view path);
// Integers are rounded. The value must be in the field's range.
Result<void> set_number_field(ViewState& state, std::string_view path, double value);
// Its value as set takes it: "0.005", "true", "distance".
std::string number_text(const NumberField& field);
// Any field's value on one line as set takes it: also "[0, 1, -2, 0]". Empty for an unknown path.
std::string value_text(const ViewState& state, std::string_view path);

// Whether the path is an object with fields of its own ("raymarch").
bool is_group(std::string_view path);
// The name a command means in this view. "palette" alone is surface.palette in 3D, where the group
// of that name, the 2D colouring, does nothing; every other name stays.
std::string_view name_in_view(const ViewState& state, std::string_view name);

} // namespace mj
