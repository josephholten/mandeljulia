#include "core/commands.hpp"
#include "core/compat.hpp"
#include "core/field_catalogue.hpp"
#include "core/fields.hpp"
#include "core/help.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <vector>

using namespace mj;

namespace {

std::string shown(std::string_view topic, const ViewState& state = {}) {
    const auto rows = help(topic, state, Speeds{});
    return rows ? help_text(*rows) : "error: " + rows.error().message;
}

bool contains(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

const HelpRow* find_row(const std::vector<HelpRow>& rows, std::string_view name) {
    const auto found = std::ranges::find(rows, name, &HelpRow::name);
    return found == rows.end() ? nullptr : &*found;
}

ViewState in_3d() {
    ViewState state;
    state.slice_dim = 3;
    return state;
}

// The terms of a condition.
std::vector<std::string> terms(std::string_view when) {
    std::vector<std::string> out;
    std::string term;
    for (const char c : std::string(when) + " ") {
        if (c != ' ') {
            term += c;
            continue;
        }
        if (!term.empty() && term != "or") out.push_back(term);
        term.clear();
    }
    return out;
}

} // namespace

TEST_CASE("catalogue: every field and group once, in the order of the descriptions") {
    std::vector<std::string> wanted; // groups before their fields
    for (const FieldText& field : list_fields(ViewState{})) {
        const std::string path = field.path.substr(0, field.path.find('['));
        for (size_t dot = path.find('.');; dot = path.find('.', dot + 1)) {
            const std::string prefix = path.substr(0, dot);
            if (std::ranges::find(wanted, prefix) == wanted.end()) wanted.push_back(prefix);
            if (dot == std::string::npos) break;
        }
    }
    std::vector<std::string> listed;
    for (const FieldInfo& info : field_catalogue()) listed.emplace_back(info.path);
    for (const std::string& path : wanted) {
        CAPTURE(path);
        CHECK(field_info(path)); // a new field needs an entry in core/field_catalogue.cpp
    }
    for (const std::string& path : listed) {
        CAPTURE(path);
        CHECK(std::ranges::find(wanted, path) != wanted.end()); // names no field
    }
    CHECK(listed == wanted);
}

TEST_CASE("catalogue: descriptions, ranges and choices are complete") {
    const ViewState defaults;
    for (const FieldInfo& info : field_catalogue()) {
        CAPTURE(std::string(info.path));
        CHECK(info.summary.size() >= 10);
        CHECK(info.summary.size() <= 100);
        CHECK_FALSE(info.summary.ends_with('.'));
        CHECK((info.detail.empty() || info.detail.ends_with('.')));
        const auto field = number_field(defaults, info.path);
        const UsefulRange range = info.useful;
        const bool number = field && (field->kind == NumberField::Kind::real ||
                                      field->kind == NumberField::Kind::integer);
        CHECK((range.max > range.min) == number);
        if (number) {
            CHECK(range.min >= field->min);
            CHECK(range.max <= field->max);
            CHECK(field->value >= range.min);
            CHECK(field->value <= range.max);
            if (range.logarithmic) CHECK(range.min > 0.0);
        }
        CHECK(info.meanings.size() ==
              (field && field->kind == NumberField::Kind::choice ? field->names.size() : 0));
        CHECK(range_text(info.path).empty() == is_group(info.path));
    }
}

TEST_CASE("catalogue: conditions name fields and their values") {
    const ViewState defaults;
    for (const FieldInfo& info : field_catalogue())
        for (const std::string& term : terms(info.when)) {
            CAPTURE(std::string(info.path));
            CAPTURE(term);
            const size_t equals = term.find('=');
            REQUIRE(equals != std::string::npos);
            const std::string path = term.substr(0, equals - (term[equals - 1] == '!' ? 1 : 0));
            std::string values = term.substr(equals + 1) + "|";
            REQUIRE(number_field(defaults, path));
            for (size_t at; (at = values.find('|')) != std::string::npos; values.erase(0, at + 1)) {
                ViewState state;
                CHECK(apply_setting(state, mj::format("{}={}", path, values.substr(0, at))));
                CHECK(value_text(state, path) == values.substr(0, at));
            }
        }

    ViewState state;
    CHECK(field_applies(state, "palette.phase"));
    CHECK_FALSE(field_applies(state, "raymarch.fov"));
    state.slice_dim = 3;
    CHECK(field_applies(state, "raymarch.fov"));
    CHECK_FALSE(field_applies(state, "palette.phase"));
    CHECK_FALSE(field_applies(state, "surface.trap.scale")); // its group's condition
    CHECK(field_condition("surface.trap.scale", &state) == "surface.color_mode=trap");
    CHECK(field_condition("surface.trap.scale", &state, true) == "");
    state.surface.color_mode = ColorMode::trap;
    CHECK(field_applies(state, "surface.trap.scale"));
    CHECK_FALSE(field_applies(state, "surface.trap.radius"));
    CHECK(field_applies(state, "surface.palette"));
    CHECK(field_condition("surface.mono_color", &state) ==
          "surface.color_mode=monochrome or ghost, or material.mode=glass"); // not "3D and"
    state.surface.color_mode = ColorMode::period;
    CHECK_FALSE(field_applies(state, "surface.palette"));
    state.surface.period.fallback = PeriodFallback::palette;
    CHECK(field_applies(state, "surface.palette"));
    CHECK(field_condition("raymarch.mid_guard") ==
          "3D; formula other than surface; raymarch.march=distance");
    CHECK(field_condition("material.ior") == "3D; formula other than surface; "
                                             "material.mode=metallic, dielectric or glass");
    CHECK(field_condition("formula") == "");
}

TEST_CASE("values on one line, as set takes them") {
    const ViewState state;
    CHECK(value_text(state, "raymarch.step") == "0.005");
    CHECK(value_text(state, "raymarch.shadows") == "true");
    CHECK(value_text(state, "raymarch.march") == "escape_count");
    CHECK(value_text(state, "light.position") == "[0, 0, -1.5, 0]");
    CHECK(value_text(state, "surface.mono_color") == "[0.3, 0.68, 1]");
    CHECK(value_text(state, "function.w") == "\"u^2\"");
    CHECK(value_text(state, "frame.axes") ==
          "[[0, 0, 1, 0], [0, 0, 0, 1], [1, 0, 0, 0], [0, 1, 0, 0]]");
    for (const Vec4& v : {Vec4{1.0, 10.05, -200.0, 1e-7}, Vec4{1e300, 0.0, 100.0, -1.0}}) {
        ViewState from, to;
        from.light.position = v;
        REQUIRE(apply_setting(to, "light.position=" + value_text(from, "light.position")));
        CHECK(to == from);
    }
}

TEST_CASE("help: every command, one line each") {
    const auto rows = help("", ViewState{}, Speeds{});
    REQUIRE(rows);
    for (const std::string_view name : command_names()) {
        CAPTURE(std::string(name));
        const HelpRow* row = find_row(*rows, name);
        REQUIRE(row);
        CHECK(row->command == mj::format("help {}", name));
        CHECK_FALSE(contains(help_text(*row), "\n"));
        CHECK(help_text(*row).size() <= 70);
        CHECK(help(name, ViewState{}, Speeds{}));
    }
    CHECK(rows->size() < 35);
    CHECK(contains(shown(""), "help set lists the settings"));
}

TEST_CASE("help COMMAND: forms and examples, which work") {
    CHECK(contains(shown("center"), "center c=-0.7436+0.1318i scale=1e-6"));
    CHECK(contains(shown("center"), "z0 and c"));
    CHECK(contains(shown("look at"), "look at c=-0.75"));
    CHECK(contains(shown("export video"), "av1"));
    CHECK(contains(shown("cut"), "cut z0.re=0"));
    CHECK(contains(shown("cut"), "z0.re, z0.im, c.re or c.im"));
    ViewState bicomplex = in_3d();
    bicomplex.formula = Formula::bicomplex_mandelbrot;
    CHECK(contains(shown("cut", bicomplex), "x, y, z or w"));
    CHECK(contains(shown("set divider"), "help cut"));
    CHECK(contains(shown("mandelbrot"), "Only the view changes"));
    CHECK(contains(shown("julia"), "julia c=-0.8+0.156i"));
    // light is a command and a group.
    const auto light = help("light", ViewState{}, Speeds{});
    REQUIRE(light);
    CHECK(contains(help_text(*light), "light carry"));
    CHECK(light->back().command == "help set light");
    for (const std::string_view name : command_names()) {
        if (!is_view_command(name)) continue;
        const auto rows = help(name, ViewState{}, Speeds{});
        REQUIRE(rows);
        for (const HelpRow& row : *rows) {
            if (row.kind != HelpRow::Kind::example) continue;
            CAPTURE(row.text);
            ViewState state = in_3d();
            Speeds speeds;
            const size_t space = std::min(row.text.find(' '), row.text.size());
            CHECK(run_view_command(state, speeds, {}, row.text.substr(0, space),
                                   row.text.substr(space)));
        }
    }
}

TEST_CASE("help set: the groups and the single settings") {
    const auto rows = help("set", ViewState{}, Speeds{});
    REQUIRE(rows);
    for (const FieldInfo& info : field_catalogue()) {
        CAPTURE(std::string(info.path));
        const HelpRow* row = find_row(*rows, info.path);
        REQUIRE((row != nullptr) == (info.path.find('.') == std::string_view::npos));
        if (!row) continue;
        CHECK(row->text == info.summary);
        CHECK(row->command ==
              mj::format("{} {}", is_group(info.path) ? "help set" : "set", info.path));
    }
    CHECK(find_row(*rows, "speed"));
    // set alone is the same.
    ViewState state;
    Speeds speeds;
    CHECK(run_view_command(state, speeds, {}, "set", "")->rows == *rows);
}

TEST_CASE("help set GROUP: every option with value, range and description") {
    ViewState state = in_3d();
    state.raymarch.step = 0.001;
    const auto rows = help("set raymarch", state, Speeds{});
    REQUIRE(rows);
    int count = 0;
    for (const FieldInfo& info : field_catalogue()) {
        if (!info.path.starts_with("raymarch.")) continue;
        CAPTURE(std::string(info.path));
        ++count;
        const HelpRow* row = find_row(*rows, info.path.substr(9));
        REQUIRE(row);
        CHECK(row->value == value_text(state, info.path));
        CHECK(row->text == info.summary);
        CHECK(row->command == mj::format("set {}", info.path));
        CHECK(row->changed == (info.path == "raymarch.step"));
    }
    CHECK(count == 17);
    CHECK(rows->front().note == "");
    CHECK(find_row(*rows, "march")->range == "escape_count | distance");
    CHECK(find_row(*rows, "step")->range == "0 to 0.05 world units");
    CHECK(find_row(*rows, "mid_guard")->note == "no effect now, needs raymarch.march=distance");
    CHECK(contains(help_text(*rows), "* step = 0.001"));
    // In 2D the group has no effect: said once.
    const auto flat = help("set raymarch", ViewState{}, Speeds{});
    CHECK(flat->front().note == "no effect now, needs 3D");
    CHECK(find_row(*flat, "fov")->note == "");

    // Subgroups are groups; what the wheel cannot turn shows itself.
    const auto surface = help("set surface", state, Speeds{});
    CHECK(find_row(*surface, "trap")->command == "help set surface.trap");
    CHECK_FALSE(find_row(*surface, "trap.scale"));
    CHECK(find_row(*surface, "mono_color")->command == "help set surface.mono_color");

    // set GROUP, and the short forms.
    Speeds speeds;
    const auto result = run_view_command(state, speeds, {}, "set", "raymarch");
    REQUIRE(result);
    CHECK(result->rows == *rows);
    CHECK_FALSE(result->dial);
    CHECK(*help("raymarch", state, speeds) == *rows);
    CHECK(*help("trap", state, speeds) == *help("set surface.trap", state, speeds));
    CHECK(run_view_command(state, speeds, {}, "set", "speed")->rows ==
          *help("speed", state, speeds));
}

TEST_CASE("help set FIELD: everything about it") {
    const ViewState state = in_3d();
    const std::string march = shown("set raymarch.march", state);
    CAPTURE(march);
    for (const char* part :
         {"raymarch.march: how a ray", "> escape_count", "  distance",
          "steps by the estimated distance", "the default", "3D", "set raymarch.march=distance",
          "set raymarch.march alone puts the mouse wheel"})
        CHECK(contains(march, part));
    CHECK(shown("march", state) == march);
    CHECK(shown("set march", state) == march);
    CHECK(shown("set raymarch.march=distance", state) == march);
    const std::string step = shown("raymarch.step", state);
    CHECK(contains(step, "0 to 0.05 world units"));
    CHECK(contains(step, "0 to 10"));
    ViewState changed = state;
    changed.raymarch.step = 0.01;
    CHECK(find_row(*help("raymarch.step", changed, Speeds{}), "default")->text == "0.005");

    // Every field's page, whose example works and changes the field.
    for (const FieldInfo& info : field_catalogue()) {
        if (is_group(info.path)) continue;
        CAPTURE(std::string(info.path));
        const auto rows = help(mj::format("set {}", info.path), state, Speeds{});
        REQUIRE(rows);
        const auto row = std::ranges::find(*rows, HelpRow::Kind::example, &HelpRow::kind);
        REQUIRE(row != rows->end());
        CAPTURE(row->text);
        ViewState next;
        Speeds speeds;
        const auto done = run_view_command(next, speeds, {}, "set", row->text.substr(4));
        REQUIRE(done);
        if (info.path != "frame.axes" && info.path != "frame.origin") CHECK(next != ViewState{});
    }
    CHECK(contains(shown("speed.move"), "view heights per second"));
}

TEST_CASE("a dial on a field shows its choices, or its value and useful range") {
    ViewState state = in_3d();
    state.surface.palette = SurfacePalette::fire;
    Speeds speeds;
    const auto palette = run_view_command(state, speeds, {}, "set", "surface.palette");
    REQUIRE(palette);
    REQUIRE(palette->dial);
    CHECK(palette->output == "");
    int choices = 0, marked = 0;
    const auto page = help("set surface.palette", state, speeds);
    for (const HelpRow& row : palette->rows) {
        CHECK(std::ranges::find(*page, row) != page->end()); // the same list
        if (row.kind != HelpRow::Kind::choice) continue;
        ++choices;
        marked += row.current;
        CHECK(row.setting == "surface.palette");
        CHECK(row.text.size() > 5);
        CHECK(row.current == (row.name == "fire"));
        ViewState next = state;
        CHECK(apply_setting(next, mj::format("{}={}", row.setting, row.name)));
        CHECK(value_text(next, row.setting) == row.name);
    }
    CHECK(choices == 10);
    CHECK(marked == 1);
    CHECK(contains(help_text(palette->rows), "> fire"));

    const auto shadows = run_view_command(state, speeds, {}, "set", "raymarch.shadows");
    CHECK(shadows->rows.size() == 3);
    CHECK(find_row(shadows->rows, "true")->current);
    CHECK(help_text(run_view_command(state, speeds, {}, "set", "raymarch.fov")->rows) ==
          "raymarch.fov: how wide the camera sees, top to bottom; small is a telephoto lens; now "
          "60, useful 20 to 120 degrees");
    CHECK(run_view_command(state, speeds, {}, "center", "c.im")->rows.empty());
}

TEST_CASE("help WORDS: a search of names and descriptions") {
    const ViewState state = in_3d();
    const auto shadow = help("shadow", state, Speeds{});
    REQUIRE(shadow);
    for (const char* name : {"raymarch.shadows", "raymarch.shadow_steps", "floor.shadows",
                             "lighting.soft_shadows", "lighting.softness"})
        CHECK(find_row(*shadow, name));
    CHECK_FALSE(find_row(*shadow, "raymarch.fov"));
    // Named so first.
    CHECK(find_row(*shadow, "floor.shadows") < find_row(*shadow, "lighting.softness"));
    CHECK(contains(shown("SHADOW", state), "floor.shadows"));
    CHECK(find_row(*help("depth of field", state, Speeds{}), "focus")); // a command
    CHECK_FALSE(find_row(*help("set depth of field", state, Speeds{}), "focus"));
    CHECK(find_row(*help("pitch4", state, Speeds{}), "turn"));
    // Ambiguous names list what they may be.
    CHECK(find_row(*help("mode", state, Speeds{}), "material.mode"));
    CHECK(find_row(*help("set mode", state, Speeds{}), "floor.mode"));
    CHECK(contains(shown("c", state), "center c="));
    CHECK(shown("xyzzy").starts_with("error: help: nothing mentions \"xyzzy\""));
}

TEST_CASE("palette alone: the surface's in 3D, the 2D colouring's group in 2D") {
    Speeds speeds;
    ViewState state = in_3d();
    const auto run = [&](std::string_view verb, std::string_view arguments) {
        return run_view_command(state, speeds, {}, verb, arguments);
    };
    CHECK(dial_command(*run("set", "palette")->dial) == "set surface.palette");
    CHECK(run("set", "palette=fire")->output == "surface.palette = \"fire\"");
    CHECK(run("set", "palette ocean"));
    CHECK(state.surface.palette == SurfacePalette::ocean);
    CHECK(state.palette == Palette{});
    CHECK(run("get", "palette")->output == "surface.palette = \"ocean\"");
    CHECK(run("set", "palette.frequency=0.05")->output == "palette.frequency = 0.05");
    CHECK(run("set", "palette={\"phase\": 0.5}"));
    CHECK(state.palette == Palette{0.05, 0.5});
    CHECK(shown("palette", state).starts_with("surface.palette: "));

    state.slice_dim = 2;
    const auto fire = run("set", "palette=fire");
    REQUIRE_FALSE(fire);
    CHECK(contains(fire.error().message, "palette.frequency and palette.phase"));
    const auto group = run("set", "palette");
    REQUIRE(group);
    CHECK(find_row(group->rows, "frequency"));
    CHECK(contains(help_text(group->rows), "surface.palette"));
    // As mjrender --set takes it.
    CHECK(apply_setting(state, "palette.frequency=0.1"));
    CHECK_FALSE(apply_setting(state, "palette=fire"));
}
