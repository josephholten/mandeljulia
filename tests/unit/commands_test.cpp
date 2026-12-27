#include "core/commands.hpp"
#include "core/compat.hpp"
#include "core/coordinates.hpp"
#include "core/fields.hpp"
#include "core/perturbation.hpp"
#include "core/undo.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

using namespace mj;

namespace {

// Runs a line as the console does; the message of the first error, or the output.
struct Run {
    ViewState state;
    Speeds speeds;
    Steering steering;
    std::optional<Dial> dial;

    std::string operator()(std::string_view line) {
        std::string output;
        dial.reset();
        for (const std::string& command : split_commands(line)) {
            const size_t space = command.find(' ');
            const ViewState before = state;
            const auto result = run_view_command(
                state, speeds, steering, std::string_view(command).substr(0, space),
                space == std::string::npos ? "" : std::string_view(command).substr(space));
            if (!result) {
                CHECK(state == before); // an error changes nothing
                return "error: " + result.error().message;
            }
            if (result->dial) dial = result->dial;
            output += result->output;
        }
        return output;
    }
};

Run in_3d() {
    Run run;
    run.state.slice_dim = 3;
    return run;
}

double distance(const Mat4& a, const Mat4& b) {
    double most = 0.0;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) most = std::max(most, std::abs(a[c][r] - b[c][r]));
    return most;
}
double distance(const Vec4& a, const Vec4& b) {
    double most = 0.0;
    for (int r = 0; r < 4; ++r) most = std::max(most, std::abs(a[r] - b[r]));
    return most;
}

std::string complex_round_trip(std::string_view text) {
    const auto value = parse_complex(text);
    return value ? complex_text(value->re, value->im) : "invalid";
}

} // namespace

TEST_CASE("complex values: every form, every digit") {
    CHECK(complex_round_trip("-0.7436+0.1318i") == "-0.7436+0.1318i");
    CHECK(complex_round_trip("i") == "i");
    CHECK(complex_round_trip("-i") == "-i");
    CHECK(complex_round_trip("+1") == "1");
    CHECK(complex_round_trip("0.5i-1") == "-1+0.5i");
    CHECK(complex_round_trip("1 - 2 i") == "1-2i");
    CHECK(complex_round_trip(".5-3.i") == "0.5-3i");
    CHECK(complex_round_trip("0i") == "0");
    const auto small = parse_complex("1e-3-2e-5i");
    REQUIRE(small);
    CHECK(small->re == *Decimal::parse("0.001"));
    CHECK(small->im == *Decimal::parse("-0.00002"));
    CHECK(complex_round_trip("-0.743643887037158704752191506114774"
                             "+0.131825904205311970493132056385139i") ==
          "-0.743643887037158704752191506114774+0.131825904205311970493132056385139i");
    for (const char* bad : {"", "+", "1+", "1+2", "i+i", "2x", "1e", "1e+", ".", "--1", "1i2", "."})
        CHECK_FALSE(parse_complex(bad));
}

TEST_CASE("assignments: spaces, operators, names without a value") {
    const auto list = parse_assignments("c = -0.7 + 0.1i scale*=2 fov x-=1 y=-1 -i");
    REQUIRE(list);
    CHECK(*list == std::vector<Assignment>{{"c", Assign::set, "-0.7+0.1i"},
                                           {"scale", Assign::multiply, "2"},
                                           {"fov", Assign::none, ""},
                                           {"x", Assign::subtract, "1"},
                                           {"y", Assign::set, "-1-i"}});
    CHECK(parse_assignments("  ")->empty());
    CHECK_FALSE(parse_assignments("=1"));
    CHECK_FALSE(parse_assignments("c="));
    CHECK_FALSE(parse_assignments("c:1"));
    CHECK_FALSE(parse_assignments("3=c"));
}

