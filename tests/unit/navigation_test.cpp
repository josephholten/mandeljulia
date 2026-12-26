#include "core/formulas.hpp"
#include "core/navigation.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <random>

using namespace mj;

namespace {

constexpr double k_degree = std::numbers::pi / 180.0;

ViewState jan_default() {
    auto state = load_state_file(std::filesystem::path(MJ_STATES_DIR) / "jan_default.json");
    REQUIRE(state);
    return *state;
}

double up(const Vec4& axis) {
    return dot(axis, k_world_up);
}

// The largest change of any entry.
double distance(const Vec4& a, const Vec4& b) {
    double d = 0.0;
    for (int i = 0; i < 4; ++i) d = std::max(d, std::abs(a[i] - b[i]));
    return d;
}

// Holds W (axis 2) for `frames` frames of 1/60 s at speed 0.5, with approach on, as
// apply_held_actions does. Returns the eye's travel.
double hold_forward(ViewState& state, int frames) {
    const Vec4 start = eye_position(state);
    for (int i = 0; i < frames; ++i) {
        const Vec4 offset = (2.0 * state.frame.scale * 0.5 / 60.0) * state.frame.axes[2];
        state.frame.move(approach_share(state, offset) * offset);
    }
    const Vec4 way = eye_position(state) - start;
    return std::sqrt(dot(way, way));
}

} // namespace

TEST_CASE("approach: Jan's clamp keeps a clearance before the hit") {
    // clearance = max(2 step, 0.001 hit)
    CHECK(approach_travel(0.1, 1.0, 0.005) == 0.1); // far: unchanged
    CHECK(approach_travel(1.0, 0.5, 0.005) == doctest::Approx(0.49));
    CHECK(approach_travel(1000.0, 100.0, 0.005) == doctest::Approx(99.9));
    CHECK(approach_travel(0.1, 0.01, 0.005) == 0.0);  // at the clearance: stays
    CHECK(approach_travel(0.1, 0.002, 0.005) == 0.0); // closer: never backwards
}

TEST_CASE("approach: the probe finds the set along the view axis of jan_default") {
    const ViewState state = jan_default();
    // The eye at (0, 0, -3, 0) looks along +x2 = Re c, with z0 = 0: the real axis of the
    // Mandelbrot set, which starts at c = -2, at distance 1.
    const Vec4 eye = eye_position(state);
    CHECK(distance(eye, {0.0, 0.0, -3.0, 0.0}) < 1e-12);
    const auto start = std::chrono::steady_clock::now();
    const auto hit = probe_set(state, eye, state.frame.axes[2]);
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    REQUIRE(hit);
    MESSAGE("probe: hit at " << *hit << " in " << ms << " ms");
    CHECK(*hit == doctest::Approx(1.0).epsilon(1e-3)); // bisected, not a march step late
    CHECK(*hit <= 1.0 + 1e-4);
    // Looking away, or out of the set's sphere: nothing. From inside the set: nothing (Jan).
    CHECK_FALSE(probe_set(state, eye, -1.0 * state.frame.axes[2]));
    CHECK_FALSE(probe_set(state, eye, state.frame.axes[1]));
    CHECK_FALSE(probe_set(state, {0.0, 0.0, 0.0, 0.0}, state.frame.axes[2]));
    // Only the 3D view of a fractal.
    ViewState flat = state;
    flat.slice_dim = 2;
    CHECK_FALSE(probe_set(flat, eye, state.frame.axes[2]));
    ViewState function = state;
    function.formula = Formula::surface;
    CHECK_FALSE(probe_set(function, eye, state.frame.axes[2]));
}

TEST_CASE("approach: holding W stops before the surface and never passes it") {
    ViewState state = jan_default();
    state.raymarch.refine = HitRefine::none; // the probe bisects anyway
    const double before = *probe_set(state, eye_position(state), state.frame.axes[2]);
    // 0.0289 per frame: 300 frames would carry the eye 8.7, far through the set.
    for (int second = 0; second < 5; ++second) {
        hold_forward(state, 60);
        const Vec4 eye = eye_position(state);
        // Still outside: the orbit of z0 = 0 for this c escapes, so c < -2.
        CHECK(eye[2] < -2.0);
        CHECK(escape_step(eye, state.max_iterations, 4.0) >= 0);
    }
    const auto after = probe_set(state, eye_position(state), state.frame.axes[2]);
    REQUIRE(after);
    MESSAGE("hit distance before " << before << ", after " << *after);
    // Stopped at the clearance, 2 raymarch.step.
    // The bisection leaves the hit up to a thousandth of a march step late.
    CHECK(*after == doctest::Approx(2.0 * state.raymarch.step).epsilon(1e-2));
    // And stays there.
    CHECK(hold_forward(state, 30) < 1e-4);
    // Backing off is free.
    const Vec4 back = (-0.1) * state.frame.axes[2];
    CHECK(approach_share(state, back) == 1.0);
}

