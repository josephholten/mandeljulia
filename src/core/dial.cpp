#include "core/dial.hpp"

#include "core/compat.hpp"
#include "core/coordinates.hpp"
#include "core/field_catalogue.hpp"
#include "core/fields.hpp"
#include "core/settings.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace mj {
namespace {

constexpr double k_ratio = 1.1;       // per step, where a value is scaled
constexpr double k_view_share = 0.04; // of frame.scale, which is half the view's height
constexpr double k_degrees = 2.0;     // per step
constexpr double k_open_step = 0.02;  // fields without a useful range

// The nearest of 1, 2, 5 times a power of ten.
double round_step(double x) {
    const double power = std::pow(10.0, std::floor(std::log10(x)));
    const double lead = x / power;
    return power * (lead < 1.5 ? 1.0 : lead < 3.5 ? 2.0 : lead < 7.5 ? 5.0 : 10.0);
}

// Without the digits that adding 0.1 a few times leaves behind.
double tidy(double x) {
    const Decimal d(x);
    return d.rounded(11 - d.magnitude()).to_double();
}

// The step to add in a field's useful range (core/field_catalogue.hpp), or nothing where the value
// is scaled by k_ratio.
std::optional<double> linear_step(const UsefulRange& range) {
    if (range.logarithmic) return std::nullopt;
    return range.max > range.min ? round_step((range.max - range.min) / 100.0) : k_open_step;
}

double scaled(double value, double steps, double min, double max) {
    if (value <= 0.0 && steps > 0.0) value = std::max(min, 1e-6 * std::min(max, 1.0));
    return value * std::pow(k_ratio, steps);
}

Result<void> step_field(Dial& dial, ViewState& state, double steps) {
    const auto field = number_field(state, dial.name);
    if (!field) return mj::unexpected(Error{mj::format("{} is not a number", dial.name)});
    const FieldInfo* info = field_info(dial.name);
    const UsefulRange range = info ? info->useful : UsefulRange{};
    using Kind = NumberField::Kind;
    if (field->kind == Kind::real) {
        const auto step = linear_step(range);
        const double value = step ? field->value + *step * steps
                                  : scaled(field->value, steps, range.min, field->max);
        return set_number_field(state, dial.name, std::clamp(tidy(value), field->min, field->max));
    }
    if (field->kind == Kind::integer) {
        const auto step = linear_step(range);
        const double by = step ? std::max(1.0, *step) : (k_ratio - 1.0) * field->value;
        // Scaled, but by one at least.
        const double wanted = field->value + dial.rest +
                              (step || by < 1.0 ? std::max(by, 1.0) * steps
                                                : field->value * (std::pow(k_ratio, steps) - 1.0));
        const double value = std::clamp(std::round(wanted), field->min, field->max);
        dial.rest = std::clamp(wanted - value, -0.5, 0.5);
        return set_number_field(state, dial.name, value);
    }
    // Round and round through the values.
    const double count = field->max + 1.0, wanted = dial.rest + steps;
    const double whole = std::trunc(wanted + (wanted < 0.0 ? -1e-9 : 1e-9));
    dial.rest = wanted - whole;
    const double value = std::fmod(std::fmod(field->value + whole, count) + count, count);
    return set_number_field(state, dial.name, value);
}

// Axes that are a quarter turn from the coordinate axes come out as such, without 1e-17s.
void clean_axes(Mat4& axes) {
    for (Vec4& column : axes)
        for (double& x : column) {
            if (std::abs(x) < 1e-15) x = 0.0;
            if (std::abs(std::abs(x) - 1.0) < 1e-15) x = x < 0.0 ? -1.0 : 1.0;
        }
}

// Where the fixed cut that a dial moves is now.
std::optional<double> cut_of(const Dial& dial, const ViewState& state) {
    const auto at = find_coordinate(state.formula, dial.name);
    if (!at || at->count != 1 || state.slice_dim != 3) return std::nullopt;
    return cut_position(state.divider, at->first);
}

} // namespace

void Dials::start(Dial dial) {
    std::erase_if(dials_, [&](const Dial& other) { return other.same(dial); });
    dials_.insert(dials_.begin(), std::move(dial));
    if (dials_.size() > k_max) dials_.pop_back();
    active_ = true;
}

bool Dials::next() {
    if (dials_.empty()) return false;
    if (active_) std::rotate(dials_.begin(), dials_.begin() + 1, dials_.end());
    active_ = true;
    return true;
}

double* turn_angle(Turn& turn, std::string_view name) {
    if (name == "yaw") return &turn.yaw;
    if (name == "pitch") return &turn.pitch;
    if (name == "roll") return &turn.roll;
    if (name == "yaw4") return &turn.yaw4;
    if (name == "pitch4") return &turn.pitch4;
    if (name == "roll4") return &turn.roll4;
    return nullptr;
}

bool turn_by_degrees(ViewState& state, std::string_view name, double degrees,
                     const Steering& steering) {
    Turn turn;
    double* angle = turn_angle(turn, name);
    if (!angle) return true;
    *angle = std::fmod(degrees, 360.0) * std::numbers::pi / 180.0;
    const bool whole = turn_view(state, turn, steering);
    clean_axes(state.frame.axes);
    return whole;
}