TEST_CASE("a line holds several commands") {
    CHECK(split_commands("look c=1; center c=0 ;; where\nget") ==
          std::vector<std::string>{"look c=1", "center c=0", "where", "get"});
    CHECK(split_commands("set function.w \"u;1\"") ==
          std::vector<std::string>{"set function.w \"u;1\""});
}

TEST_CASE("center: exact, partial, without turning") {
    Run run;
    const Mat4 axes = run.state.frame.axes;
    CHECK(run("center c=-0.743643887037158704752191506114774+0.1i scale=1e-30") == "");
    CHECK(run.state.frame.origin[2] == *Decimal::parse("-0.743643887037158704752191506114774"));
    CHECK(run.state.frame.origin[0].is_zero());
    CHECK(run.state.frame.scale == 1e-30);
    CHECK(run.state.frame.axes == axes);
    // += is exact far below a double's digits.
    run("center c.re+=1e-60 c.im-=1e-61");
    CHECK(run.state.frame.origin[2] ==
          *Decimal::parse("-0.743643887037158704752191506114774") + *Decimal::parse("1e-60"));
    CHECK(run.state.frame.origin[3] == *Decimal::parse("0.1") - *Decimal::parse("1e-61"));
    run("center scale=0.1; center scale*=3");
    CHECK(run.state.frame.scale == 0.3);
    run("center z0=i"); // c stays
    CHECK(run.state.frame.origin[1] == Decimal(1.0));
    CHECK(run.state.frame.origin[3] == *Decimal::parse("0.1") - *Decimal::parse("1e-61"));

    CHECK(run("center c=1 c.im=2") == "error: center: c.im is given twice");
    CHECK(run("center scale=1 scale=2") == "error: center: scale is given twice");
    CHECK(run("center c.re=i") == "error: center: c.re is a real number");
    CHECK(run("center scale=0").starts_with("error: center: scale must be"));
    CHECK(run("center c*=2") == "error: center: c takes =, += and -=");
    CHECK(run("center scale=1 c.im") == "error: center: c.im needs a value, c.im=...");
}

TEST_CASE("the names of the coordinates follow the formula") {
    Run run;
    CHECK(run("center x=1") == "error: center: no \"x\": this formula has z0 and c (complex, or "
                               "z0.re, z0.im, c.re, c.im)");
    CHECK(run("center q=1").starts_with("error: center: unknown name \"q\": this formula has z0"));
    run.state.formula = Formula::quaternion_julia;
    CHECK(run("center x=1 w=-2") == "");
    CHECK(to_vec4(run.state.frame.origin) == Vec4{1.0, 0.0, -0.5, -2.0});
    CHECK(run("center c=1") == "error: center: no \"c\": this formula has x, y, z, w (real)");
    CHECK(run("center x=i") == "error: center: x is a real number");
    run.state.formula = Formula::surface;
    CHECK(run("center z=1+2i w.im=3") == "");
    CHECK(to_vec4(run.state.frame.origin) == Vec4{1.0, 2.0, -0.5, 3.0});
    CHECK(run("center c=1").starts_with("error: center: no \"c\": this formula has z and w"));
}

TEST_CASE("eye: places the camera, 3D only") {
    Run flat;
    CHECK(flat("eye c=1") == "error: eye: 3D only; in 2D, center moves the view");
    Run run = in_3d();
    run("look c=1+i z0=0.3");
    const Mat4 axes = run.state.frame.axes;
    CHECK(run("eye z0=0 c=-2") == "");
    CHECK(distance(eye_position(run.state), {0.0, 0.0, -2.0, 0.0}) < 1e-15);
    CHECK(run.state.frame.axes == axes);
    // One component: the others stay to the last digit. A new scale moves the centre, not the eye.
    const Point4 origin = run.state.frame.origin;
    run("eye c.im+=0.5");
    CHECK(run.state.frame.origin[0] == origin[0]);
    CHECK(run.state.frame.origin[2] == origin[2]);
    CHECK(distance(eye_position(run.state), {0.0, 0.0, -2.0, 0.5}) < 1e-15);
    run("eye scale=0.1");
    CHECK(distance(eye_position(run.state), {0.0, 0.0, -2.0, 0.5}) < 1e-15);
}

