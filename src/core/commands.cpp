#include "core/commands.hpp"

#include "core/compat.hpp"
#include "core/coordinates.hpp"
#include "core/fields.hpp"
#include "core/settings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace mj {
namespace {

constexpr std::string_view k_view_commands[] = {
    "center", "cut", "eye", "get", "julia", "look", "mandelbrot", "reset", "set", "turn", "where"};
constexpr std::string_view k_cut_words[] = {"depth", "flip", "mandelbrot", "off"};
constexpr std::string_view k_speed_names[] = {"speed.move", "speed.turn"};

mj::unexpected<Error> error(std::string message) {
    return mj::unexpected(Error{std::move(message)});
}

bool is_space(char c) {
    return c == ' ' || c == '\t';
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && is_space(s.front())) s.remove_prefix(1);
    while (!s.empty() && is_space(s.back())) s.remove_suffix(1);
    return s;
}

bool is_letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool is_name_char(char c) {
    return is_letter(c) || (c >= '0' && c <= '9') || c == '.';
}

// Takes "=", "+=", ... off the front of `s`.
Assign take_operator(std::string_view& s) {
    constexpr std::pair<std::string_view, Assign> operators[] = {{"+=", Assign::add},
                                                                 {"-=", Assign::subtract},
                                                                 {"*=", Assign::multiply},
                                                                 {"/=", Assign::divide},
                                                                 {"=", Assign::set}};
    for (const auto& [text, op] : operators)
        if (s.starts_with(text)) {
            s.remove_prefix(text.size());
            return op;
        }
    return Assign::none;
}

// Commands' numbers are decimals; the fields are doubles.
std::optional<double> parse_number(std::string_view text) {
    const auto value = parse_complex(text);
    if (!value || !value->im.is_zero()) return std::nullopt;
    return value->re.to_double();
}

// x op y, for + - * in decimal: 0.1 + 0.2 is 0.3.
double apply_operator(double x, Assign op, double y) {
    const Decimal a(x), b(y);
    switch (op) {
    case Assign::add:
        return (a + b).to_double();
    case Assign::subtract:
        return (a - b).to_double();
    case Assign::multiply:
        return (a * b).to_double();
    case Assign::divide:
        return x / y;
    default:
        return y;
    }
}

std::string join(std::span<const std::string_view> names) {
    std::string out;
    for (const std::string_view name : names)
        out += mj::format("{}{}", out.empty() ? "" : ", ", name);
    return out;
}

// --- center, eye, look: assignments to the coordinates of a point ----------------------------

// The components a command names, each once.
struct PointEdit {
    std::array<bool, 4> given{};
    Point4 value;

    bool any() const {
        return std::ranges::any_of(given, [](bool g) { return g; });
    }
};

// One assignment to coordinates of `edit`, += and -= starting from `from`; `shown` is the name as
// typed, `name` without a prefix. Without `from`, only =.
Result<void> assign_coordinate(PointEdit& edit, Formula formula, std::string_view verb,
                               const Assignment& a, std::string_view name, const Point4* from) {
    const auto range = find_coordinate(formula, name);
    if (!range)
        return error(mj::format("{}: {} \"{}\": this formula has {}", verb,
                                is_coordinate_name(name) ? "no" : "unknown name", a.name,
                                coordinate_help(formula)));
    if (a.op == Assign::none)
        return error(mj::format("{}: {} needs a value, {}=...", verb, a.name, a.name));
    if (a.op == Assign::multiply || a.op == Assign::divide || (!from && a.op != Assign::set))
        return error(mj::format("{}: {} takes {}", verb, a.name, from ? "=, += and -=" : "="));
    const auto value = parse_complex(a.value);
    if (!value)
        return error(mj::format("{}: {}: \"{}\" is not a number such as -0.7436+0.1318i", verb,
                                a.name, a.value));
    if (range->count == 1 && !value->im.is_zero())
        return error(mj::format("{}: {} is a real number", verb, a.name));
    for (int part = 0; part < range->count; ++part) {
        const size_t k = static_cast<size_t>(range->first + part);
        if (edit.given[k])
            return error(mj::format("{}: {} is given twice", verb,
                                    coordinate_name(formula, static_cast<int>(k))));
        edit.given[k] = true;
        const Decimal& x = part == 0 ? value->re : value->im;
        edit.value[k] = a.op == Assign::set   ? x
                        : a.op == Assign::add ? (*from)[k] + x
                                              : (*from)[k] - x;
    }
    return {};
}

