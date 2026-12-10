#include "core/expression.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <complex>
#include <numbers>
#include <string>

using namespace mj;
using complex = std::complex<double>;

namespace {

Expression parse(std::string_view text) {
    auto expression = Expression::parse(text);
    REQUIRE_MESSAGE(expression, (expression ? "" : expression.error().what()));
    return *expression;
}

complex eval(std::string_view text, complex u = {}) {
    return parse(text).evaluate(u);
}

ExpressionError error(std::string_view text) {
    auto expression = Expression::parse(text);
    REQUIRE_FALSE(expression);
    return expression.error();
}

bool close(complex a, complex b, double tolerance = 1e-12) {
    return std::abs(a - b) <= tolerance * std::max(1.0, std::abs(b));
}

const complex k_samples[] = {{0.3, 0.7}, {-1.2, 0.4}, {2.5, -1.5}, {-0.6, -2.1}, {0.05, 3.0}};

} // namespace

TEST_CASE("expressions: numbers, constants and variables") {
    CHECK(eval("2") == 2.0);
    CHECK(eval("1.5e-3") == 1.5e-3);
    CHECK(eval(".5") == 0.5);
    CHECK(eval("2.") == 2.0);
    CHECK(eval("i") == complex(0.0, 1.0));
    CHECK(eval("pi") == std::numbers::pi);
    CHECK(eval("e") == std::numbers::e);
    CHECK(eval("u", {1.0, 2.0}) == complex(1.0, 2.0));
    CHECK(eval("x", {1.0, 2.0}) == 1.0);
    CHECK(eval("y", {1.0, 2.0}) == 2.0);
    CHECK(eval("  U ", {1.0, 2.0}) == complex(1.0, 2.0)); // case-insensitive
    CHECK(eval("PI") == std::numbers::pi);
}

TEST_CASE("expressions: precedence and associativity") {
    const complex u(0.5, 1.5);
    CHECK(close(eval("-u^2", u), -(u * u)));
    CHECK(eval("2^3^2") == 512.0);
    CHECK(eval("2^-1") == 0.5);
    CHECK(eval("-2^2") == -4.0);
    CHECK(eval("(-2)^2") == 4.0);
    CHECK(eval("1 - 2 - 3") == -4.0);
    CHECK(eval("8 / 4 / 2") == 1.0);
    CHECK(eval("1 + 2 * 3") == 7.0);
    CHECK(eval("2 * 3 ^ 2") == 18.0);
    CHECK(eval("--2") == 2.0);
    CHECK(eval("+2") == 2.0);
    CHECK(eval("2 * -3") == -6.0);
}

TEST_CASE("expressions: implicit products") {
    const complex u(0.5, 1.5);
    CHECK(close(eval("2u", u), 2.0 * u));
    CHECK(eval("3i") == complex(0.0, 3.0));
    CHECK(close(eval("2 sin(u)", u), 2.0 * std::sin(u)));
    CHECK(close(eval("u(u+1)", u), u * (u + 1.0)));
    CHECK(close(eval("(u+1)(u-1)", u), (u + 1.0) * (u - 1.0)));
    CHECK(close(eval("2u^2", u), 2.0 * u * u));
    CHECK(close(eval("xy", u), complex(u.real() * u.imag())));
    CHECK(close(eval("2xsin(u)", u), 2.0 * u.real() * std::sin(u)));
    CHECK(close(eval("pi u", u), std::numbers::pi * u));
    CHECK(close(eval("1/2u", u), 0.5 * u)); // binds like *
    CHECK(close(eval("2exp(u)", u), 2.0 * std::exp(u)));
    CHECK(close(eval("2e", u), 2.0 * std::numbers::e));
    CHECK(close(eval("sin(u)cos(u)", u), std::sin(u) * std::cos(u)));
    CHECK(close(eval("x + iy", u), u)); // i y
}

TEST_CASE("expressions: functions agree with std::complex") {
    struct Case {
        const char* text;
        complex (*f)(complex);
    };
    const Case cases[] = {
        {"exp(u)", [](complex u) { return std::exp(u); }},
        {"log(u)", [](complex u) { return std::log(u); }},
        {"ln(u)", [](complex u) { return std::log(u); }},
        {"sqrt(u)", [](complex u) { return std::sqrt(u); }},
        {"sin(u)", [](complex u) { return std::sin(u); }},
        {"cos(u)", [](complex u) { return std::cos(u); }},
        {"tan(u)", [](complex u) { return std::tan(u); }},
        {"sinh(u)", [](complex u) { return std::sinh(u); }},
        {"cosh(u)", [](complex u) { return std::cosh(u); }},
        {"tanh(u)", [](complex u) { return std::tanh(u); }},
        {"conj(u)", [](complex u) { return std::conj(u); }},
        {"abs(u)", [](complex u) { return complex(std::abs(u)); }},
        {"arg(u)", [](complex u) { return complex(std::arg(u)); }},
        {"re(u)", [](complex u) { return complex(u.real()); }},
        {"im(u)", [](complex u) { return complex(u.imag()); }},
        {"u^0.5", [](complex u) { return std::pow(u, 0.5); }},
        {"u^i", [](complex u) { return std::pow(u, complex(0.0, 1.0)); }},
        {"u^3 - 2u + 1", [](complex u) { return u * u * u - 2.0 * u + 1.0; }},
        {"u^-2", [](complex u) { return 1.0 / (u * u); }},
        {"1/(u^2+1)", [](complex u) { return 1.0 / (u * u + 1.0); }},
        {"exp(sin(u)) / (u - i)",
         [](complex u) { return std::exp(std::sin(u)) / (u - complex(0.0, 1.0)); }},
        {"(u - 0.5)/(1 - 0.5u)", [](complex u) { return (u - 0.5) / (1.0 - 0.5 * u); }},
    };
    for (const Case& c : cases)
        for (const complex u : k_samples) {
            CAPTURE(c.text);
            CAPTURE(u);
            CHECK(close(eval(c.text, u), c.f(u), 1e-12));
        }
}