TEST_CASE("approach: in distance-estimate mode too") {
    ViewState state = jan_default();
    state.raymarch.march = MarchStep::distance;
    hold_forward(state, 300);
    const Vec4 eye = eye_position(state);
    CHECK(eye[2] < -2.0);
    CHECK(eye[2] > -2.0 - 0.05);
}

TEST_CASE("approach: the 3D dolly stops before the set") {
    ViewState state = jan_default(); // the eye 3 from frame.origin = 0, which is in the set
    const double factor = approach_zoom(state, 0.1, 0.0, 0.0);
    // The eye moves by 3 (1 - factor) along axis 2, up to 1 - 2 step.
    CHECK(factor == doctest::Approx(1.0 - (1.0 - 2.0 * state.raymarch.step) / 3.0).epsilon(1e-4));
    state.frame.scale *= factor;
    CHECK(eye_position(state)[2] < -2.0);
    CHECK(approach_zoom(state, 0.5, 0.0, 0.0) == doctest::Approx(1.0).epsilon(1e-4));
    CHECK(approach_zoom(state, 2.0, 0.0, 0.0) == 2.0); // out: free
    // Towards a point of the focus plane: the eye moves to it by 1 - factor of the way.
    ViewState other = jan_default();
    const double towards = approach_zoom(other, 0.01, 0.1, 0.0);
    CHECK(towards > 0.01);
    CHECK(towards < 1.0);
    other.frame.zoom(towards, 0.1, 0.0);
    CHECK(escape_step(eye_position(other), other.max_iterations, 4.0) >= 0);
}

TEST_CASE("upright: the roll is removed, axes 2 and 3 stay") {
    std::mt19937_64 rng(3);
    std::uniform_real_distribution<double> angle(-3.0, 3.0);
    for (int trial = 0; trial < 200; ++trial) {
        Mat4 axes = identity4();
        for (int k = 0; k < 6; ++k)
            for (const auto& [i, j] : {std::pair{0, 1}, {0, 2}, {1, 2}, {0, 3}, {1, 3}, {2, 3}})
                axes = rotate_local(axes, i, j, angle(rng) * (k == 0 ? 1.0 : 0.1));
        const Mat4 level = level_roll(axes);
        CHECK(std::abs(up(level[0])) < 1e-12);
        CHECK(up(level[1]) * up(axes[1]) >= -1e-12); // on the same side of up
        CHECK(distance(level[2], axes[2]) == 0.0);
        CHECK(distance(level[3], axes[3]) == 0.0);
        CHECK(orthonormality_error(level) < 1e-12);
        CHECK(determinant(level) == doctest::Approx(1.0));
        const Mat4 straight = level_roll(axes, true);
        CHECK(std::abs(up(straight[0])) < 1e-12);
        CHECK(up(straight[1]) >= 0.0);
    }
    // Upside down: kept so, unless forced (Jan's lock straightens it).
    const Mat4 upside_down = rotate_local(identity4(), 0, 1, std::numbers::pi);
    CHECK(up(level_roll(upside_down)[1]) == doctest::Approx(-1.0));
    CHECK(up(level_roll(upside_down, true)[1]) == doctest::Approx(1.0));
    // Looking straight up: left as it is.
    const Mat4 zenith = rotate_local(identity4(), 1, 2, -std::numbers::pi / 2.0);
    CHECK(distance(level_roll(zenith)[0], zenith[0]) == 0.0);
}