Result<double> assign_scale(double scale, std::string_view verb, const Assignment& a) {
    const auto value = parse_number(a.value);
    if (!value) return error(mj::format("{}: scale: \"{}\" is not a number", verb, a.value));
    const double result = apply_operator(scale, a.op, *value);
    if (!(result >= std::numeric_limits<double>::min() && result <= 1e6))
        return error(mj::format("{}: scale must be positive, at most 1e6", verb));
    return result;
}

// center and eye.
Result<CommandResult> place(ViewState& state, std::string_view verb, std::string_view arguments) {
    const bool eye = verb == "eye";
    if (eye && state.slice_dim != 3) return error("eye: 3D only; in 2D, center moves the view");
    const auto assignments = parse_assignments(arguments);
    if (!assignments) return error(mj::format("{}: {}", verb, assignments.error().message));
    const Point4 from = eye ? eye_point(state) : state.frame.origin;
    if (assignments->empty()) {
        // Where it is now, in the command's own words.
        const long places = origin_places(state.frame.scale);
        Point4 p = from;
        if (eye)
            for (Decimal& x : p) x = x.rounded(places);
        return CommandResult{mj::format("{} {} scale={}", verb, point_text(state.formula, p),
                                        Decimal(state.frame.scale).to_string()),
                             {},
                             std::nullopt,
                             false};
    }
    if (assignments->size() == 1 && assignments->front().op == Assign::none) {
        const std::string& name = assignments->front().name;
        const auto range = find_coordinate(state.formula, name);
        if (range && range->count == 2)
            return error(mj::format("{0}: the wheel changes one number: {0} {1}.re or {0} {1}.im",
                                    verb, name));
        if (range || name == "scale")
            return CommandResult{
                "", {}, Dial{eye ? Dial::Kind::eye : Dial::Kind::center, name, 0.0, 0.0}, false};
    }
    PointEdit edit;
    double scale = state.frame.scale;
    bool scaled = false;
    for (const Assignment& a : *assignments) {
        if (a.name == "scale" && a.op != Assign::none) {
            if (scaled) return error(mj::format("{}: scale is given twice", verb));
            const auto result = assign_scale(scale, verb, a);
            if (!result) return mj::unexpected(result.error());
            scale = *result;
            scaled = true;
        } else if (auto done = assign_coordinate(edit, state.formula, verb, a, a.name, &from);
                   !done) {
            return mj::unexpected(done.error());
        }
    }
    state.frame.scale = scale;
    if (!eye) {
        for (size_t k = 0; k < 4; ++k)
            if (edit.given[k]) state.frame.origin[k] = edit.value[k];
    } else if (edit.any() || scaled) {
        Point4 to = from;
        for (size_t k = 0; k < 4; ++k)
            if (edit.given[k]) to[k] = edit.value[k];
        const Point4 origin = state.frame.origin;
        place_eye(state, to);
        for (size_t k = 0; k < 4 && !scaled; ++k) // left out: exactly as it was
            if (!edit.given[k]) state.frame.origin[k] = origin[k];
    }
    return CommandResult{};
}

// "z0.im", "-c.re": the unit vector of a coordinate axis.
std::optional<Vec4> axis_direction(Formula formula, std::string_view text) {
    double sign = 1.0;
    if (text.starts_with('-') || text.starts_with('+')) {
        if (text.front() == '-') sign = -1.0;
        text.remove_prefix(1);
    }
    const auto range = find_coordinate(formula, trim(text));
    if (!range || range->count != 1) return std::nullopt;
    Vec4 v{};
    v[static_cast<size_t>(range->first)] = sign;
    return v;
}

double length(const Vec4& v) {
    return std::sqrt(dot(v, v));
}

