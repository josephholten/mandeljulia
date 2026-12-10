#pragma once

// Complex expressions in one variable, for the complex function view (formula "surface"):
// parsed once, then evaluated on the CPU (std::complex<double>) or translated into GLSL that
// calls the vec2 library in shaders/complex.glsl.
//
// Syntax:
//   numbers      2, 1.5, .5, 1.5e-3
//   constants    i, pi, e
//   variables    u, and x = Re u, y = Im u (real)
//   operators    + - * / ^, unary minus, parentheses; ^ is right-associative and binds
//                tighter than unary minus: -u^2 = -(u^2), 2^3^2 = 2^9, 2^-1 = 1/2
//   products     implicit between adjacent values: 2u, 3i, 2 sin(u), u(u+1), xy, pi u. They
//                bind like *, so 1/2u = (1/2) u
//   functions    exp log (ln) sqrt sin cos tan sinh cosh tanh conj abs arg re im gamma; the
//                principal branches (log and arg in (-pi, pi], sqrt with Re >= 0); abs, arg,
//                re and im are real-valued
// Names are case-insensitive, and a run of letters is split into known names, longest first
// (Jan's rule), so "2xsin(u)" is 2 x sin(u).
//
// Constant subexpressions are folded. An integer exponent (a constant, |n| <= 64) is
// computed by repeated multiplication, any other one as exp(b log a).

#include "core/compat.hpp"

#include <complex>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mj {

struct ExpressionError {
    size_t position = 0; // byte offset into the expression text
    std::string message;

    // "column 7: expected ')'" (columns count from 1).
    std::string what() const;
};

class Expression {
public:
    static mj::expected<Expression, ExpressionError> parse(std::string_view text);

    std::complex<double> evaluate(std::complex<double> u) const;

    // A GLSL expression of type vec2 in the vec2 variable `u`, calling c_* from complex.glsl.
    std::string glsl() const;

    // Whether the expression does not depend on u (it is then folded into one number).
    bool constant() const;

    enum class Op : std::uint8_t {
        number,
        u,
        x,
        y,
        negate,
        add,
        subtract,
        multiply,
        divide,
        power,         // exp(b log a)
        integer_power, // a^n by repeated multiplication; n in `integer`
        call,
    };
    enum class Function : std::uint8_t {
        exp,
        log,
        sqrt,
        sin,
        cos,
        tan,
        sinh,
        cosh,
        tanh,
        conj,
        abs,
        arg,
        re,
        im,
        gamma,
    };

    struct Node {
        Op op = Op::number;
        Function function = Function::exp;
        int left = -1, right = -1; // child node indices
        int integer = 0;
        std::complex<double> value{};
    };

private:
    std::complex<double> evaluate(int node, std::complex<double> u) const;
    std::string glsl(int node) const;

    std::vector<Node> nodes_;
    int root_ = -1;

    friend class ExpressionParser;
};

// The complex functions as the expressions use them, in double precision; the GLSL library
// implements the same formulas in fp32.
namespace complex_functions {
std::complex<double> gamma(std::complex<double> z); // Lanczos (g = 7), reflection for Re z < 1/2
std::complex<double> integer_power(std::complex<double> a, int n);
std::complex<double> power(std::complex<double> a, std::complex<double> b);
} // namespace complex_functions

} // namespace mj