TEST_CASE("look: the four faces, up and hidden") {
    Run run = in_3d();
    const Point4 origin = run.state.frame.origin;
    for (const auto& [command, direction] :
         {std::pair{"look c=1", Vec4{0, 0, 1, 0}}, std::pair{"look c=-1", Vec4{0, 0, -1, 0}},
          std::pair{"look c=i", Vec4{0, 0, 0, 1}}, std::pair{"look z0=i", Vec4{0, 1, 0, 0}},
          std::pair{"look z0=1 c=1+i", Vec4{1, 0, 1, 1}}}) {
        CHECK(run(command) == "");
        CHECK(run.state.frame.axes == looking_toward(direction));
        CHECK(run.state.frame.origin == origin); // orbiting: the centre stays
    }
    run("look c=1 up=-c.im");
    CHECK(distance(run.state.frame.axes[2], {0, 0, 1, 0}) == 0.0);
    CHECK(distance(run.state.frame.axes[1], {0, 0, 0, -1}) == 0.0);
    CHECK(determinant(run.state.frame.axes) == doctest::Approx(1.0));
    run("look c=1 up.z0=1+i hidden=c.im"); // up need not be perpendicular or a unit vector
    CHECK(run.state.frame.axes[1][0] == doctest::Approx(std::sqrt(0.5)));
    CHECK(distance(run.state.frame.axes[3], {0, 0, 0, 1}) < 1e-15);
    CHECK(orthonormality_error(run.state.frame.axes) < 1e-15);
    CHECK(determinant(run.state.frame.axes) == doctest::Approx(1.0));
    // hidden alone, as it is by default: the default axes.
    run("look c=1");
    const Mat4 plain = run.state.frame.axes;
    run("look c=1 hidden=c.im");
    CHECK(distance(run.state.frame.axes, plain) == 0.0);

    // Flying: the eye stays instead.
    run.steering.pivot = Pivot::eye;
    const Vec4 eye = eye_position(run.state);
    run("look c=-1+0.2i");
    CHECK(distance(eye_position(run.state), eye) < 1e-15);

    CHECK(run("look z0=0") == "error: look: the direction is 0");
    CHECK(run("look up=c.im").starts_with("error: look: expected a direction"));
    CHECK(run("look c=1 up=c.re").starts_with("error: look: up and hidden must point apart"));
    CHECK(run("look c=1 up=c").starts_with("error: look: up is an axis, up=z0.im"));
    CHECK(run("look c=1 up=c.im up.c=1") == "error: look: up is given twice");
    CHECK(run("look c").starts_with("error: look: c needs a value"));
}

TEST_CASE("look at: turns to a point, the eye fixed, which becomes the centre") {
    Run run = in_3d();
    run("look c=1; center z0=0.1 c=-0.5");
    const Vec4 eye = eye_position(run.state);
    const Mat4 axes = run.state.frame.axes;
    CHECK(run("look at c=-0.75") == "");
    CHECK(distance(eye_position(run.state), eye) < 1e-14);
    CHECK(run.state.frame.origin == Point4{0.1, 0.0, -0.75, 0.0}); // z0 is the centre's
    CHECK(distance(run.state.frame.axes, axes) < 1e-12);           // it lay straight ahead
    run("look at z0=0.4+0.2i");
    CHECK(distance(eye_position(run.state), eye) < 1e-14);
    CHECK(orthonormality_error(run.state.frame.axes) < 1e-12);
    // The point is in the slice (axes z0 and c.re), which stays.
    CHECK(distance(run.state.frame.axes[3], axes[3]) < 1e-12);
    // Behind the eye.
    run("look c=1; center z0=0 c=0; look at c=-100");
    CHECK(distance(run.state.frame.axes[2], {0, 0, -1, 0}) < 1e-12);
    Run flat;
    CHECK(flat("look at c=1").starts_with("error: look at: 3D only"));
}