Result<CommandResult> look(ViewState& state, const Steering& steering, std::string_view arguments) {
    const bool at = arguments == "at" || arguments.starts_with("at ");
    if (at) arguments = trim(arguments.substr(2));
    const std::string_view verb = at ? "look at" : "look";
    if (at && state.slice_dim != 3)
        return error("look at: 3D only; in 2D, center puts a point in the middle");
    const auto assignments = parse_assignments(arguments);
    if (!assignments) return error(mj::format("{}: {}", verb, assignments.error().message));
    if (assignments->empty()) {
        if (at) return error("look at: expected a point, such as c=-0.75");
        return CommandResult{where_text(state), {}, std::nullopt, false};
    }
    // The directions, and which the command gives, as an axis or by components.
    PointEdit target;
    struct Side {
        std::string_view name;
        PointEdit parts;
        std::optional<Vec4> direction;
    } up{"up", {}, {}}, hidden{"hidden", {}, {}};
    for (const Assignment& a : *assignments) {
        if (a.op == Assign::none)
            return error(mj::format("{}: {} needs a value; the wheel turns the view with turn yaw, "
                                    "turn pitch, ...",
                                    verb, a.name));
        Side* side = nullptr;
        for (Side* s : {&up, &hidden})
            if (a.name == s->name || a.name.starts_with(mj::format("{}.", s->name))) side = s;
        if (!side) {
            if (auto done = assign_coordinate(target, state.formula, verb, a, a.name,
                                              at ? &state.frame.origin : nullptr);
                !done)
                return mj::unexpected(done.error());
        } else if (a.name == side->name) {
            if (side->direction || side->parts.any())
                return error(mj::format("{}: {} is given twice", verb, side->name));
            side->direction = axis_direction(state.formula, a.value);
            if (a.op != Assign::set || !side->direction)
                return error(mj::format("{0}: {1} is an axis, {1}={2} or {1}=-{2}, or has "
                                        "components, {1}.{2}=1",
                                        verb, side->name, coordinate_name(state.formula, 1)));
        } else {
            if (side->direction)
                return error(mj::format("{}: {} is given twice", verb, side->name));
            const std::string_view name = std::string_view(a.name).substr(side->name.size() + 1);
            if (auto done = assign_coordinate(side->parts, state.formula, verb, a, name, nullptr);
                !done)
                return mj::unexpected(done.error());
        }
    }
    for (Side* s : {&up, &hidden})
        if (s->parts.any()) s->direction = to_vec4(s->parts.value);
    if (!target.any())
        return error(mj::format("{}: expected a {}, such as {}=1", verb, at ? "point" : "direction",
                                coordinate_name(state.formula, 2)));

    Vec4 direction = to_vec4(target.value);
    Point4 point = state.frame.origin;
    const Point4 eye = at ? eye_point(state) : Point4{};
    if (at) {
        for (size_t k = 0; k < 4; ++k)
            if (target.given[k]) point[k] = target.value[k];
        direction = difference(point, eye);
        if (!(length(direction) > 1e-12)) return error("look at: the eye is at that point");
    }
    const double size = length(direction);
    if (!(size > 0.0) || !std::isfinite(size))
        return error(mj::format("{}: the direction is 0", verb));
    Mat4 axes;
    if (at && !up.direction && !hidden.direction) {
        axes = turned_toward(state.frame.axes, (1.0 / size) * direction);
    } else {
        const auto found = looking_toward(direction, up.direction, hidden.direction);
        if (!found)
            return error(mj::format("{}: up and hidden must point apart from the view direction "
                                    "and from each other",
                                    verb));
        axes = *found;
    }
    if (steering.upright && state.slice_dim == 3 && !up.direction) axes = level_roll(axes, true);
    if (at) {
        state.frame.axes = axes;
        set_eye_distance(state, size);
        state.frame.origin = point;
    } else {
        set_axes(state, axes, steering.pivot);
    }
    return CommandResult{};
}

Result<CommandResult> turn(ViewState& state, const Steering& steering, std::string_view arguments) {
    const auto assignments = parse_assignments(arguments);
    if (!assignments) return error(mj::format("turn: {}", assignments.error().message));
    if (assignments->empty())
        return error(mj::format("turn: expected angles in degrees, such as yaw=90 ({})",
                                join(k_turn_names)));
    ViewState next = state;
    CommandResult result;
    std::vector<std::string_view> seen;
    for (const Assignment& a : *assignments) {
        Turn names;
        if (!turn_angle(names, a.name))
            return error(
                mj::format("turn: unknown name \"{}\" (there are {})", a.name, join(k_turn_names)));
        if (std::ranges::find(seen, a.name) != seen.end())
            return error(mj::format("turn: {} is given twice", a.name));
        seen.push_back(a.name);
        if (a.op == Assign::none) {
            if (assignments->size() > 1) return error(mj::format("turn: {} needs a value", a.name));
            result.dial = Dial{Dial::Kind::turn, a.name, 0.0, 0.0};
            return result;
        }
        const auto degrees = parse_number(a.value);
        if (a.op != Assign::set || !degrees || !std::isfinite(*degrees))
            return error(mj::format("turn: {} takes degrees, {}=90", a.name, a.name));
        if (!turn_by_degrees(next, a.name, *degrees, steering))
            result.output = "upright: the view does not roll";
    }
    state = std::move(next);
    return result;
}

