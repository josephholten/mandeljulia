#pragma once

// Dials: one value that the mouse wheel changes instead of zooming. A console command whose name
// has no value starts one ("set fov", "center c.im", "turn yaw4"). A wheel step is
//   a field       1, 2 or 5 times a power of ten, about a hundredth of its useful range
//                 (core/field_catalogue.hpp), or 10 % of the value where that spans decades; the
//                 next value of an enumeration or switch. Only the field's limits stop it
//   a position    a fiftieth of the view's height; a fixed cut's too ("cut z0.im")
//   an angle      2 degrees
//   a speed       10 %
// and a tenth of that with Ctrl, which the viewer passes as a step of 0.1.

#include "core/navigation.hpp"
#include "core/state.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace mj {

// How fast the keys move and turn (core/settings.hpp has the ranges). Settings of the viewer, not
// of the view.
struct Speeds {
    double move = 0.5; // view heights per second
    double turn = 1.0; // radians per second
    bool operator==(const Speeds&) const = default;
};

struct Dial {
    enum class Kind { field, center, eye, turn, speed, cut };
    Kind kind = Kind::field;
    std::string name;   // "raymarch.fov"; "c.im" or "scale"; "yaw4"; "move"; "z0.im"
    double rest = 0.0;  // integers and choices: the part of a step not yet taken
    double angle = 0.0; // turn: degrees since the dial started

    bool same(const Dial& other) const { return kind == other.kind && name == other.name; }
};

// The dials used so far, the latest first; the wheel may be on the first of them.
class Dials {
public:
    static constexpr size_t k_max = 8;

    // Puts the wheel on `dial`.
    void start(Dial dial);
    // Lets the wheel go; the dial stays the latest.
    void release() { active_ = false; }
    // Tab: the wheel back on the latest dial, or from it to the next one, round and round.
    // False without any.
    bool next();
    Dial* active() { return active_ ? &dials_.front() : nullptr; }
    const Dial* active() const { return active_ ? &dials_.front() : nullptr; }
    const std::vector<Dial>& all() const { return dials_; }

private:
    std::vector<Dial> dials_;
    bool active_ = false;
};

// The command that starts it: "center c.im".
std::string dial_command(const Dial& dial);
// Its name and value for the screen: "c.im 0.1318", "yaw4 +14 deg".
std::string dial_text(const Dial& dial, const ViewState& state, const Speeds& speeds);
// Whether a cut's dial, its position or divider.depth, still has its cut; true for all others.
bool has_cut(const Dial& dial, const ViewState& state);
// An error if the view has no such value now (another formula, the eye in 2D, the cut off).
Result<void> turn_dial(Dial& dial, ViewState& state, Speeds& speeds, const Steering& steering,
                       double steps);

// The six angles of a turn by name: yaw, pitch, roll, yaw4, pitch4, roll4. Null: no such name.
double* turn_angle(Turn& turn, std::string_view name);
inline constexpr std::string_view k_turn_names[] = {"yaw",  "pitch",  "roll",
                                                    "yaw4", "pitch4", "roll4"};
// Turns by one of them, in degrees; quarter turns are exact. False if upright dropped a roll.
bool turn_by_degrees(ViewState& state, std::string_view name, double degrees,
                     const Steering& steering);

// Moves the eye (3D) to `eye` without turning, the centre with it.
Point4 eye_point(const ViewState& state);
void place_eye(ViewState& state, const Point4& eye);

} // namespace mj
