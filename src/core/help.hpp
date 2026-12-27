#pragma once

// The console's help, as rows that a user interface can draw and make clickable, or as text. It
// has levels, each naming the next:
//
//   help                       every command, one line each
//   help COMMAND               its forms and examples
//   help set                   the groups of settings and the single ones
//   help set GROUP             the group's settings: value, choices or range, what it does
//   help set FIELD             one field in full
//   help NAME                  the same for a field or group, where no command has that name
//   help WORDS                 what mentions all of them
//
// The words come from core/field_catalogue.hpp for the settings and from the table in help.cpp for
// the commands.

#include "core/state.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mj {

struct Speeds; // core/dial.hpp

struct HelpRow {
    enum class Kind {
        text,    // `text` alone
        heading, // `name` and what it is
        entry,   // a command or a group: `name` and what it does, on one line
        choice,  // a value of `setting`: `name` and what it does; `current` if it has it
        field,   // `name` = `value`, `range`, and below what it does
        example, // `text`, a command as it would be typed
    };
    Kind kind = Kind::text;
    std::string name;
    std::string value, range; // field
    std::string text;
    std::string note;     // why it makes no difference in this view, or empty
    bool changed = false; // not the default
    std::string command;  // what a click on the row runs; empty: nothing
    std::string setting;  // choice: the field's path, to see later whether it is still current
    bool current = false; // choice

    bool operator==(const HelpRow&) const = default;
};

// A row as text, more than one line for a field.
std::string help_text(const HelpRow& row);
std::string help_text(std::span<const HelpRow> rows);

// The names of the commands, sorted, and one of them in one line (empty: no command).
std::span<const std::string_view> command_names();
std::string_view command_summary(std::string_view name);

// "help TOPIC". An error if nothing mentions the topic.
Result<std::vector<HelpRow>> help(std::string_view topic, const ViewState& state,
                                  const Speeds& speeds);
// "help set" ("" for `path`), the list of a group or a field in full; `path` is a full path,
// "speed" or a speed.
std::vector<HelpRow> settings_help(std::string_view path, const ViewState& state,
                                   const Speeds& speeds);

// What starting a dial on a field shows: the choices of an enumeration or switch, the present one
// marked, or one line with a number's value and useful range.
std::vector<HelpRow> dial_help(std::string_view path, const ViewState& state);

// The choices of an enumeration or switch, or its range, "0 to 0.05 world units", or its form.
std::string range_text(std::string_view path);

} // namespace mj