// --- mandelbrot, julia, cut ------------------------------------------------------------------

std::optional<Error> no_parameter_plane(const ViewState& state, std::string_view verb) {
    if (has_parameter_plane(state.formula)) return std::nullopt;
    return Error{mj::format("{}: {} has no plane of z0 and plane of c: only complex_pair, "
                            "burning_ship and tricorn have (set formula=complex_pair)",
                            verb, formula_name(state.formula))};
}

Result<CommandResult> mandelbrot(ViewState& state, std::string_view arguments) {
    if (!arguments.empty())
        return error("mandelbrot takes no values: center c=... scale=... moves the picture");
    if (auto wrong = no_parameter_plane(state, "mandelbrot")) return mj::unexpected(*wrong);
    show_mandelbrot(state, Frame{}.origin);
    return CommandResult{};
}

Result<CommandResult> julia(ViewState& state, std::string_view arguments) {
    if (auto wrong = no_parameter_plane(state, "julia")) return mj::unexpected(*wrong);
    const auto assignments = parse_assignments(arguments);
    if (!assignments) return error(mj::format("julia: {}", assignments.error().message));
    PointEdit edit;
    for (const Assignment& a : *assignments) {
        const auto range = find_coordinate(state.formula, a.name);
        if (!range || range->first < 2)
            return error(mj::format("julia: takes c, c.re and c.im, not \"{}\"", a.name));
        if (auto done =
                assign_coordinate(edit, state.formula, "julia", a, a.name, &state.frame.origin);
            !done)
            return mj::unexpected(done.error());
    }
    Point4 point = state.frame.origin;
    for (size_t k = 0; k < 4; ++k)
        if (edit.given[k]) point[k] = edit.value[k];
    show_julia(state, point);
    return CommandResult{};
}

// A cut turned on is lit as a plane; one that is on keeps the lighting the user gave it.
void light_new_cut(const Divider& before, Divider& now) {
    if (!before.enabled) now.face = CutFace::flat;
}

// The cut that follows the camera, at `depth` or, without, as deep as it is.
Result<CommandResult> cut_facing(ViewState& state, const Assignment* depth) {
    ViewState next = state;
    Divider& d = next.divider;
    if (!d.enabled || !d.follow_camera) d.depth = 1.0;
    d.enabled = d.follow_camera = true;
    light_new_cut(state.divider, d);
    CommandResult result;
    if (depth && depth->op != Assign::none) {
        const auto value = parse_number(depth->value);
        if (!value) return error(mj::format("cut: depth: \"{}\" is not a number", depth->value));
        if (auto done =
                set_number_field(next, "divider.depth", apply_operator(d.depth, depth->op, *value));
            !done)
            return error(mj::format("cut: {}", done.error().message));
    } else {
        result.rows = dial_help("divider.depth", next);
        result.dial = Dial{Dial::Kind::field, "divider.depth", 0.0, 0.0};
    }
    place_section(next);
    state = std::move(next);
    return result;
}

// The fixed cut across one coordinate.
Result<CommandResult> cut_coordinate(ViewState& state, const Steering& steering,
                                     const Assignment& a) {
    const auto range = find_coordinate(state.formula, a.name);
    if (range && range->count == 2)
        return error(mj::format("cut: a cut lies across one number: {0}.re or {0}.im", a.name));
    const int axis = range ? range->first : 0;
    const Point4& origin = state.frame.origin;
    Point4 from = origin;
    if (const auto position = range ? cut_position(state.divider, axis) : std::nullopt)
        from[static_cast<size_t>(axis)] = Decimal(*position);
    CommandResult result;
    PointEdit edit;
    edit.value = from;
    if (a.op == Assign::none && range)
        result.dial = Dial{Dial::Kind::cut, a.name, 0.0, 0.0};
    else if (auto done = assign_coordinate(edit, state.formula, "cut", a, a.name, &from); !done)
        return mj::unexpected(done.error());
    const double position = edit.value[static_cast<size_t>(axis)].to_double();
    if (!std::isfinite(position)) return error(mj::format("cut: {} is out of range", a.name));
    ViewState next = state;
    if (!cut_across(next, axis, position, steering))
        return error(mj::format("cut: {0} is the direction this view leaves out, so no cut across "
                                "it shows. look {0}=1 turns it into view{1}",
                                a.name,
                                has_parameter_plane(state.formula) && axis >= 2
                                    ? "; cut mandelbrot shows both directions of c"
                                    : ""));
    light_new_cut(state.divider, next.divider);
    state = std::move(next);
    return result;
}