TEST_CASE("upright: yaw and pitch never roll, and stop short of the poles") {
    std::mt19937_64 rng(5);
    std::uniform_real_distribution<double> small(-0.3, 0.3);
    // Jan's default view, rolled a little first: the first turn straightens it.
    Mat4 axes = rotate_local(identity4(), 0, 1, 0.2);
    for (int i = 0; i < 2000; ++i) {
        const Mat4 before = axes;
        axes = turn_upright(axes, small(rng), small(rng) * 3.0);
        CHECK(std::abs(up(axes[0])) < 1e-9); // the right vector is horizontal
        CHECK(up(axes[1]) > 0.0);            // up stays up: no flip
        CHECK(std::abs(elevation(axes)) <= k_max_elevation + 1e-9);
        CHECK(distance(axes[3], before[3]) < 1e-9); // the fourth axis is never touched
    }
    CHECK(orthonormality_error(axes) < 1e-9);

    // Pitch by 1 degree at a time, up and down, far past the poles: it stops at 89 degrees,
    // with up still up.
    for (const double pitch : {1.0, -1.0}) {
        Mat4 turned = identity4();
        for (int i = 0; i < 200; ++i) {
            turned = turn_upright(turned, 0.0, pitch * k_degree);
            CHECK(std::abs(elevation(turned)) <= k_max_elevation + 1e-9);
            CHECK(up(turned[1]) > 0.0);
            CHECK(std::abs(up(turned[0])) < 1e-12);
        }
        CHECK(std::abs(elevation(turned)) == doctest::Approx(k_max_elevation));
        // Pitch is the elevation's opposite (rotate_local in plane 12 turns axis 2 to -axis 1).
        CHECK(elevation(turned) * pitch < 0.0);
        // At the limit, yaw turns about world up: the elevation stays, the heading turns.
        const Vec4 heading = turned[2];
        for (int k = 0; k < 10; ++k) turned = turn_upright(turned, 0.1, 0.0);
        CHECK(std::abs(elevation(turned)) == doctest::Approx(k_max_elevation));
        CHECK(up(turned[1]) > 0.0);
        CHECK(distance(turned[2], heading) > 0.01);
    }

    // Level, a yaw is the plain turn.
    const Mat4 plain = rotate_local(identity4(), 0, 2, 0.3);
    const Mat4 locked = turn_upright(identity4(), 0.3, 0.0);
    for (int c = 0; c < 4; ++c) CHECK(distance(plain[c], locked[c]) < 1e-15);
}

TEST_CASE("upright: beyond the limit a view may only come back") {
    // F2 faces +y: straight up, past the limit. Pitching further does nothing.
    const Mat4 zenith = rotate_local(identity4(), 1, 2, -std::numbers::pi / 2.0);
    CHECK(elevation(zenith) == doctest::Approx(std::numbers::pi / 2.0));
    const Mat4 further = turn_upright(zenith, 0.0, -0.1);
    CHECK(elevation(further) == doctest::Approx(std::numbers::pi / 2.0));
    const Mat4 back = turn_upright(zenith, 0.0, 0.1);
    CHECK(elevation(back) == doctest::Approx(std::numbers::pi / 2.0 - 0.1));
}

TEST_CASE("upright: rotations into the fourth axis stay, without flips") {
    // The wheel (plane 13) carries world up out of the slice and back, past 90 degrees: the
    // roll correction does nothing, so axes 1 and 3 turn exactly as they would unlocked.
    Mat4 axes = identity4();
    Mat4 free = identity4();
    for (int i = 0; i < 100; ++i) {
        axes = level_roll(rotate_local(axes, 1, 3, 0.04));
        free = rotate_local(free, 1, 3, 0.04);
        for (int c = 0; c < 4; ++c) CHECK(distance(axes[c], free[c]) < 1e-12);
    }
    // After a turn in plane 03 too, the correction is a roll only: axes 2 and 3 as rotated,
    // and the slice still the one the rotations chose (axis 2 and 3 fix its hyperplane).
    axes = rotate_local(identity4(), 1, 3, 0.5);
    for (int i = 0; i < 40; ++i) {
        const Mat4 rotated = rotate_local(axes, 0, 3, 0.04);
        axes = level_roll(rotated);
        CHECK(distance(axes[2], rotated[2]) == 0.0);
        CHECK(distance(axes[3], rotated[3]) == 0.0);
        CHECK(std::abs(up(axes[0])) < 1e-12);
        CHECK(up(axes[1]) > 0.0);
        // A small step stays a small roll.
        CHECK(distance(axes[0], rotated[0]) < 0.1);
    }
}

TEST_CASE("upright: the level frame for movement") {
    Mat4 axes = turn_upright(identity4(), 0.7, -0.5);
    axes = rotate_local(axes, 2, 3, 0.3); // and a little into the fourth axis
    const auto level = level_frame(axes);
    REQUIRE(level);
    const Mat4 rolled = level_roll(axes);
    // Axis 1 points up as far as the plane of axes 1 and 2 allows; axis 2 is horizontal.
    CHECK(std::abs(up((*level)[2])) < 1e-12);
    CHECK(std::abs(up((*level)[0])) < 1e-12);
    const double in_plane = std::hypot(up(rolled[1]), up(rolled[2]));
    CHECK(up((*level)[1]) == doctest::Approx(in_plane));
    CHECK(distance((*level)[3], axes[3]) == 0.0);
    // World up along axis 3: no level frame, and turning is plain.
    const Mat4 sideways = rotate_local(identity4(), 1, 3, std::numbers::pi / 2.0);
    CHECK_FALSE(level_frame(sideways));
    const Mat4 turned = turn_upright(sideways, 0.2, 0.3);
    const Mat4 plain = rotate_local(rotate_local(sideways, 0, 2, 0.2), 1, 2, 0.3);
    for (int c = 0; c < 4; ++c) CHECK(distance(turned[c], plain[c]) < 1e-12);
}

