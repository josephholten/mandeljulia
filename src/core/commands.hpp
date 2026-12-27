#pragma once

// The console's commands on the view, apart from any user interface (app/console.cpp adds those
// that save, export or log). Every command is NAME=VALUE pairs; a name without a value makes the
// wheel control it (core/dial.hpp).
//
//   center c=-0.7436+0.1318i scale=1e-6   puts that point in the middle, without turning;
//                                         what is left out stays. Also += and -=
//   eye z0=0 c=-2                         the same translation, placing the 3D camera; `scale`
//                                         moves the centre along the view instead
//   look c=1 [up=...] [hidden=...]        faces a direction; what is left out is 0
//   look at c=-0.75                       turns to a point, which becomes the centre; the eye
//                                         stays, what is left out is the centre's
//   turn yaw=90 pitch=-5                  degrees, in the order written; positive is right, up,
//                                         and the E key's roll. Also roll, yaw4, pitch4, roll4
//   mandelbrot, julia [c=...]             the flat pictures (z0 = 0, c = const.); view only
//   cut                                   3D: a cut that faces the viewer, the wheel on its depth
//   cut depth=0.7                         that cut at an exact depth; also += -= *= /=
//   cut z0.im=0, cut z0.im                a fixed cut there, the view turned to face it; without a
//                                         value the wheel moves it. Also += and -=
//   cut mandelbrot                        the Mandelbrot set as the cut face; sets the view too
//   cut flip, cut off                     keeps the other side; no cut
//   where                                 the view as commands that bring it back
//   set KEY=VALUE, set KEY VALUE          a field, as mjrender --set takes it, or speed.move,
//                                         speed.turn; numbers also take += -= *= /=
//                                         set GROUP lists the group's fields, set alone the groups
//   get [KEY], reset KEY, reset all, reset speed
//
// "palette" alone means surface.palette in 3D, and in 2D the group of that name (name_in_view).
//
// The names of the coordinates depend on the formula (core/coordinates.hpp), and their values keep
// every digit typed. A direction for `up` or `hidden` (axes 1 and 3) is an axis, up=z0.im or
// up=-c.re, or has its own components, up.z0=1+2i up.c=i; it need not be perpendicular to the
// rest. Without them the axes are looking_toward's (core/so4.hpp).

#include "core/dial.hpp"
#include "core/help.hpp"
#include "core/navigation.hpp"
#include "core/state.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mj {

enum class Assign { none, set, add, subtract, multiply, divide };

struct Assignment {
    std::string name;
    Assign op = Assign::none; // none: a name alone
    std::string value;
    bool operator==(const Assignment&) const = default;
};
// "c = -0.7 + 0.1i scale*=2 fov": spaces may stand around the operators and within a sum.
Result<std::vector<Assignment>> parse_assignments(std::string_view text);

// A line's commands: separated by ; or line breaks, but not within quotes.
std::vector<std::string> split_commands(std::string_view line);

struct CommandResult {
    std::string output;        // lines to show, may be empty
    std::vector<HelpRow> rows; // after the output: a list of settings, or what a dial changes
    std::optional<Dial> dial;  // the command named a value for the wheel
    bool copy = false;         // `where`: the output is for the clipboard too
};

bool is_view_command(std::string_view verb);
// Runs one of the commands above. On an error nothing has changed.
Result<CommandResult> run_view_command(ViewState& state, Speeds& speeds, const Steering& steering,
                                       std::string_view verb, std::string_view arguments);

// The dial that dial_command's text stands for, for a reload; what the view cannot do now is no
// dial.
std::optional<Dial> dial_of_command(const ViewState& state, std::string_view command);

// The view (slice and frame) as commands: "set slice=3; look ...; center ...".
std::string where_text(const ViewState& state);

// Tab: what may stand in place of the word before the cursor, which starts at `start`.
struct Completion {
    size_t start = 0;
    std::vector<std::string> candidates;
};
Completion complete_command(std::string_view before_cursor, const ViewState& state,
                            std::span<const std::string_view> verbs);

} // namespace mj
