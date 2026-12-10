#include "core/expression.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>

namespace mj {
namespace {

using complex = std::complex<double>;
using Op = Expression::Op;
using Function = Expression::Function;

constexpr size_t k_max_length = 2000;
constexpr int k_max_depth = 100; // nesting, so the recursive parser cannot overflow the stack
constexpr int k_max_integer_power = 64;
constexpr double k_max_gpu_number = 3.0e38; // fp32 literals beyond this do not compile

enum class Atom { function, constant, u, x, y };

struct Name {
    std::string_view text;
    Atom atom;
    Function function = Function::exp;
    complex value{};
};

constexpr double k_pi = std::numbers::pi;

const Name k_names[] = {
    {"exp", Atom::function, Function::exp},
    {"log", Atom::function, Function::log},
    {"ln", Atom::function, Function::log},
    {"sqrt", Atom::function, Function::sqrt},
    {"sin", Atom::function, Function::sin},
    {"cos", Atom::function, Function::cos},
    {"tan", Atom::function, Function::tan},
    {"sinh", Atom::function, Function::sinh},
    {"cosh", Atom::function, Function::cosh},
    {"tanh", Atom::function, Function::tanh},
    {"conj", Atom::function, Function::conj},
    {"abs", Atom::function, Function::abs},
    {"arg", Atom::function, Function::arg},
    {"re", Atom::function, Function::re},
    {"im", Atom::function, Function::im},
    {"gamma", Atom::function, Function::gamma},
    {"pi", Atom::constant, {}, k_pi},
    {"e", Atom::constant, {}, std::numbers::e},
    {"i", Atom::constant, {}, complex(0.0, 1.0)},
    {"u", Atom::u},
    {"x", Atom::x},
    {"y", Atom::y},
};

// GLSL names of the functions, in Function order (complex.glsl).
constexpr const char* k_glsl_functions[] = {"c_exp", "c_log",  "c_sqrt", "c_sin",  "c_cos",
                                            "c_tan", "c_sinh", "c_cosh", "c_tanh", "c_conj",
                                            "c_abs", "c_arg",  "c_re",   "c_im",   "c_gamma"};

enum class Kind { number, name, plus, minus, star, slash, caret, open, close, end };

struct Token {
    Kind kind;
    size_t position;
    double number = 0.0;
    const Name* name = nullptr;
};

struct Failure {
    ExpressionError error;
};

[[noreturn]] void fail(size_t position, std::string message) {
    throw Failure{{position, std::move(message)}};
}

std::string describe(const Token& token, std::string_view text) {
    switch (token.kind) {
    case Kind::end:
        return "the end";
    case Kind::number: {
        size_t end = token.position;
        while (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) ||
                                     text[end] == '.' || text[end] == '+' || text[end] == '-'))
            ++end;
        return std::format("\"{}\"", text.substr(token.position, end - token.position));
    }
    case Kind::name:
        return std::format("\"{}\"", token.name->text);
    default:
        return std::format("\"{}\"", text[token.position]);
    }
}

// Numbers like 1.5e-3; "2e" and "2exp" are 2 followed by a name.
size_t scan_number(std::string_view text, size_t i) {
    auto digit = [&](size_t k) {
        return k < text.size() && std::isdigit(static_cast<unsigned char>(text[k]));
    };
    while (digit(i)) ++i;
    if (i < text.size() && text[i] == '.') {
        ++i;
        while (digit(i)) ++i;
    }
    if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
        size_t k = i + 1;
        if (k < text.size() && (text[k] == '+' || text[k] == '-')) ++k;
        if (digit(k)) {
            i = k;
            while (digit(i)) ++i;
        }
    }
    return i;
}