Result<CommandResult> cut(ViewState& state, const Steering& steering, std::string_view arguments) {
    if (arguments == "mandelbrot") { // from 2D too
        if (auto wrong = no_parameter_plane(state, "cut mandelbrot")) return mj::unexpected(*wrong);
        show_mandelbrot_cut(state);
        CommandResult result;
        if (state.surface.color_mode != ColorMode::period)
            result.output = "set surface.color_mode=period makes the set stand out";
        return result;
    }
    if (state.formula == Formula::surface)
        return error("cut: the graph of a function has no inside to cut open");
    if (state.slice_dim != 3)
        return error(has_parameter_plane(state.formula)
                         ? "cut: 3D only (set slice=3); cut mandelbrot goes there by itself"
                         : "cut: 3D only (set slice=3)");
    Divider& d = state.divider;
    if (arguments == "off") {
        CommandResult result;
        if (!d.enabled) result.output = "no cut is on";
        d.enabled = false;
        return result;
    }
    if (arguments == "flip") {
        if (!d.enabled) return error("cut flip: no cut is on");
        if (d.follow_camera) {
            int axis = 0; // one that the slice has
            while (axis < 3 &&
                   slice_part(state.frame, identity4()[static_cast<size_t>(axis)]) < 0.5)
                ++axis;
            return error(mj::format("cut flip: a cut that follows the camera always keeps what is "
                                    "behind it; cut {}=0 makes one that stays",
                                    coordinate_name(state.formula, axis)));
        }
        d.keep_positive = !d.keep_positive;
        return CommandResult{};
    }
    const auto assignments = parse_assignments(arguments);
    if (!assignments) return error(mj::format("cut: {}", assignments.error().message));
    if (assignments->empty()) return cut_facing(state, nullptr);
    if (assignments->size() > 1)
        return error("cut: one at a time (set divider.normal makes a cut in any direction)");
    const Assignment& a = assignments->front();
    if (a.name == "depth") return cut_facing(state, &a);
    if (!is_coordinate_name(a.name))
        return error(mj::format("cut: unknown name \"{}\" (there are {} and {})", a.name,
                                join(k_cut_words), coordinate_help(state.formula)));
    return cut_coordinate(state, steering, a);
}

// --- set, get, reset -------------------------------------------------------------------------

// apply_setting speaks of --set, the command-line option.
std::string without_prefix(std::string_view message) {
    return std::string(message.starts_with("--set ") ? message.substr(6) : message);
}

// field_json writes objects and the axes over several lines; one line here.
std::string one_line(std::string_view json) {
    std::string out;
    bool space = false;
    for (const char c : json) {
        if (c == '\n' || c == ' ') {
            space = true;
            continue;
        }
        if (space && !out.empty() && out.back() != '[' && out.back() != '{' && c != ']' && c != '}')
            out += ' ';
        space = false;
        out += c;
    }
    return out;
}

std::string field_text(const ViewState& state, std::string_view path) {
    return mj::format("{} = {}", path, one_line(field_json(state, path).value_or("?")));
}

std::string speed_text(const Speeds& speeds, std::string_view name) {
    const bool move = name == "speed.move";
    return mj::format("{} = {:.4g} {}", name, move ? speeds.move : speeds.turn,
                      move ? "view heights per second" : "radians per second");
}

bool is_speed(std::string_view name) {
    return std::ranges::find(k_speed_names, name) != std::end(k_speed_names);
}

// The field a name means here. The coordinates' names are not short for fields: "set c" would
// quietly change something else than "center c".
Result<std::string> field_named(const ViewState& state, std::string_view verb,
                                std::string_view name) {
    if (is_coordinate_name(name))
        return error(mj::format("{}: {} is a coordinate of the view: center {}=... moves there",
                                verb, name, name));
    if (name == "speed") return error(mj::format("{}: speed.move or speed.turn", verb));
    auto path = resolve_field(name_in_view(state, name));
    if (!path) return error(mj::format("{}: {}", verb, path.error().message));
    return path;
}

