#include "core/path.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <numbers>

using namespace mj;

namespace {

Path parse(std::string_view json) {
    auto path = parse_path(json, MJ_STATES_DIR);
    REQUIRE_MESSAGE(path, (path ? "" : path.error().message));
    return *path;
}

void check_close(const Mat4& a, const Mat4& b, double tolerance = 1e-9) {
    for (int c = 0; c < 4; ++c)
        for (int i = 0; i < 4; ++i) CHECK(a[c][i] == doctest::Approx(b[c][i]).epsilon(tolerance));
}

} // namespace

TEST_CASE("paths: keys build on each other, endpoints are exact") {
    const Path path = parse(R"({"schema": 1, "fps": 10, "base": "mandelbrot.json", "keys": [
        {"t": 0},
        {"t": 2, "zoom": 100, "state": {"iterations": 1000}},
        {"t": 3, "move": [0, 0, 0, 0.5], "ease": "in_out"}]})");
    REQUIRE(path.keys.size() == 3);
    CHECK(path.frame_count() == 31);
    const ViewState& base = path.keys[0].state;
    CHECK(path.keys[1].state.frame.scale == doctest::Approx(base.frame.scale / 100));
    CHECK(path.keys[1].state.max_iterations == 1000);
    CHECK(path.keys[2].state.max_iterations == 1000); // carried over
    for (const Keyframe& key : path.keys) CHECK(state_at(path, key.time) == key.state);
    CHECK(state_at(path, -5.0) == path.keys.front().state);
    CHECK(state_at(path, 99.0) == path.keys.back().state);
}

TEST_CASE("paths: zooms are geometric and keep a fixed point on screen") {
    ViewState a;
    ViewState b = a;
    // Zoom by 1e6 about the point p = origin + 0.5 scale axes[0] (half a view height right).
    const Vec4 p = to_vec4(a.frame.origin) + (0.5 * a.frame.scale) * a.frame.axes[0];
    b.frame.scale = a.frame.scale * 1e-6;
    b.frame.origin = to_point4(p + (-0.5 * b.frame.scale) * b.frame.axes[0]);
    for (double s : {0.0, 0.1, 0.5, 0.77, 1.0}) {
        const ViewState m = interpolate(a, b, b.frame.axes, {}, s);
        CHECK(std::log(m.frame.scale) ==
              doctest::Approx(std::log(a.frame.scale) + s * std::log(1e-6)));
        // p is still half a view height right of the centre.
        const Vec4 seen = to_vec4(m.frame.origin) + (0.5 * m.frame.scale) * m.frame.axes[0];
        for (int k = 0; k < 4; ++k) CHECK(seen[k] == doctest::Approx(p[k]).epsilon(1e-12));
    }
}

TEST_CASE("paths: relative rotations beyond 180 degrees and easing") {
    const Path path = parse(R"({"keys": [{"t": 0}, {"t": 4, "rotate": [[0, 3, 360]]}]})");
    const Mat4 start = path.keys[0].state.frame.axes;
    check_close(path.keys[1].state.frame.axes, start, 1e-12); // a full turn
    // Halfway (linear) is half a turn, not the identity a geodesic would give.
    check_close(state_at(path, 2.0).frame.axes, rotate_local(start, 0, 3, std::numbers::pi));
    check_close(state_at(path, 1.0).frame.axes, rotate_local(start, 0, 3, std::numbers::pi / 2));

    const Path eased =
        parse(R"({"keys": [{"t": 0}, {"t": 2, "rotate": [[1, 2, 90]], "ease": "in_out"}]})");
    // in_out: slow at both ends, half way at the midpoint.
    check_close(state_at(eased, 1.0).frame.axes,
                rotate_local(eased.keys[0].state.frame.axes, 1, 2, std::numbers::pi / 4));
    const double early = 0.5 - 0.5 * std::cos(std::numbers::pi * 0.1);
    check_close(state_at(eased, 0.2).frame.axes,
                rotate_local(eased.keys[0].state.frame.axes, 1, 2, early * std::numbers::pi / 2));
}

TEST_CASE("paths: other fields interpolate by kind") {
    const Path path = parse(R"({"keys": [
        {"t": 0, "state": {"iterations": 100, "slice": 2, "raymarch": {"fov": 40}}},
        {"t": 1, "state": {"iterations": 200, "slice": 3, "raymarch": {"fov": 80, "shadows": false}}}]})");
    const ViewState m = state_at(path, 0.25);
    CHECK(m.max_iterations == 125);
    CHECK(m.raymarch.fov == doctest::Approx(50.0));
    CHECK(m.raymarch.shadows); // switches at the key
    CHECK(m.slice_dim == 2);   // rounds: switches half way

    // The autofocus lock switches at the key; its point moves.
    const Path focus = parse(R"({"keys": [
        {"t": 0, "state": {"lens": {"focus_point": {"x": 0.2, "y": 0.5}}}},
        {"t": 1, "state": {"lens": {"autofocus": true, "focus_point": {"x": 0.6, "y": 0.9}}}}]})");
    const Lens lens = state_at(focus, 0.5).lens;
    CHECK_FALSE(lens.autofocus);
    CHECK(lens.focus_point.x == doctest::Approx(0.4));
    CHECK(lens.focus_point.y == doctest::Approx(0.7));
    CHECK(state_at(focus, 1.0).lens.autofocus);
}

TEST_CASE("paths: errors name the key") {
    auto bad = [](std::string_view json) {
        auto path = parse_path(json, MJ_STATES_DIR);
        REQUIRE_FALSE(path);
        return path.error().message;
    };
    CHECK(bad(R"({"keys": []})").find("keys") != std::string::npos);
    CHECK(bad(R"({"keys": [{"t": 1}, {"t": 1}]})").find("keys[1].t") != std::string::npos);
    CHECK(bad(R"({"keys": [{"t": 0, "rotate": [[0, 0, 5]]}]})").find("keys[0].rotate") !=
          std::string::npos);
    CHECK(bad(R"({"keys": [{"t": 0, "state": {"iterations": "x"}}]})").find("keys[0].state") !=
          std::string::npos);
    CHECK(bad(R"({"keys": [{"t": 0, "zom": 2}]})").find("unknown") != std::string::npos);
}

TEST_CASE("paths: appending keyframes (the viewer's K)") {
    const auto file = std::filesystem::temp_directory_path() / "mj_path_test.path.json";
    std::filesystem::remove(file);
    ViewState a;
    ViewState b = a;
    b.frame.scale *= 0.25;
    b.max_iterations = 777;
    CHECK(append_keyframe(file, a) == 0.0);
    CHECK(append_keyframe(file, b, 2.5) == 2.5);
    auto path = load_path_file(file);
    REQUIRE(path);
    REQUIRE(path->keys.size() == 2);
    CHECK(path->keys[0].state == a);
    CHECK(path->keys[1].state == b);
    CHECK(path->keys[1].ease == Ease::in_out);
    std::filesystem::remove(file);
}