std::vector<Token> tokenize(std::string_view text) {
    std::vector<Token> tokens;
    size_t i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (std::isspace(static_cast<unsigned char>(c))) {
            ++i;
        } else if (std::isdigit(static_cast<unsigned char>(c)) ||
                   (c == '.' && i + 1 < text.size() &&
                    std::isdigit(static_cast<unsigned char>(text[i + 1])))) {
            const size_t end = scan_number(text, i);
            const std::string digits(text.substr(i, end - i));
            tokens.push_back({Kind::number, i, std::strtod(digits.c_str(), nullptr)});
            i = end;
        } else if (std::isalpha(static_cast<unsigned char>(c))) {
            size_t end = i;
            while (end < text.size() && std::isalpha(static_cast<unsigned char>(text[end]))) ++end;
            std::string word(text.substr(i, end - i));
            std::ranges::transform(word, word.begin(),
                                   [](char ch) { return static_cast<char>(std::tolower(ch)); });
            // Split into known names, the longest match first: "xsin" is x sin.
            for (size_t k = 0; k < word.size();) {
                const Name* best = nullptr;
                for (const Name& name : k_names)
                    if (std::string_view(word).substr(k).starts_with(name.text) &&
                        (!best || name.text.size() > best->text.size()))
                        best = &name;
                if (!best) {
                    if (k == 0) fail(i, std::format("unknown name \"{}\"", word));
                    fail(i + k,
                         std::format("unknown name \"{}\" (in \"{}\")", word.substr(k), word));
                }
                tokens.push_back({Kind::name, i + k, 0.0, best});
                k += best->text.size();
            }
            i = end;
        } else {
            Kind kind;
            switch (c) {
            case '+':
                kind = Kind::plus;
                break;
            case '-':
                kind = Kind::minus;
                break;
            case '*':
                kind = Kind::star;
                break;
            case '/':
                kind = Kind::slash;
                break;
            case '^':
                kind = Kind::caret;
                break;
            case '(':
                kind = Kind::open;
                break;
            case ')':
                kind = Kind::close;
                break;
            default:
                fail(i, std::format("unexpected character \"{}\"", c));
            }
            tokens.push_back({kind, i});
            ++i;
        }
    }
    tokens.push_back({Kind::end, text.size()});
    return tokens;
}

complex apply(Function f, complex z) {
    switch (f) {
    case Function::exp:
        return std::exp(z);
    case Function::log:
        return std::log(z);
    case Function::sqrt:
        return std::sqrt(z);
    case Function::sin:
        return std::sin(z);
    case Function::cos:
        return std::cos(z);
    case Function::tan:
        return std::tan(z);
    case Function::sinh:
        return std::sinh(z);
    case Function::cosh:
        return std::cosh(z);
    case Function::tanh:
        return std::tanh(z);
    case Function::conj:
        return std::conj(z);
    case Function::abs:
        return std::abs(z);
    case Function::arg:
        return std::arg(z);
    case Function::re:
        return z.real();
    case Function::im:
        return z.imag();
    case Function::gamma:
        return complex_functions::gamma(z);
    }
    return {};
}

// A float literal GLSL accepts: "2.0", "-1.5e-07".
std::string glsl_float(double value) {
    if (value == 0.0) return "0.0";
    std::string text = std::format("{:.9g}", value);
    if (text.find_first_of(".e") == std::string::npos) text += ".0";
    return text;
}

} // namespace

class ExpressionParser {
public:
    ExpressionParser(std::string_view text) : text_(text), tokens_(tokenize(text)) {}

    Expression parse() {
        out_.root_ = sum();
        if (peek().kind != Kind::end)
            fail(peek().position, peek().kind == Kind::close
                                      ? "unmatched \")\""
                                      : std::format("unexpected {}", describe(peek(), text_)));
        check_numbers(out_.root_);
        return std::move(out_);
    }

private:
    const Token& peek() const { return tokens_[next_]; }
    const Token& take() { return tokens_[next_++]; }

    // sum := term (('+' | '-') term)*
    int sum() {
        Nesting nesting(*this);
        int left = term();
        while (peek().kind == Kind::plus || peek().kind == Kind::minus) {
            const Token& op = take();
            left =
                binary(op.kind == Kind::plus ? Op::add : Op::subtract, left, term(), op.position);
        }
        return left;
    }

    // term := unary (('*' | '/' | implicit) unary)*
    int term() {
        int left = unary();
        for (;;) {
            const Token& token = peek();
            if (token.kind == Kind::star || token.kind == Kind::slash) {
                take();
                const int right = unary();
                left = binary(token.kind == Kind::star ? Op::multiply : Op::divide, left, right,
                              token.position);
            } else if (token.kind == Kind::number) { // "u 2" is more likely a typo than u * 2
                fail(token.position,
                     std::format("expected an operator before {}", describe(token, text_)));
            } else if (token.kind == Kind::name || token.kind == Kind::open) {
                const size_t position = token.position;
                left = binary(Op::multiply, left, unary(), position); // 2u, u(u+1)
            } else {
                return left;
            }
        }
    }

    // unary := ('-' | '+') unary | power
    int unary() {
        Nesting nesting(*this);
        if (peek().kind == Kind::minus) {
            const size_t position = take().position;
            return make({Op::negate, {}, unary()}, position);
        }
        if (peek().kind == Kind::plus) {
            take();
            return unary();
        }
        return power();
    }