Result<CommandResult> set_speed(Speeds& speeds, std::string_view name, Assign op,
                                std::string_view value) {
    const bool move = name == "speed.move";
    const SpeedRange range = move ? k_move_speeds : k_turn_speeds;
    double& speed = move ? speeds.move : speeds.turn;
    const auto number = parse_number(value);
    if (!number) return error(mj::format("set: {}: \"{}\" is not a number", name, value));
    const double next = apply_operator(speed, op, *number);
    if (!(next >= range.min && next <= range.max))
        return error(mj::format("set: {} must be in [{:g}, {:g}]", name, range.min, range.max));
    speed = next;
    return CommandResult{speed_text(speeds, name), {}, std::nullopt, false};
}

// One key: the value is the rest of the line, as JSON or a bare text.
Result<CommandResult> set(ViewState& state, Speeds& speeds, std::string_view arguments) {
    if (arguments.empty()) return CommandResult{"", settings_help("", state, speeds), {}, false};
    size_t end = 0;
    while (end < arguments.size() && is_name_char(arguments[end])) ++end;
    const std::string_view name = arguments.substr(0, end);
    std::string_view value = trim(arguments.substr(end));
    if (name.empty() || (end < arguments.size() && !is_space(arguments[end]) &&
                         std::string_view("=+-*/").find(arguments[end]) == std::string_view::npos))
        return error("set: expected KEY=VALUE, KEY VALUE, or KEY alone for the wheel");
    const bool bare = value.empty();
    Assign op = take_operator(value);
    value = trim(value);
    if (op == Assign::none) op = Assign::set; // set KEY VALUE
    if (bare && name == "speed")
        return CommandResult{"", settings_help(name, state, speeds), {}, false};
    std::string path(name);
    // palette={"phase": 0.5} is the group in 3D too.
    if (!is_speed(name) && !(name == "palette" && value.starts_with('{'))) {
        auto found = field_named(state, "set", name);
        if (!found) return mj::unexpected(found.error());
        path = std::move(*found);
    }
    if (bare) {
        if (is_speed(name))
            return CommandResult{
                "", {}, Dial{Dial::Kind::speed, std::string(name.substr(6)), 0.0, 0.0}, false};
        if (is_group(path)) return CommandResult{"", settings_help(path, state, speeds), {}, false};
        if (!number_field(state, path))
            return error(mj::format("set: {} is not one value that the wheel could change (help "
                                    "set {} shows its form)",
                                    path, path));
        return CommandResult{"", dial_help(path, state), Dial{Dial::Kind::field, path, 0.0, 0.0},
                             false};
    }
    if (value.empty()) return error(mj::format("set: {} needs a value", path));
    if (is_speed(name)) return set_speed(speeds, name, op, value);
    if (op != Assign::set) {
        const auto field = number_field(state, path);
        if (!field ||
            (field->kind != NumberField::Kind::real && field->kind != NumberField::Kind::integer))
            return error(mj::format("set: {} is not a number: only = works", path));
        const auto number = parse_number(value);
        if (!number) return error(mj::format("set: {}: \"{}\" is not a number", path, value));
        if (auto done = set_number_field(state, path, apply_operator(field->value, op, *number));
            !done)
            return error(mj::format("set: {}", done.error().message));
    } else if (path == "palette" && !value.starts_with('{')) {
        // fire, ocean, ...: the 3D surface's.
        return error("set: in 2D, palette is a group: palette.frequency and palette.phase (the "
                     "named palettes are the 3D surface's, surface.palette)");
    } else if (auto applied = apply_setting(state, mj::format("{}={}", path, value)); !applied) {
        return error(without_prefix(applied.error().message));
    }
    return CommandResult{field_text(state, path), {}, std::nullopt, false};
}

Result<CommandResult> get(const ViewState& state, const Speeds& speeds, std::string_view name) {
    CommandResult result;
    if (name == "speed") {
        result.output = mj::format("{}\n{}", speed_text(speeds, k_speed_names[0]),
                                   speed_text(speeds, k_speed_names[1]));
        return result;
    }
    if (is_speed(name)) {
        result.output = speed_text(speeds, name);
        return result;
    }
    if (!name.empty()) {
        const auto path = field_named(state, "get", name);
        if (!path) return mj::unexpected(path.error());
        result.output = field_text(state, *path);
        return result;
    }
    static const std::vector<FieldText> defaults = list_fields(ViewState{});
    const std::vector<FieldText> fields = list_fields(state);
    std::string last;
    for (size_t i = 0; i < fields.size(); ++i) {
        if (fields[i].value == defaults[i].value) continue;
        const std::string path = fields[i].path.substr(0, fields[i].path.find('['));
        if (path == last) continue; // the axes are listed per column
        last = path;
        result.output += (result.output.empty() ? "" : "\n") + field_text(state, path);
    }
    if (last.empty()) result.output = "all defaults";
    return result;
}