TEST_CASE("turning: about the centre when orbiting, about the eye when flying") {
    ViewState state = jan_default();
    const Vec4 origin = to_vec4(state.frame.origin), eye = eye_position(state);
    const Turn turn{0.3, -0.2, 0.1, 0.4, -0.5, 0.6};
    ViewState orbited = state, flown = state;
    CHECK(turn_view(orbited, turn, {Pivot::centre, false}));
    CHECK(turn_view(flown, turn, {Pivot::eye, false}));
    CHECK(to_vec4(orbited.frame.origin) == origin);
    CHECK(distance(eye_position(flown), eye) < 1e-15);
    CHECK(distance(eye_position(orbited), eye) > 0.1);
    for (int c = 0; c < 4; ++c) CHECK(distance(orbited.frame.axes[c], flown.frame.axes[c]) == 0.0);
    // Right looks right, up looks up; 2D has no eye.
    state.frame.axes = identity4();
    turn_view(state, {.yaw = 0.1}, {});
    CHECK(state.frame.axes[2][0] > 0.0);
    turn_view(state, {.pitch = 0.1}, {});
    CHECK(state.frame.axes[2][1] > 0.0);
    ViewState flat;
    const Point4 centre = flat.frame.origin;
    turn_view(flat, turn, {Pivot::eye, false});
    CHECK(flat.frame.origin == centre);
    // Upright drops the roll and says so.
    CHECK_FALSE(turn_view(state, {.roll = 0.1}, {Pivot::centre, true}));
    CHECK(std::abs(up(state.frame.axes[0])) < 1e-12);
}

TEST_CASE("from flying to orbiting: the centre on the surface, every ray as it was") {
    ViewState state = jan_default();
    state.divider.enabled = state.divider.follow_camera = true;
    state.divider.depth = 0.2;
    ViewState view = state;
    place_section(view);
    ViewState after = state;
    REQUIRE(centre_on_surface(after));
    // The real axis of the Mandelbrot set starts at c = -2, 1 before the eye.
    CHECK(distance(to_vec4(after.frame.origin), {0.0, 0.0, -2.0, 0.0}) < 1e-3);
    CHECK(eye_distance(after) == doctest::Approx(1.0).epsilon(1e-3));
    CHECK(after.frame.axes == state.frame.axes);
    for (const auto& [x, y] : {std::pair{0, 0}, {40, 30}, {99, 59}}) {
        const Ray a = camera_ray(state, 100, 60, x, y), b = camera_ray(after, 100, 60, x, y);
        CHECK(distance(a.origin, b.origin) < 1e-14);
        CHECK(distance(a.direction, b.direction) < 1e-15);
    }
    // The cut that follows the camera stays too.
    place_section(after);
    CHECK(distance(after.divider.point, view.divider.point) < 1e-14);
    // Again: nothing to do.
    const Point4 centre = after.frame.origin;
    REQUIRE(centre_on_surface(after));
    CHECK(distance(to_vec4(after.frame.origin), to_vec4(centre)) < 1e-3);

    // Looking away from the set, or through a lens that measures its picture in scale: as it was.
    ViewState away = jan_default();
    turn_view(away, {.yaw = std::numbers::pi}, {Pivot::eye, false});
    const Frame frame = away.frame;
    CHECK_FALSE(centre_on_surface(away));
    CHECK(away.frame == frame);
    ViewState parallel = jan_default();
    parallel.lens.projection = Projection::orthographic;
    CHECK_FALSE(centre_on_surface(parallel));
}

TEST_CASE("the surface point under the cursor") {
    const ViewState state = jan_default();
    const auto middle = surface_point_at(state, 100, 60, {0.5, 0.5});
    REQUIRE(middle);
    CHECK(distance(*middle, {0.0, 0.0, -2.0, 0.0}) < 0.01);
    CHECK_FALSE(surface_point_at(state, 100, 60, {0.0, 1.0}));
    ViewState inside = state;
    inside.frame.move({0.0, 0.0, 3.0, 0.0});
    CHECK_FALSE(surface_point_at(inside, 100, 60, {0.5, 0.5}));
    const Frame frame = inside.frame;
    CHECK_FALSE(centre_on_surface(inside));
    CHECK(inside.frame == frame);
    ViewState flat = state;
    flat.slice_dim = 2;
    CHECK_FALSE(surface_point_at(flat, 100, 60, {0.5, 0.5}));
}
