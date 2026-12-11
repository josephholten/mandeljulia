#include "core/state.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <numbers>
#include <random>

using namespace mj;

TEST_CASE("to_json / apply_json round-trips exactly") {
    ViewState state;
    state.frame.origin = {0.1, -1.0 / 3.0, -0.7453, 0.1127};
    state.frame.axes = rotate_local(state.frame.axes, 0, 2, 0.123456789);
    state.frame.scale = 1.0e-7 / 3.0;
    state.max_iterations = 12345;
    state.bailout = 1e3;
    state.palette = {0.0175, 0.25};

    ViewState loaded;
    REQUIRE(apply_json(loaded, to_json(state)));
    CHECK(loaded == state);
}

TEST_CASE("partial files layer on top of the current state") {
    ViewState state;
    state.max_iterations = 777;
    REQUIRE(apply_json(state, R"({"palette": {"phase": 0.5}})"));
    CHECK(state.max_iterations == 777);
    CHECK(state.palette.phase == 0.5);
    CHECK(state.palette.frequency == ViewState{}.palette.frequency);
}

TEST_CASE("coordinates accept decimal strings and numbers") {
    ViewState state;
    REQUIRE(apply_json(state, R"({"frame": {"origin": ["0.25", 0, "-1e-3", 2], "scale": "0.5"}})"));
    CHECK(to_vec4(state.frame.origin) == Vec4{0.25, 0.0, -1e-3, 2.0});
    CHECK(state.frame.scale == 0.5);
}

TEST_CASE("invalid input is rejected and leaves the state unchanged") {
    const ViewState original;
    const char* cases[] = {
        R"({"iterations": 0})",
        R"({"iteration": 10})",
        R"({"bailout": 1.5})",
        R"({"frame": {"scale": "-1"}})",
        R"({"frame": {"origin": ["0", "x", "0", "0"]}})",
        R"({"frame": {"axes": [[1,0,0,0],[1,0,0,0],[0,0,1,0],[0,0,0,1]]}})",
        R"({"formula": "buffalo"})",
        R"({"power": 1})",
        R"({"function": {"w": 2}})",
        R"({"function": {"domain": [1, -1, -1, 1]}})",
        R"({"function": {"resolution": 1}})",
        R"({"function": {"target": "spherical"}})",
        R"({"schema": 2})",
        R"([1, 2])",
        R"({"iterations": 10,)",
    };
    for (const char* json : cases) {
        CAPTURE(json);
        ViewState state = original;
        auto result = apply_json(state, json);
        CHECK_FALSE(result);
        CHECK(state == original);
    }
}

TEST_CASE("nearly orthonormal hand-written axes are cleaned up") {
    ViewState state;
    REQUIRE(
        apply_json(state, R"({"frame": {"axes": [[0.7071, 0.7071, 0, 0], [-0.7071, 0.7071, 0, 0],
                                                      [0, 0, 1, 0], [0, 0, 0, 1]]}})"));
    CHECK(orthonormality_error(state.frame.axes) < 1e-14);
}

TEST_CASE("the example state files load") {
    for (const auto& entry : std::filesystem::directory_iterator(MJ_STATES_DIR)) {
        CAPTURE(entry.path().string());
        CHECK(load_state_file(entry.path()));
    }
}

TEST_CASE("random states round-trip exactly") {
    std::mt19937_64 rng(12345);
    std::uniform_real_distribution<double> any(-1e3, 1e3);
    std::uniform_real_distribution<double> angle(-3.2, 3.2);
    for (int trial = 0; trial < 200; ++trial) {
        ViewState state;
        for (Decimal& x : state.frame.origin) x = any(rng) * std::pow(10.0, -trial % 30);
        for (int i = 0; i < 4; ++i)
            for (int j = i + 1; j < 4; ++j)
                state.frame.axes = rotate_local(state.frame.axes, i, j, angle(rng));
        state.frame.scale = std::abs(any(rng)) * std::pow(10.0, -trial % 30) + 1e-300;
        state.slice_dim = 2 + trial % 2;
        state.max_iterations = 1 + static_cast<int>(rng() % 1'000'000);
        state.bailout = 2.0 + std::abs(any(rng));
        state.palette = {std::abs(any(rng)) / 10.0, any(rng)};
        state.raymarch.fov = 1.0 + std::abs(any(rng)) / 6.0;
        state.raymarch.step = 1e-6 + std::abs(any(rng)) / 1e3;
        state.raymarch.shadows = trial % 3 == 0;
        state.raymarch.march = trial % 2 ? MarchStep::distance : MarchStep::escape_count;
        state.raymarch.normal = trial % 5 ? SurfaceNormal::escape : SurfaceNormal::shading_limit;
        for (double& x : state.light.position) x = any(rng);
        ViewState read;
        REQUIRE(apply_json(read, to_json(state)));
        CHECK(read == state);
    }
}