    // power := primary ('^' unary)?    right-associative: 2^3^2 = 2^(3^2)
    int power() {
        const int base = primary();
        if (peek().kind != Kind::caret) return base;
        const size_t position = take().position;
        const int exponent = unary();
        const Expression::Node& e = out_.nodes_[exponent];
        if (e.op == Op::number && e.value.imag() == 0.0 &&
            std::abs(e.value.real()) <= k_max_integer_power &&
            e.value.real() == std::round(e.value.real()))
            return make({Op::integer_power, {}, base, -1, static_cast<int>(e.value.real())},
                        position);
        return binary(Op::power, base, exponent, position);
    }

    // primary := number | constant | variable | function '(' sum ')' | '(' sum ')'
    int primary() {
        const Token& token = take();
        switch (token.kind) {
        case Kind::number:
            return number(token.number, token.position);
        case Kind::open: {
            const int inside = sum();
            expect_close(token.position, "\"(\"");
            return inside;
        }
        case Kind::name: {
            const Name& name = *token.name;
            switch (name.atom) {
            case Atom::constant:
                return number(name.value, token.position);
            case Atom::u:
                return make({Op::u}, token.position);
            case Atom::x:
                return make({Op::x}, token.position);
            case Atom::y:
                return make({Op::y}, token.position);
            case Atom::function:
                break;
            }
            if (peek().kind != Kind::open)
                fail(peek().position, std::format("expected \"(\" after {}", name.text));
            const size_t open = take().position;
            if (peek().kind == Kind::close)
                fail(peek().position, std::format("{}() needs an argument", name.text));
            const int argument = sum();
            expect_close(open, std::format("the argument of {}", name.text));
            return make({Op::call, name.function, argument}, token.position);
        }
        case Kind::end:
            fail(token.position, "expected a value at the end");
        case Kind::close:
            fail(token.position, "expected a value before \")\"");
        default:
            fail(token.position, std::format("expected a value, found {}", describe(token, text_)));
        }
    }

    void expect_close(size_t open, std::string_view what) {
        if (peek().kind == Kind::close) {
            take();
            return;
        }
        if (peek().kind == Kind::end) fail(open, std::format("missing \")\" after {}", what));
        fail(peek().position,
             std::format("expected \")\" after {}, found {}", what, describe(peek(), text_)));
    }

    int number(complex value, size_t position) {
        Expression::Node node{Op::number};
        node.value = value;
        return push(node, position);
    }

    int binary(Op op, int left, int right, size_t position) {
        return make({op, {}, left, right}, position);
    }

    // Appends a node, folding it into a number if its operands are numbers.
    int make(Expression::Node node, size_t position) {
        const auto is_number = [&](int index) {
            return index < 0 || out_.nodes_[index].op == Op::number;
        };
        if (node.op != Op::number && node.op != Op::u && node.op != Op::x && node.op != Op::y &&
            is_number(node.left) && is_number(node.right)) {
            // The operands are the last nodes (a folded subtree leaves only its number).
            const auto first = static_cast<size_t>(node.left);
            const complex value = out_.evaluate(push(node, position), {});
            if (!std::isfinite(value.real()) || !std::isfinite(value.imag()))
                fail(position, "this constant is not finite");
            out_.nodes_.resize(first);
            positions_.resize(first);
            // No signed zeros: -1 is (-1, +0), on the upper side of the branch cuts.
            return number({value.real() + 0.0, value.imag() + 0.0}, position);
        }
        return push(node, position);
    }

    int push(const Expression::Node& node, size_t position) {
        out_.nodes_.push_back(node);
        positions_.resize(out_.nodes_.size());
        positions_.back() = position;
        return static_cast<int>(out_.nodes_.size()) - 1;
    }

    void check_numbers(int index) {
        if (index < 0) return;
        const Expression::Node& node = out_.nodes_[index];
        if (node.op == Op::number && (std::abs(node.value.real()) > k_max_gpu_number ||
                                      std::abs(node.value.imag()) > k_max_gpu_number))
            fail(positions_[index], "number too large for the GPU (fp32, about 3e38)");
        check_numbers(node.left);
        check_numbers(node.right);
    }

    struct Nesting {
        explicit Nesting(ExpressionParser& p) : parser(p) {
            if (++parser.depth_ > k_max_depth) fail(parser.peek().position, "nested too deeply");
        }
        ~Nesting() { --parser.depth_; }
        ExpressionParser& parser;
    };