TEST_CASE("expressions: gamma") {
    for (double x : {0.1, 0.5, 1.0, 2.5, 5.0, 10.0, -0.5, -1.5, -2.7})
        CHECK(close(complex_functions::gamma(x), std::tgamma(x), 1e-12));
    CHECK(close(eval("gamma(0.5)"), std::sqrt(std::numbers::pi), 1e-13));
    CHECK(close(eval("gamma(5)"), 24.0, 1e-13));
    // Gamma(i) and Gamma(1 + i) (DLMF / Wolfram).
    CHECK(close(eval("gamma(i)"), complex(-0.15494982830181068, -0.49801566811835604), 1e-12));
    CHECK(close(eval("gamma(1+i)"), complex(0.49801566811835604, -0.15494982830181068), 1e-12));
    // The functional equation and the reflection formula hold across Re z = 1/2.
    for (const complex z : k_samples) {
        CAPTURE(z);
        CHECK(close(complex_functions::gamma(z + 1.0), z * complex_functions::gamma(z), 1e-11));
        CHECK(close(complex_functions::gamma(z) * complex_functions::gamma(1.0 - z),
                    std::numbers::pi / std::sin(std::numbers::pi * z), 1e-11));
    }
}

TEST_CASE("expressions: powers") {
    using complex_functions::integer_power;
    const complex a(0.7, -1.3);
    CHECK(close(integer_power(a, 0), 1.0));
    CHECK(close(integer_power(a, 5), a * a * a * a * a));
    CHECK(close(integer_power(a, -3), 1.0 / (a * a * a)));
    CHECK(eval("0^2") == 0.0);
    CHECK(eval("u^2", 0.0) == 0.0);
    CHECK(std::isinf(eval("u^-0.5", 0.0).real()));
    // (-1)^(1/2) through the principal log, i.e. i.
    CHECK(close(eval("(-1)^0.5"), complex(0.0, 1.0)));
}

TEST_CASE("expressions: constants are folded") {
    CHECK(parse("2^10 + 3i").constant());
    CHECK(parse("gamma(0.5)^2").constant());
    CHECK_FALSE(parse("u + 1").constant());
    CHECK(parse("2^3").glsl() == "vec2(8.0, 0.0)");
    CHECK(parse("i").glsl() == "vec2(0.0, 1.0)");
}

TEST_CASE("expressions: GLSL translation") {
    CHECK(parse("u").glsl() == "u");
    CHECK(parse("u^2").glsl() == "c_powi(u, 2)");
    CHECK(parse("u^-3").glsl() == "c_powi(u, -3)");
    CHECK(parse("u^0.5").glsl() == "c_pow(u, vec2(0.5, 0.0))");
    CHECK(parse("u^u").glsl() == "c_pow(u, u)");
    CHECK(parse("2u+1").glsl() == "(c_mul(vec2(2.0, 0.0), u) + vec2(1.0, 0.0))");
    CHECK(parse("-x").glsl() == "(-vec2(u.x, 0.0))");
    CHECK(parse("gamma(u)/y").glsl() == "c_div(c_gamma(u), vec2(u.y, 0.0))");
    CHECK(parse("1.5e-3 u").glsl() == "c_mul(vec2(0.0015, 0.0), u)");
}

TEST_CASE("expressions: errors carry a position and a readable message") {
    struct Case {
        const char* text;
        size_t position;
        const char* message;
    };
    const Case cases[] = {
        {"", 0, "empty expression"},
        {"   ", 0, "empty expression"},
        {"sin(u", 3, "missing \")\" after the argument of sin"},
        {"(u + 1", 0, "missing \")\" after \"(\""},
        {"u + ", 4, "expected a value at the end"},
        {"u)", 1, "unmatched \")\""},
        {"2 * * u", 4, "expected a value, found \"*\""},
        {"foo(u)", 0, "unknown name \"foo\""},
        {"usinq(u)", 4, "unknown name \"q\" (in \"usinq\")"},
        {"u $ 2", 2, "unexpected character \"$\""},
        {"sin u", 4, "expected \"(\" after sin"},
        {"sin()", 4, "sin() needs an argument"},
        {"()", 1, "expected a value before \")\""},
        {"1/0", 1, "this constant is not finite"},
        {"1e39", 0, "number too large for the GPU (fp32, about 3e38)"},
        {"u + (1 2", 7, "expected an operator before \"2\""},
    };
    for (const Case& c : cases) {
        CAPTURE(c.text);
        const ExpressionError e = error(c.text);
        CHECK(e.message == c.message);
        CHECK(e.position == c.position);
    }
    CHECK(error("sin(u").what() == "column 4: missing \")\" after the argument of sin");
    CHECK(error(std::string(300, '(') + "u" + std::string(300, ')')).message ==
          "nested too deeply");
}