Point4 eye_point(const ViewState& state) {
    const double distance = eye_distance(state);
    Point4 eye = state.frame.origin;
    for (size_t k = 0; k < 4; ++k) eye[k] = eye[k] - Decimal(distance * state.frame.axes[2][k]);
    return eye;
}

void place_eye(ViewState& state, const Point4& eye) {
    const double distance = eye_distance(state);
    for (size_t k = 0; k < 4; ++k)
        state.frame.origin[k] = eye[k] + Decimal(distance * state.frame.axes[2][k]);
}

std::string dial_command(const Dial& dial) {
    switch (dial.kind) {
    case Dial::Kind::field:
        return "set " + dial.name;
    case Dial::Kind::center:
        return "center " + dial.name;
    case Dial::Kind::eye:
        return "eye " + dial.name;
    case Dial::Kind::turn:
        return "turn " + dial.name;
    case Dial::Kind::speed:
        return "set speed." + dial.name;
    case Dial::Kind::cut:
        return "cut " + dial.name;
    }
    return "";
}

std::string dial_text(const Dial& dial, const ViewState& state, const Speeds& speeds) {
    switch (dial.kind) {
    case Dial::Kind::field: {
        const auto field = number_field(state, dial.name);
        return mj::format("{} {}", dial.name, field ? number_text(*field) : "-");
    }
    case Dial::Kind::center:
    case Dial::Kind::eye: {
        const char* eye = dial.kind == Dial::Kind::eye ? "eye " : "";
        if (dial.name == "scale") return mj::format("{}scale {:.6g}", eye, state.frame.scale);
        const auto at = find_coordinate(state.formula, dial.name);
        if (!at || (*eye && state.slice_dim != 3)) return mj::format("{}{} -", eye, dial.name);
        const Point4 p = *eye ? eye_point(state) : state.frame.origin;
        // To a thousandth of the view.
        const long places = origin_places(state.frame.scale) - 17;
        return mj::format("{}{} {}", eye, dial.name,
                          p[static_cast<size_t>(at->first)].rounded(places).to_string());
    }
    case Dial::Kind::turn:
        return mj::format("{} {:+.4g} deg", dial.name, dial.angle);
    case Dial::Kind::speed:
        return mj::format("speed.{} {:.3g}", dial.name,
                          dial.name == "move" ? speeds.move : speeds.turn);
    case Dial::Kind::cut: {
        const auto position = cut_of(dial, state);
        return mj::format(
            "cut {} {}", dial.name,
            position ? Decimal(*position).rounded(origin_places(state.frame.scale) - 17).to_string()
                     : "-");
    }
    }
    return "";
}

bool has_cut(const Dial& dial, const ViewState& state) {
    if (dial.kind == Dial::Kind::cut) return cut_of(dial, state).has_value();
    if (dial.kind == Dial::Kind::field && dial.name == "divider.depth")
        return state.divider.enabled && state.divider.follow_camera;
    return true;
}

Result<void> turn_dial(Dial& dial, ViewState& state, Speeds& speeds, const Steering& steering,
                       double steps) {
    switch (dial.kind) {
    case Dial::Kind::field:
        return step_field(dial, state, steps);
    case Dial::Kind::center:
    case Dial::Kind::eye: {
        const bool eye = dial.kind == Dial::Kind::eye;
        if (eye && state.slice_dim != 3)
            return mj::unexpected(Error{"the eye is the 3D view's: in 2D, center moves the view"});
        Frame& frame = state.frame;
        const Point4 from = eye ? eye_point(state) : frame.origin;
        if (dial.name == "scale") {
            const NumberField range = *number_field(state, "frame.scale");
            frame.scale =
                std::clamp(scaled(frame.scale, steps, range.min, range.max), range.min, range.max);
            if (eye) place_eye(state, from);
            return {};
        }
        const auto at = find_coordinate(state.formula, dial.name);
        if (!at || at->count != 1)
            return mj::unexpected(Error{mj::format("no {} here: this formula has {}", dial.name,
                                                   coordinate_help(state.formula))});
        const size_t k = static_cast<size_t>(at->first);
        const long places = origin_places(frame.scale);
        frame.origin[k] =
            (frame.origin[k] + Decimal(k_view_share * frame.scale * steps)).rounded(places);
        return {};
    }
    case Dial::Kind::turn:
        dial.angle = tidy(dial.angle + k_degrees * steps);
        if (!turn_by_degrees(state, dial.name, k_degrees * steps, steering))
            return mj::unexpected(Error{"upright: the view does not roll"});
        return {};
    case Dial::Kind::speed: {
        const bool move = dial.name == "move";
        const SpeedRange range = move ? k_move_speeds : k_turn_speeds;
        double& speed = move ? speeds.move : speeds.turn;
        speed = std::clamp(scaled(speed, steps, range.min, range.max), range.min, range.max);
        return {};
    }
    case Dial::Kind::cut: {
        const auto position = cut_of(dial, state);
        if (!position)
            return mj::unexpected(
                Error{mj::format("no cut across {0} now: cut {0} makes one", dial.name)});
        const size_t k = static_cast<size_t>(find_coordinate(state.formula, dial.name)->first);
        const double step = k_view_share * state.frame.scale * steps;
        state.divider.point[k] = (Decimal(*position) + Decimal(step))
                                     .rounded(origin_places(state.frame.scale))
                                     .to_double();
        return {};
    }
    }
    return {};
}

} // namespace mj