TEST_CASE("turn: signs are the keys', quarter turns are exact") {
    Run run = in_3d();
    run.state.frame.axes = identity4();
    run("turn yaw=90"); // right: forward becomes the old right
    CHECK(run.state.frame.axes[2] == Vec4{1, 0, 0, 0});
    run("turn yaw=-90");
    CHECK(run.state.frame.axes == identity4());
    run("turn pitch=90"); // up
    CHECK(run.state.frame.axes[2] == Vec4{0, 1, 0, 0});
    run("turn pitch=-90 roll=90"); // E: the viewer's up goes to the right
    CHECK(run.state.frame.axes[1] == Vec4{1, 0, 0, 0});
    run("turn roll=-90 yaw4=90");
    CHECK(run.state.frame.axes[3] == Vec4{1, 0, 0, 0});
    run("turn yaw4=-90 pitch4=90");
    CHECK(run.state.frame.axes[3] == Vec4{0, 1, 0, 0});
    run("turn pitch4=-90 roll4=90");
    CHECK(run.state.frame.axes[3] == Vec4{0, 0, 1, 0});
    run("turn roll4=-90");
    CHECK(run.state.frame.axes == identity4());
    // In the order written.
    Run a = in_3d(), b = in_3d();
    a("turn yaw=30 pitch=40");
    b("turn yaw=30; turn pitch=40");
    CHECK(a.state == b.state);
    b("turn pitch=-40 yaw=-30");
    CHECK(distance(b.state.frame.axes, ViewState{}.frame.axes) < 1e-15);

    CHECK(run("turn yaw=1 yaw=2") == "error: turn: yaw is given twice");
    CHECK(run("turn jaw=1").starts_with("error: turn: unknown name \"jaw\" (there are yaw,"));
    CHECK(run("turn yaw=i") == "error: turn: yaw takes degrees, yaw=90");
    CHECK(run("turn yaw+=1") == "error: turn: yaw takes degrees, yaw=90");
    CHECK(run("turn yaw=1 pitch") == "error: turn: pitch needs a value");
    run.steering.upright = true;
    CHECK(run("turn roll=10") == "upright: the view does not roll");
}

TEST_CASE("where: the commands bring the view back, wherever they are pasted") {
    std::mt19937_64 rng(11);
    std::uniform_real_distribution<double> angle(-180.0, 180.0);
    for (const Formula formula :
         {Formula::complex_pair, Formula::quaternion_mandelbrot, Formula::surface})
        for (int trial = 0; trial < 60; ++trial) {
            Run from;
            from.state.formula = formula;
            from.state.slice_dim = 2 + trial % 2;
            from.state.frame.origin[2] =
                *Decimal::parse("-0.743643887037158704752191506114774912345678901234567890123");
            from.state.frame.scale = std::pow(10.0, -trial % 40);
            for (const std::string_view name : k_turn_names)
                if (trial > 5) turn_by_degrees(from.state, name, angle(rng), {});
            Run to;
            to.state.formula = formula;
            to.state.slice_dim = 3;
            to("center z0=3 c=1+i; turn yaw=20 roll4=70");
            // Flying or not, upright or not.
            to.steering = {trial % 3 == 0 ? Pivot::eye : Pivot::centre, false};
            const std::string line = from("where");
            CHECK(to(line) == mj::format("slice = {}", from.state.slice_dim));
            CHECK(to.state.slice_dim == from.state.slice_dim);
            CHECK(to.state.frame.origin == from.state.frame.origin);
            CHECK(to.state.frame.scale == from.state.frame.scale);
            CHECK(distance(to.state.frame.axes, from.state.frame.axes) < 2e-15);
        }
    Run plain;
    CHECK(plain("where") == "set slice=2; look z0=1 up.c=i; center z0=0 c=-0.5 scale=1.25");
}