Result<CommandResult> reset(ViewState& state, Speeds& speeds, std::string_view name) {
    if (name == "all") {
        state = ViewState{};
        return CommandResult{"all fields reset", {}, std::nullopt, false};
    }
    if (name == "speed" || is_speed(name)) {
        if (name != "speed.turn") speeds.move = Speeds{}.move;
        if (name != "speed.move") speeds.turn = Speeds{}.turn;
        return get(state, speeds, name);
    }
    if (name.empty()) return error("reset: expected a KEY, speed or all");
    const auto path = field_named(state, "reset", name);
    if (!path) return mj::unexpected(path.error());
    const auto json = field_json(ViewState{}, *path);
    if (auto applied = apply_setting(state, mj::format("{}={}", *path, json.value_or("")));
        !applied)
        return error(without_prefix(applied.error().message));
    return CommandResult{field_text(state, *path), {}, std::nullopt, false};
}

double difference_of(const Mat4& a, const Mat4& b) {
    double most = 0.0;
    for (size_t c = 0; c < 4; ++c)
        for (size_t r = 0; r < 4; ++r) most = std::max(most, std::abs(a[c][r] - b[c][r]));
    return most;
}

} // namespace

Result<std::vector<Assignment>> parse_assignments(std::string_view s) {
    std::vector<Assignment> out;
    for (s = trim(s); !s.empty(); s = trim(s)) {
        size_t end = 0;
        while (end < s.size() && is_name_char(s[end])) ++end;
        if (end == 0 || !is_letter(s.front()))
            return error(mj::format("expected NAME=VALUE at \"{}\"", s));
        Assignment a;
        a.name = s.substr(0, end);
        std::string_view rest = trim(s.substr(end));
        a.op = take_operator(rest);
        if (a.op == Assign::none) {
            if (end < s.size() && !is_space(s[end]))
                return error(mj::format("expected = after \"{}\"", a.name));
            s = s.substr(end);
            out.push_back(std::move(a));
            continue;
        }
        // A word, and what a sign at its end or at the front of the next word adds to it.
        do {
            rest = trim(rest);
            size_t n = 0;
            while (n < rest.size() && !is_space(rest[n])) ++n;
            a.value += rest.substr(0, n);
            rest = trim(rest.substr(n));
        } while (!rest.empty() && (rest.front() == '+' || rest.front() == '-' ||
                                   a.value.ends_with('+') || a.value.ends_with('-')));
        if (a.value.empty()) return error(mj::format("{} needs a value", a.name));
        s = rest;
        out.push_back(std::move(a));
    }
    return out;
}

std::vector<std::string> split_commands(std::string_view line) {
    std::vector<std::string> out;
    std::string command;
    bool quoted = false;
    const auto finish = [&] {
        if (const std::string_view text = trim(command); !text.empty()) out.emplace_back(text);
        command.clear();
    };
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '"' && (i == 0 || line[i - 1] != '\\')) quoted = !quoted;
        if (c == '\n' || c == '\r' || (c == ';' && !quoted))
            finish();
        else
            command += c;
    }
    finish();
    return out;
}

bool is_view_command(std::string_view verb) {
    return std::ranges::find(k_view_commands, verb) != std::end(k_view_commands);
}

Result<CommandResult> run_view_command(ViewState& state, Speeds& speeds, const Steering& steering,
                                       std::string_view verb, std::string_view arguments) {
    arguments = trim(arguments);
    if (verb == "center" || verb == "eye") return place(state, verb, arguments);
    if (verb == "look") return look(state, steering, arguments);
    if (verb == "turn") return turn(state, steering, arguments);
    if (verb == "mandelbrot") return mandelbrot(state, arguments);
    if (verb == "julia") return julia(state, arguments);
    if (verb == "cut") return cut(state, steering, arguments);
    if (verb == "set") return set(state, speeds, arguments);
    if (verb == "get") return get(state, speeds, arguments);
    if (verb == "reset") return reset(state, speeds, arguments);
    if (verb == "where") {
        if (!arguments.empty()) return error("where takes no values");
        return CommandResult{where_text(state), {}, std::nullopt, true};
    }
    return error(mj::format("unknown command \"{}\"", verb));
}

