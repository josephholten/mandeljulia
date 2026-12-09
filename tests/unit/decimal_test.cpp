#include "core/decimal.hpp"
#include "core/path.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <random>

using namespace mj;

namespace {

Decimal dec(std::string_view text) {
    auto d = Decimal::parse(text);
    REQUIRE_MESSAGE(d, text);
    return *d;
}

// A point near the Misiurewicz point in seahorse valley, with more digits than doubles hold.
Point4 deep_point() {
    return {dec("0"), dec("0"), dec("-0.743643887037158704752191506114774"),
            dec("0.131825904205311970493132056385139")};
}

} // namespace

TEST_CASE("decimal: text round trips and canonical form") {
    for (const char* text :
         {"0", "1.25", "-0.7463", "123", "0.000001", "1e-7", "-2.5e-300", "1.5e21",
          "-0.743643887037158704752191506114774", "100000000000000000000"})
        CHECK(dec(text).to_string() == text);
    CHECK(dec("-0").to_string() == "0");
    CHECK(dec("0.500").to_string() == "0.5");
    CHECK(dec("12.5e2").to_string() == "1250");
    CHECK(dec("1E-3").to_string() == "0.001");
    CHECK(dec("0.00000012").to_string() == "1.2e-7");
    CHECK(dec("0.500") == dec("5e-1"));
    for (const char* bad : {"", "-", "1.", ".5", "1e", "abc", "1e99999999", "0x10", " 1", "1 ",
                            "+1", "1e400", "1e-2000", "nan"})
        CHECK_FALSE(Decimal::parse(bad));
}

TEST_CASE("decimal: conversions from and to double") {
    CHECK(Decimal(0.1).to_string() == "0.1");
    CHECK(Decimal(-1.0 / 3.0).to_string() == "-0.3333333333333333");
    CHECK(Decimal::exact(0.1).to_string() ==
          "0.1000000000000000055511151231257827021181583404541015625");
    CHECK(dec("1e-320").to_double() == 1e-320);
    CHECK(dec("0.1").to_double() == 0.1);
    // Correct rounding needs all digits: this is just above the midpoint between two doubles.
    CHECK(dec("1.00000000000000011102230246251565404236316680908203125000000001").to_double() ==
          std::nextafter(1.0, 2.0));
    CHECK(dec("1.00000000000000011102230246251565404236316680908203125").to_double() == 1.0);
    std::mt19937_64 rng(7);
    std::uniform_real_distribution<double> mantissa(-10.0, 10.0);
    std::uniform_int_distribution<int> exponent(-300, 300);
    for (int i = 0; i < 1000; ++i) {
        const double x = mantissa(rng) * std::pow(10.0, exponent(rng));
        CHECK(Decimal(x).to_double() == x);
        CHECK(Decimal::exact(x).to_double() == x);
        CHECK(*Decimal::parse(Decimal(x).to_string()) == Decimal(x));
    }
}

TEST_CASE("decimal: exact arithmetic and rounding") {
    CHECK(dec("0.1") + dec("0.2") == dec("0.3"));
    CHECK(dec("1.000000000000000000000000000001") - dec("1") == dec("1e-30"));
    CHECK(dec("1") - dec("1.000000000000000000000000000001") == dec("-1e-30"));
    CHECK(dec("1.5") * dec("-2.25") == dec("-3.375"));
    CHECK(dec("123456789123456789") * dec("987654321987654321") ==
          dec("121932631356500531347203169112635269"));
    CHECK((dec("-0.5") + dec("0.5")).is_zero());
    CHECK(dec("2.5").rounded(0) == dec("2"));
    CHECK(dec("3.5").rounded(0) == dec("4"));
    CHECK(dec("2.51").rounded(0) == dec("3"));
    CHECK(dec("-2.5").rounded(0) == dec("-2"));
    CHECK(dec("0.0015").rounded(3) == dec("0.002"));
    CHECK(dec("0.0005").rounded(3).is_zero());
    CHECK(dec("0.00051").rounded(3) == dec("0.001"));
    CHECK(dec("0.0000004").rounded(3).is_zero());
    CHECK(dec("9.996").rounded(2) == dec("10"));
    CHECK(dec("1234.5").rounded(-2) == dec("1200"));
    CHECK(dec("0.25").places() == 2);
    CHECK(dec("0.25").magnitude() == -1);
    CHECK(dec("1250").magnitude() == 3);
}