TEST_CASE("set: operators, short names, speeds") {
    Run run;
    CHECK(run("set fov=70") == "raymarch.fov = 70.0");
    run("set fov+=0.1; set fov += 0.2");
    CHECK(run.state.raymarch.fov == 70.3); // in decimal
    run("set raymarch.fov/=2");
    CHECK(run.state.raymarch.fov == doctest::Approx(35.15));
    run("set iterations*=1.501");
    CHECK(run.state.max_iterations == 751); // 750.5
    CHECK(run("set fov*=100").starts_with("error: set: raymarch.fov: must be in [1, 179]"));
    CHECK(run("set march+=1") == "error: set: raymarch.march is not a number: only = works");
    // As before: JSON with spaces, bare words, KEY VALUE, negative values.
    CHECK(run("set light.position [0, 1, -2, 0]") ==
          "light.position = [\"0.0\", \"1.0\", \"-2.0\", \"0.0\"]");
    CHECK(run("set march distance") == "raymarch.march = \"distance\"");
    CHECK(run("set camera.exposure -0.5") == "camera.exposure = -0.5");
    CHECK(run("set function.w=u^2 + 1").find("u^2 + 1") != std::string::npos);
    CHECK(run("set nonsense=1") == "error: set: unknown name \"nonsense\"");

    const std::string mode = run("set mode=glass");
    CHECK(mode == "error: set: \"mode\" may be floor.mode, material.mode");
    CHECK(run("set c=-0.7").starts_with("error: set: c is a coordinate of the view: center c="));
    CHECK(run("get fov").starts_with("raymarch.fov = "));
    CHECK(run("reset fov") == "raymarch.fov = 60.0");

    const ViewState before = run.state;
    CHECK(run("set speed.move=2") == "speed.move = 2 view heights per second");
    CHECK(run("set speed.turn*=0.3") == "speed.turn = 0.3 radians per second");
    CHECK(run.speeds == Speeds{2.0, 0.3});
    CHECK(run("set speed.move=50") == "error: set: speed.move must be in [0.01, 20]");
    CHECK(run("set speed=1") == "error: set: speed.move or speed.turn");
    run("reset speed");
    CHECK(run.speeds == Speeds{});
    CHECK(run.state == before); // not the view's
}

TEST_CASE("a name without a value starts a dial") {
    Run run;
    const auto starts = [&](std::string_view line) {
        const std::string output = run(line);
        CHECK(output == "");
        return run.dial ? dial_command(*run.dial) : "none";
    };
    CHECK(starts("set fov") == "set raymarch.fov");
    CHECK(starts("center c.im") == "center c.im");
    CHECK(starts("center scale") == "center scale");
    CHECK(starts("turn yaw4") == "turn yaw4");
    CHECK(starts("set speed.move") == "set speed.move");
    CHECK(run("center c") ==
          "error: center: the wheel changes one number: center c.re or center c.im");
    CHECK(run("set light.position").starts_with("error: set: light.position is not one value"));
    CHECK(run("set fov=") == "error: set: raymarch.fov needs a value");
}