std::optional<Dial> dial_of_command(const ViewState& state, std::string_view command) {
    const size_t space = std::min(command.find(' '), command.size());
    const std::string_view verb = command.substr(0, space), name = trim(command.substr(space));
    if (verb == "cut") { // run, it would need the slice that the cut was made in
        const auto range = find_coordinate(state.formula, name);
        if (!range || range->count != 1) return std::nullopt;
        return Dial{Dial::Kind::cut, std::string(name), 0.0, 0.0};
    }
    ViewState scratch = state;
    scratch.slice_dim = 3; // for an eye dial
    Speeds speeds;
    auto result = run_view_command(scratch, speeds, {}, verb, name);
    return result ? std::move(result->dial) : std::nullopt;
}

std::string where_text(const ViewState& state) {
    const Frame& f = state.frame;
    const auto direction = [&](int axis, std::string_view prefix) {
        return point_text(state.formula, to_point4(f.axes[static_cast<size_t>(axis)]), true,
                          prefix);
    };
    // As few axes as bring back all four.
    std::string look = direction(2, "");
    const auto rebuilt = [&](bool up, bool hidden) {
        const auto axes = looking_toward(f.axes[2], up ? std::optional(f.axes[1]) : std::nullopt,
                                         hidden ? std::optional(f.axes[3]) : std::nullopt);
        return axes && difference_of(*axes, f.axes) <= 2e-16;
    };
    if (!rebuilt(false, false)) {
        look += " " + direction(1, "up.");
        if (!rebuilt(true, false)) look += " " + direction(3, "hidden.");
    }
    // Turning first: it may move the centre (Pivot::eye).
    return mj::format("set slice={}; look {}; center {} scale={}", state.slice_dim, look,
                      point_text(state.formula, f.origin), Decimal(f.scale).to_string());
}

Completion complete_command(std::string_view text, const ViewState& state,
                            std::span<const std::string_view> verbs) {
    const size_t command = text.find_last_of(";\n") + 1; // npos + 1 == 0
    size_t first = command;
    while (first < text.size() && is_space(text[first])) ++first;
    size_t verb_end = first;
    while (verb_end < text.size() && !is_space(text[verb_end])) ++verb_end;
    Completion out;
    if (verb_end == text.size()) { // still in the command's name
        out.start = first;
        for (const std::string_view verb : verbs)
            if (verb.starts_with(text.substr(first))) out.candidates.emplace_back(verb);
        return out;
    }
    const std::string_view verb = text.substr(first, verb_end - first);
    out.start = text.find_last_of(" \t") + 1;
    const std::string_view word = text.substr(out.start);
    std::vector<std::string> names;
    if (verb == "set" || verb == "get" || verb == "reset") {
        if (trim(text.substr(verb_end, out.start - verb_end)).empty()) { // the key, not the value
            names = field_paths();
            names.insert(names.end(), std::begin(k_speed_names), std::end(k_speed_names));
            if (verb != "set") names.emplace_back("speed");
            if (verb == "reset") names.emplace_back("all");
        }
    } else if (verb == "center" || verb == "eye" || verb == "look") {
        names = coordinate_names(state.formula);
        if (verb == "look") {
            for (const std::string_view side : {"up", "hidden"}) {
                names.emplace_back(side);
                for (const std::string& name : coordinate_names(state.formula))
                    names.push_back(mj::format("{}.{}", side, name));
            }
            names.emplace_back("at");
        } else {
            names.emplace_back("scale");
        }
    } else if (verb == "julia") {
        for (const std::string& name : coordinate_names(state.formula))
            if (has_parameter_plane(state.formula) && name.starts_with('c')) names.push_back(name);
    } else if (verb == "cut") {
        names.assign(std::begin(k_cut_words), std::end(k_cut_words));
        for (int axis = 0; axis < 4; ++axis) names.push_back(coordinate_name(state.formula, axis));
    } else if (verb == "turn") {
        names.assign(std::begin(k_turn_names), std::end(k_turn_names));
    }
    for (const std::string& name : names)
        if (name.starts_with(word)) out.candidates.push_back(name);
    // A short name: "fo" for raymarch.fov.
    if (out.candidates.empty() && !word.empty())
        for (const std::string& name : names)
            if (name.find(mj::format(".{}", word)) != std::string::npos)
                out.candidates.push_back(name);
    return out;
}

} // namespace mj
