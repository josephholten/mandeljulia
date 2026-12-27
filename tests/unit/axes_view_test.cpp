#include "core/axes_view.hpp"
#include "core/commands.hpp"
#include "core/coordinates.hpp"
#include "core/so4.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <numbers>

using namespace mj;

namespace {

constexpr double k_degree = std::numbers::pi / 180.0;

ViewState view(const Mat4& axes) {
    ViewState state;
    state.slice_dim = 3;
    state.frame.axes = axes;
    return state;
}

// The view after the command "look ARGUMENTS".
ViewState look(std::string_view arguments) {
    ViewState state = view(identity4());
    Speeds speeds;
    REQUIRE(run_view_command(state, speeds, Steering{}, "look", arguments));
    return state;
}

AxisInView find(const ViewState& state, int axis) {
    for (const AxisInView& a : axes_in_view(state))
        if (a.axis == axis) return a;
    FAIL("no such axis");
    return {};
}

void check(const AxisInView& a, double x, double y, double depth, double hidden) {
    CAPTURE(a.axis);
    CHECK(a.x == doctest::Approx(x));
    CHECK(a.y == doctest::Approx(y));
    CHECK(a.depth == doctest::Approx(depth));
    CHECK(a.hidden == doctest::Approx(hidden));
}

std::string text(const ViewState& state) {
    return facing_text(state.formula, facing(state));
}

} // namespace

TEST_CASE("axes in view: along the world axes") {
    const ViewState state = view(identity4());
    check(find(state, 0), 1, 0, 0, 0);
    check(find(state, 1), 0, 1, 0, 0);
    check(find(state, 2), 0, 0, 1, 0);
    check(find(state, 3), 0, 0, 0, 1);
    CHECK(axes_in_view(state)[0].axis == 2); // the farthest first
    CHECK(find(state, 2).length() < k_vanishing_axis);
    CHECK(find(state, 2).visible() == doctest::Approx(1.0));
    CHECK(find(state, 3).visible() < k_vanishing_axis);
    CHECK(text(state) == "facing +Re c");

    // "look c=1" is this view.
    const ViewState looking = look("c=1");
    check(find(looking, 0), 1, 0, 0, 0);
    check(find(looking, 1), 0, 1, 0, 0);
    check(find(looking, 2), 0, 0, 1, 0);
    CHECK(std::abs(find(looking, 3).hidden) == doctest::Approx(1.0));
    CHECK(text(looking) == "facing +Re c");
}

TEST_CASE("axes in view: facing along minus an axis") {
    const ViewState state = look("c=-1");
    CHECK(find(state, 2).depth == doctest::Approx(-1.0)); // towards the viewer
    CHECK(axes_in_view(state)[3].axis == 2);              // and nearest
    CHECK(text(state) == "facing -Re c");
    CHECK(text(look("z0=-i")) == "facing -Im z0");
}

TEST_CASE("axes in view: a mixed 4D rotation") {
    // Right turns into the hidden axis by 30 degrees, then the view to the right by 40.
    const Mat4 axes = givens(0, 3, 30.0 * k_degree) * givens(0, 2, 40.0 * k_degree);
    const ViewState state = view(axes);
    for (int i = 0; i < 4; ++i) {
        const auto k = static_cast<size_t>(i);
        const AxisInView a = find(state, i);
        check(a, axes[0][k], axes[1][k], axes[2][k], axes[3][k]);
        CHECK(std::hypot(a.visible(), a.hidden) == doctest::Approx(1.0));
    }
    check(find(state, 0), std::cos(30 * k_degree) * std::cos(40 * k_degree), 0,
          -std::cos(30 * k_degree) * std::sin(40 * k_degree), -0.5);
    CHECK(find(state, 0).visible() == doctest::Approx(std::cos(30 * k_degree)));
    CHECK(find(state, 3).visible() == doctest::Approx(0.5));
    const auto order = axes_in_view(state);
    for (size_t k = 1; k < 4; ++k) CHECK(order[k - 1].depth >= order[k].depth);
    CHECK(text(state) == "facing +Re c, 40° off");
}

TEST_CASE("the facing axis changes once between two") {
    const auto at = [](double degrees, std::optional<int> previous) {
        return facing(view(givens(2, 0, degrees * k_degree)), previous);
    };
    CHECK(at(44.0, {}).axis == 2);
    CHECK(at(46.0, {}).axis == 0);
    CHECK(at(46.0, {}).angle == doctest::Approx(44.0 * k_degree));
    CHECK(at(45.9, 2).axis == 2); // the name stays around the midpoint, from either side
    CHECK(at(44.1, 0).axis == 0);
    CHECK(at(46.1, 2).axis == 0);
    CHECK(at(43.9, 0).axis == 2);
    CHECK(at(180.0, 2).sign == -1.0); // a jump along the same axis
    CHECK(at(90.0, 2).axis == 0);
}

TEST_CASE("axes in view: the projections that look elsewhere") {
    ViewState state = view(identity4());
    state.lens.projection = Projection::isometric; // all four alike
    for (int i = 0; i < 4; ++i) CHECK(find(state, i).depth == doctest::Approx(0.5));
    check(find(state, 3), 0, 0, 0.5, -std::sqrt(0.75));
    CHECK(facing(state).angle == doctest::Approx(60.0 * k_degree));

    state.lens.projection = Projection::oblique; // what is farther away is farther left
    check(find(state, 0), 1, 0, 0, 0);
    check(find(state, 2), -0.5, 0, 1, 0);
    CHECK(text(state) == "facing +Re c, 27° off");

    state.formula = Formula::surface; // drawn without the lens
    check(find(state, 2), 0, 0, 1, 0);
    CHECK(text(state) == "facing +Re w");
}

TEST_CASE("axis labels per formula") {
    const auto labels = [](Formula formula) {
        std::string all;
        for (int i = 0; i < 4; ++i) all += axis_label(formula, i) + (i < 3 ? ", " : "");
        return all;
    };
    for (const Formula f : {Formula::complex_pair, Formula::burning_ship, Formula::tricorn})
        CHECK(labels(f) == "Re z0, Im z0, Re c, Im c");
    CHECK(labels(Formula::surface) == "Re z, Im z, Re w, Im w");
    for (const Formula f : {Formula::quaternion_mandelbrot, Formula::quaternion_julia,
                            Formula::bicomplex_mandelbrot, Formula::bicomplex_julia})
        CHECK(labels(f) == "x, y, z, w");
}