TEST_CASE("dials: steps by range, zoom and kind") {
    Run run;
    const auto step = [&](std::string_view command, double steps) {
        REQUIRE(run(command) == "");
        REQUIRE(run.dial);
        const auto turned = turn_dial(*run.dial, run.state, run.speeds, run.steering, steps);
        return turned ? dial_text(*run.dial, run.state, run.speeds)
                      : "error: " + turned.error().message;
    };
    CHECK(step("set fov", 1.0) == "raymarch.fov 61");    // a hundredth of the useful range
    CHECK(step("set fov", -0.1) == "raymarch.fov 60.9"); // Ctrl
    CHECK(step("set fov", 1000.0) == "raymarch.fov 179");
    CHECK(step("set material.roughness", 1.0) == "material.roughness 0.19");
    CHECK(step("set exposure", -1.0) == "camera.exposure -0.1");
    CHECK(step("set raymarch.step", 1.0) == "raymarch.step 0.0055");
    CHECK(step("set raymarch.step", -20.0) == "raymarch.step 0");
    CHECK(step("set raymarch.step", 300.0) == "raymarch.step 0.15");     // past the useful range
    CHECK(step("set focus_distance", 1.0) == "lens.focus_distance 3.3"); // decades: scaled
    REQUIRE(run("set focus_distance=0") != "");
    CHECK(step("set focus_distance", 1.0) == "lens.focus_distance 0.055"); // off 0
    CHECK(step("set iterations", 1.0) == "iterations 550");
    CHECK(step("set power", 1.0) == "power 3");
    CHECK(step("set power", -5.0) == "power 2");
    CHECK(step("set march", 1.0) == "raymarch.march distance");
    CHECK(step("set march", 1.0) == "raymarch.march escape_count"); // round
    CHECK(step("set raymarch.shadows", -1.0) == "raymarch.shadows false");
    CHECK(step("set speed.turn", 1.0) == "speed.turn 1.1");
    CHECK(step("turn yaw4", 3.0) == "yaw4 +6 deg");
    run.state.slice_dim = 3;
    const Vec4 eye = eye_position(run.state);
    step("eye c.re", 1.0);
    CHECK(eye_position(run.state)[2] == doctest::Approx(eye[2] + 0.05));
    run.state.slice_dim = 2; // which has no eye
    CHECK_FALSE(turn_dial(*run.dial, run.state, run.speeds, run.steering, 1.0));

    // Ten fine steps are one coarse one, for values that go by whole steps too.
    REQUIRE(run("set power=5; set power") == "power = 5");
    for (int i = 0; i < 10; ++i)
        REQUIRE(turn_dial(*run.dial, run.state, run.speeds, run.steering, 0.1));
    CHECK(run.state.power == 6);
    REQUIRE(run("set surface.palette") == "");
    for (int i = 0; i < 10; ++i)
        REQUIRE(turn_dial(*run.dial, run.state, run.speeds, run.steering, 0.1));
    CHECK(run.state.surface.palette == SurfacePalette::electric);

    // A position goes by the view's size, exactly.
    run("center c=-0.5 scale=1e-25");
    CHECK(step("center c.im", 1.0).starts_with("c.im 4e-27"));
    CHECK(run.state.frame.origin[3] == *Decimal::parse("4e-27"));
    // Another formula has no c.im.
    REQUIRE(run("center c.im") == "");
    run.state.formula = Formula::quaternion_julia;
    CHECK_FALSE(turn_dial(*run.dial, run.state, run.speeds, run.steering, 1.0));
}

TEST_CASE("the dials used: Tab goes round, starting one again does not double it") {
    Dials dials;
    CHECK_FALSE(dials.next());
    CHECK_FALSE(dials.active());
    for (const char* name : {"raymarch.fov", "power", "camera.exposure", "power"})
        dials.start({Dial::Kind::field, name, 0.0, 0.0});
    CHECK(dials.all().size() == 3);
    CHECK(dials.active()->name == "power");
    dials.release();
    CHECK_FALSE(dials.active());
    dials.next();
    CHECK(dials.active()->name == "power");
    dials.next();
    CHECK(dials.active()->name == "camera.exposure");
    dials.next();
    CHECK(dials.active()->name == "raymarch.fov");
    dials.next();
    CHECK(dials.active()->name == "power");
}