    std::string_view text_;
    std::vector<Token> tokens_;
    size_t next_ = 0;
    int depth_ = 0;
    Expression out_;
    std::vector<size_t> positions_;
};

std::string ExpressionError::what() const {
    return std::format("column {}: {}", position + 1, message);
}

std::expected<Expression, ExpressionError> Expression::parse(std::string_view text) {
    if (text.size() > k_max_length)
        return std::unexpected(
            ExpressionError{k_max_length, std::format("longer than {} characters", k_max_length)});
    try {
        if (text.find_first_not_of(" \t\r\n") == std::string_view::npos)
            fail(0, "empty expression");
        return ExpressionParser(text).parse();
    } catch (const Failure& failure) {
        return std::unexpected(failure.error);
    }
}

bool Expression::constant() const {
    return nodes_[root_].op == Op::number;
}

complex Expression::evaluate(complex u) const {
    return evaluate(root_, u);
}

complex Expression::evaluate(int index, complex u) const {
    const Node& node = nodes_[index];
    switch (node.op) {
    case Op::number:
        return node.value;
    case Op::u:
        return u;
    case Op::x:
        return u.real();
    case Op::y:
        return u.imag();
    case Op::negate:
        return -evaluate(node.left, u);
    case Op::add:
        return evaluate(node.left, u) + evaluate(node.right, u);
    case Op::subtract:
        return evaluate(node.left, u) - evaluate(node.right, u);
    case Op::multiply:
        return evaluate(node.left, u) * evaluate(node.right, u);
    case Op::divide:
        return evaluate(node.left, u) / evaluate(node.right, u);
    case Op::power:
        return complex_functions::power(evaluate(node.left, u), evaluate(node.right, u));
    case Op::integer_power:
        return complex_functions::integer_power(evaluate(node.left, u), node.integer);
    case Op::call:
        return apply(node.function, evaluate(node.left, u));
    }
    return {};
}

std::string Expression::glsl() const {
    return glsl(root_);
}

std::string Expression::glsl(int index) const {
    const Node& node = nodes_[index];
    switch (node.op) {
    case Op::number:
        return std::format("vec2({}, {})", glsl_float(node.value.real()),
                           glsl_float(node.value.imag()));
    case Op::u:
        return "u";
    case Op::x:
        return "vec2(u.x, 0.0)";
    case Op::y:
        return "vec2(u.y, 0.0)";
    case Op::negate:
        return std::format("(-{})", glsl(node.left));
    case Op::add:
        return std::format("({} + {})", glsl(node.left), glsl(node.right));
    case Op::subtract:
        return std::format("({} - {})", glsl(node.left), glsl(node.right));
    case Op::multiply:
        return std::format("c_mul({}, {})", glsl(node.left), glsl(node.right));
    case Op::divide:
        return std::format("c_div({}, {})", glsl(node.left), glsl(node.right));
    case Op::power:
        return std::format("c_pow({}, {})", glsl(node.left), glsl(node.right));
    case Op::integer_power:
        return std::format("c_powi({}, {})", glsl(node.left), node.integer);
    case Op::call:
        return std::format("{}({})", k_glsl_functions[static_cast<size_t>(node.function)],
                           glsl(node.left));
    }
    return {};
}

namespace complex_functions {

complex gamma(complex z) {
    // Lanczos, g = 7, n = 9 (the coefficients of Numerical Recipes / Godfrey).
    static constexpr double p[] = {
        0.99999999999980993,  676.5203681218851,     -1259.1392167224028,
        771.32342877765313,   -176.61502916214059,   12.507343278686905,
        -0.13857109526572012, 9.9843695780195716e-6, 1.5056327351493116e-7};
    if (z.real() < 0.5) return k_pi / (std::sin(k_pi * z) * gamma(1.0 - z));
    z -= 1.0;
    complex x = p[0];
    for (int i = 1; i < 9; ++i) x += p[i] / (z + static_cast<double>(i));
    const complex t = z + 7.5;
    return std::sqrt(2.0 * k_pi) * std::exp((z + 0.5) * std::log(t) - t) * x;
}

complex integer_power(complex a, int n) {
    complex result = 1.0, base = a;
    for (int m = std::abs(n); m > 0; m >>= 1) {
        if (m & 1) result *= base;
        base *= base;
    }
    return n < 0 ? 1.0 / result : result;
}

complex power(complex a, complex b) {
    if (a == 0.0)
        return b.real() > 0.0 ? complex(0.0) : complex(std::numeric_limits<double>::infinity());
    return std::exp(b * std::log(a));
}

} // namespace complex_functions

} // namespace mj