TEST_CASE("deep zoom: the origin keeps its digits through JSON") {
    ViewState state;
    state.frame.origin = deep_point();
    state.frame.scale = 1e-30;
    ViewState read;
    REQUIRE(apply_json(read, to_json(state)));
    CHECK(read == state);
    CHECK(read.frame.origin[2].to_string() == "-0.743643887037158704752191506114774");
}

TEST_CASE("deep zoom: panning and zooming about the cursor are exact at 1e-40") {
    Frame frame;
    frame.origin = deep_point();
    frame.scale = 1e-40;
    frame.axes = rotate_local(frame.axes, 0, 3, 0.3); // a tilted plane
    const Point4 start = frame.origin;
    for (int i = 0; i < 25; ++i) frame.move((0.37 * frame.scale) * frame.axes[0]);
    for (int i = 0; i < 25; ++i) frame.move((-0.37 * frame.scale) * frame.axes[0]);
    for (int k = 0; k < 4; ++k) CHECK(std::abs(difference(frame.origin, start)[k]) < 1e-55);

    // The point under the cursor stays there while zooming in by 1e12 and out again. Each step
    // computes its shift in double, ~1e-16 of the scale at that step, so after zooming in by
    // 1e12 the point has drifted by ~1e-4 of the view height (a tenth of a pixel). In doubles
    // alone the origin could not move at all at this depth.
    const double u = 0.8, v = -0.3;
    auto under_cursor = [&] {
        const Vec4 offset = (frame.scale * u) * frame.axes[0] + (frame.scale * v) * frame.axes[1];
        return add(frame.origin, offset, 200);
    };
    const Point4 anchor = under_cursor();
    for (int i = 0; i < 170; ++i) frame.zoom(0.85, u, v);
    CHECK(frame.scale < 1e-51);
    for (int k = 0; k < 4; ++k)
        CHECK(std::abs(difference(under_cursor(), anchor)[k]) < 1e-3 * frame.scale);
    for (int i = 0; i < 170; ++i) frame.zoom(1.0 / 0.85, u, v);
    for (int k = 0; k < 4; ++k)
        CHECK(std::abs(difference(under_cursor(), anchor)[k]) < 1e-3 * frame.scale);
}

TEST_CASE("deep zoom: path interpolation keeps the fixed point fixed down to 1e-30") {
    ViewState a; // the whole set
    ViewState b = a;
    b.frame.scale = 1e-30;
    // b is a zoomed by 1.25e30 about the fixed point X = deep_point().
    const Decimal ratio(b.frame.scale / a.frame.scale);
    b.frame.origin = add_scaled(
        deep_point(), ratio, add_scaled(a.frame.origin, Decimal(-1.0), deep_point(), 1000), 1000);
    Vec4 seen_a = difference(deep_point(), a.frame.origin);
    for (double& x : seen_a) x /= a.frame.scale;
    for (double s : {0.0, 0.1, 0.5, 0.9, 0.99, 0.999999, 1.0}) {
        CAPTURE(s);
        const ViewState m = interpolate(a, b, b.frame.axes, {}, s);
        Vec4 seen = difference(deep_point(), m.frame.origin);
        for (double& x : seen) x /= m.frame.scale;
        for (int k = 0; k < 4; ++k) CHECK(seen[k] == doctest::Approx(seen_a[k]).epsilon(1e-9));
    }
    CHECK(interpolate(a, b, b.frame.axes, {}, 0.0).frame.origin == a.frame.origin);
}