TEST_CASE("every field that is one number has a dial that moves both ways") {
    for (const std::string& path : field_paths()) {
        ViewState state;
        const auto field = number_field(state, path);
        if (!field) continue;
        CAPTURE(path);
        Speeds speeds;
        Dial dial{Dial::Kind::field, path, 0.0, 0.0};
        for (int i = 0; i < 3; ++i) REQUIRE(turn_dial(dial, state, speeds, {}, 1.0));
        const double up = number_field(state, path)->value;
        for (int i = 0; i < 2; ++i) REQUIRE(turn_dial(dial, state, speeds, {}, -1.0));
        const double down = number_field(state, path)->value;
        if (field->kind == NumberField::Kind::real || field->kind == NumberField::Kind::integer) {
            CHECK(up >= field->value);
            CHECK(down < up);
        }
        CHECK(down >= field->min);
        CHECK(up <= field->max);
    }
}

TEST_CASE("completion: commands, fields, short names, coordinates") {
    constexpr std::string_view verbs[] = {"center", "clear", "set"};
    const ViewState state;
    const auto complete = [&](std::string_view text) {
        return complete_command(text, state, verbs).candidates;
    };
    using Names = std::vector<std::string>;
    CHECK(complete("c") == Names{"center", "clear"});
    CHECK(complete("where; s") == Names{"set"});
    CHECK(complete("set raymarch.f") == Names{"raymarch.fov"});
    CHECK(complete("set fov") == Names{"raymarch.fov"});
    CHECK(complete("set speed") == Names{"speed.move", "speed.turn"});
    CHECK(complete("set raymarch.fov 3").empty());
    CHECK(complete("center c=1 sc") == Names{"scale"});
    CHECK(complete("look c=1 up.c") == Names{"up.c", "up.c.re", "up.c.im"});
    CHECK(complete("turn yaw=3 r") == Names{"roll", "roll4"});
    CHECK(complete_command("set fov", state, verbs).start == 4);
}

TEST_CASE("undo: a gesture is a step, mj's own changes are none") {
    ViewState state;
    UndoHistory history;
    history.observe(state, 0.0, false);
    CHECK_FALSE(history.undo());
    // A drag with a long pause in it.
    for (const double time : {1.0, 1.1, 3.0, 3.1}) {
        state.frame.scale *= 0.9;
        history.observe(state, time, true);
    }
    history.observe(state, 3.2, false);
    // A wheel burst, and another after a pause.
    for (const double time : {3.3, 3.5, 3.9, 5.0}) {
        state.raymarch.fov += 1.0;
        history.observe(state, time, false);
        history.observe(state, time + 0.05, false);
        history.observe(state, time + 0.45, false);
        if (time == 3.9) history.observe(state, 4.6, false);
    }
    CHECK(history.steps() == 3);
    state.lens.focus_distance = 9.0; // the autofocus lock
    history.absorb(state);
    history.observe(state, 6.0, false);
    CHECK(history.steps() == 3);
    // Two commands in quick succession.
    for (const double exposure : {1.0, 2.0}) {
        history.end_gesture();
        state.camera.exposure = exposure;
        history.observe(state, 7.0, false);
        history.end_gesture();
    }
    CHECK(history.steps() == 5);
    CHECK(history.undo()->camera.exposure == 1.0);
    CHECK(history.undo()->camera.exposure == 0.0);
    CHECK(history.undo()->raymarch.fov == 63.0);
    CHECK(history.undo()->raymarch.fov == 60.0);
    CHECK(history.undo() == ViewState{});
    CHECK_FALSE(history.undo());

    // Bounded, and it survives a reload as text.
    for (int i = 0; i < 150; ++i) {
        state.max_iterations = 1000 + i;
        history.observe(state, 10.0 + i, false);
        history.observe(state, 10.6 + i, false);
    }
    CHECK(history.steps() == UndoHistory::k_max_steps);
    UndoHistory reloaded;
    reloaded.restore(history.save(), state);
    CHECK(reloaded.steps() == UndoHistory::k_max_steps);
    CHECK(reloaded.undo()->max_iterations == 1148);
}