TEST_CASE("errors name the offending field") {
    ViewState state;
    auto unknown = apply_json(state, R"({"palette": {"frequncy": 0.1}})");
    REQUIRE_FALSE(unknown);
    CHECK(unknown.error().message == "palette.frequncy: unknown key");
    auto bad = apply_json(state, R"({"frame": {"origin": ["0", "0", "x", "0"]}})");
    REQUIRE_FALSE(bad);
    CHECK(bad.error().message.starts_with("frame.origin[2]:"));
}

TEST_CASE("command-line settings") {
    ViewState state;
    REQUIRE(apply_setting(state, "raymarch.march=distance")); // bare word: a string
    CHECK(state.raymarch.march == MarchStep::distance);
    REQUIRE(apply_setting(state, "iterations=123"));
    CHECK(state.max_iterations == 123);
    REQUIRE(apply_setting(state, "raymarch.shadows=false"));
    CHECK_FALSE(state.raymarch.shadows);
    REQUIRE(apply_setting(state, "light.position=[\"1\",\"2\",\"3\",\"4\"]"));
    CHECK(state.light.position == Vec4{1, 2, 3, 4});
    REQUIRE(apply_setting(state, "frame.scale=0.01"));
    CHECK(state.frame.scale == 0.01);
    const ViewState before = state;
    CHECK_FALSE(apply_setting(state, "raymarch.normals=escape"));
    CHECK_FALSE(apply_setting(state, "iterations=many"));
    CHECK_FALSE(apply_setting(state, "no_equals_sign"));
    CHECK(state == before);
}

TEST_CASE("the complex function view's fields") {
    ViewState state;
    CHECK(state.formula == Formula::complex_pair); // existing states are unchanged
    state.formula = Formula::surface;
    state.function.z = "exp(u)";
    state.function.w = "\"quoted\" \\ and a\ttab"; // not an expression; text is kept as is
    state.function.domain = {-4.0, 1.5, -0.25, 6.3};
    state.function.target = FunctionTarget::log_polar;
    state.function.band = SliceBand::only;
    state.function.band_center = -0.3;
    ViewState read;
    REQUIRE(apply_json(read, to_json(state)));
    CHECK(read == state);

    REQUIRE(apply_setting(state, "function.w=gamma(u)/(u^2+1)"));
    CHECK(state.function.w == "gamma(u)/(u^2+1)");
    REQUIRE(apply_setting(state, "formula=surface"));
    REQUIRE(apply_setting(state, "function.target=polar"));
    CHECK(state.function.target == FunctionTarget::polar);
    auto bad = apply_json(state, R"({"function": {"domain": [0, 0, -1, 1]}})");
    REQUIRE_FALSE(bad);
    CHECK(bad.error().message.starts_with("function.domain:"));
}

TEST_CASE("the quaternion formulas' fields") {
    // A state without them loads as before, with Jan's defaults.
    ViewState old;
    REQUIRE(apply_json(old, R"({"schema": 1, "slice": 3, "iterations": 300})"));
    CHECK(old.formula == Formula::complex_pair);
    CHECK(old.fixed == OrbitFixed{});
    CHECK(old.fixed.c == Vec4{-0.2, 0.7, 0.0, 0.3});
    CHECK(algebra(old.formula) == Algebra::none);

    ViewState state;
    state.formula = Formula::quaternion_julia;
    state.fixed.c = {0.36, 0.48, 0.0, -0.2};
    state.fixed.z0 = {0.1, -1.0 / 3.0, 0.0, 1e-9};
    ViewState read;
    REQUIRE(apply_json(read, to_json(state)));
    CHECK(read == state);
    CHECK(algebra(read.formula) == Algebra::quaternion);
    CHECK(is_julia(read.formula));

    // The console's `set` goes through apply_setting.
    REQUIRE(apply_setting(state, "formula=quaternion_mandelbrot"));
    CHECK_FALSE(is_julia(state.formula));
    REQUIRE(apply_setting(state, "fixed.z0=[0, 0.5, 0, -0.25]"));
    CHECK(state.fixed.z0 == Vec4{0, 0.5, 0, -0.25});
    CHECK(field_json(state, "formula") == "\"quaternion_mandelbrot\"");
    CHECK_FALSE(apply_setting(state, "formula=quaternions"));
}

TEST_CASE("the other formulas' fields") {
    ViewState old;
    REQUIRE(apply_json(old, R"({"schema": 1, "formula": "complex_pair"})"));
    CHECK(old.power == 2);
    CHECK(algebra(old) == Algebra::none); // deep zoom and the complex pair's shaders

    ViewState state;
    REQUIRE(apply_setting(state, "power=5"));
    CHECK(algebra(state) == Algebra::power);
    CHECK_FALSE(apply_setting(state, "power=1"));
    CHECK_FALSE(apply_setting(state, "power=17"));
    const std::pair<const char*, Algebra> formulas[] = {
        {"burning_ship", Algebra::burning_ship},
        {"tricorn", Algebra::tricorn},
        {"bicomplex_mandelbrot", Algebra::bicomplex},
        {"bicomplex_julia", Algebra::bicomplex},
        {"bristorbrot_mandelbrot", Algebra::bristorbrot},
        {"bristorbrot_julia", Algebra::bristorbrot},
    };
    for (const auto& [name, expected] : formulas) {
        CAPTURE(name);
        REQUIRE(apply_setting(state, std::string("formula=") + name));
        CHECK(algebra(state) == expected);
        ViewState read;
        REQUIRE(apply_json(read, to_json(state)));
        CHECK(read == state);
    }
    CHECK(is_julia(state.formula));
    CHECK(is_pair(Algebra::tricorn));
    CHECK_FALSE(is_pair(Algebra::bicomplex));
}

TEST_CASE("one field as JSON, as apply_setting takes it") {
    ViewState state;
    state.raymarch.step = 0.01;
    state.surface.color_mode = ColorMode::period;
    CHECK(field_json(state, "raymarch.step") == "0.01");
    CHECK(field_json(state, "surface.color_mode") == "\"period\"");
    CHECK(field_json(state, "frame.origin") == "[\"0\", \"0\", \"-0.5\", \"0\"]");
    CHECK_FALSE(field_json(state, "raymarch.stepp"));
    CHECK_FALSE(field_json(state, "raymarch.step.x"));
    // Fields and objects restore themselves from their JSON.
    for (const char* path : {"raymarch.step", "surface", "frame.axes", "light.position"}) {
        ViewState other;
        const auto json = field_json(state, path);
        REQUIRE(json);
        REQUIRE(apply_setting(other, std::string(path) + "=" + *json));
        CHECK(field_json(other, path) == json);
    }
}

TEST_CASE("the autofocus lock's fields") {
    ViewState state;
    state.lens.depth_of_field = true;
    state.lens.autofocus = true;
    state.lens.focus_point = {0.25, 1.0 / 3.0};
    state.lens.focus_distance = 1.0 / 7.0;
    ViewState loaded;
    REQUIRE(apply_json(loaded, to_json(state)));
    CHECK(loaded == state);
    REQUIRE(apply_setting(loaded, "lens.focus_point.y=0.75"));
    CHECK(loaded.lens.focus_point == ScreenPoint{0.25, 0.75});
    CHECK_FALSE(apply_setting(loaded, "lens.focus_point.x=1.5")); // within the image

    // States from before the lock: off, at the centre.
    ViewState old;
    REQUIRE(apply_json(old, R"({"lens": {"depth_of_field": true, "focus_distance": 1.9}})"));
    CHECK_FALSE(old.lens.autofocus);
    CHECK(old.lens.focus_point == ScreenPoint{0.5, 0.5});
    CHECK(old.lens.focus_distance == 1.9);
}

TEST_CASE("section mode puts the divider in front of the eye") {
    ViewState state;
    state.slice_dim = 3;
    const ViewState before = state;
    place_section(state);
    CHECK(state == before); // off by default: Jan's divider stays where the file puts it
    state.divider.follow_camera = true;
    state.divider.depth = 1.0;
    place_section(state);
    CHECK(state.divider.point == to_vec4(state.frame.origin)); // through the point looked at
    CHECK(state.divider.normal == state.frame.axes[2]);
    state.divider.depth = 0.0;
    place_section(state);
    const double eye_distance =
        state.frame.scale / std::tan(state.raymarch.fov * std::numbers::pi / 360.0);
    const Vec4 eye = to_vec4(state.frame.origin) + (-eye_distance) * state.frame.axes[2];
    for (size_t i = 0; i < 4; ++i) CHECK(state.divider.point[i] == doctest::Approx(eye[i]));
}
