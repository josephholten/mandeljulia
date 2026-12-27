#include "core/coordinates.hpp"

#include "core/compat.hpp"
#include "core/navigation.hpp"

#include <algorithm>
#include <array>

namespace mj {
namespace {

// The names of the two complex numbers, or nothing for the R^4 formulas.
struct ComplexNames {
    std::string_view first, second;
};
std::optional<ComplexNames> complex_names(Formula formula) {
    if (has_parameter_plane(formula)) return ComplexNames{"z0", "c"};
    if (formula == Formula::surface) return ComplexNames{"z", "w"};
    return std::nullopt;
}

constexpr std::array<std::string_view, 4> k_real_names{"x", "y", "z", "w"};

} // namespace

std::string coordinate_name(Formula formula, int axis) {
    const auto names = complex_names(formula);
    if (!names) return std::string(k_real_names[static_cast<size_t>(axis)]);
    return mj::format("{}.{}", axis < 2 ? names->first : names->second,
                      axis % 2 == 0 ? "re" : "im");
}

std::string axis_label(Formula formula, int axis) {
    const auto names = complex_names(formula);
    if (!names) return coordinate_name(formula, axis);
    return mj::format("{} {}", axis % 2 == 0 ? "Re" : "Im",
                      axis < 2 ? names->first : names->second);
}

std::vector<std::string> coordinate_names(Formula formula) {
    std::vector<std::string> out;
    if (const auto names = complex_names(formula))
        out = {std::string(names->first), std::string(names->second)};
    for (int axis = 0; axis < 4; ++axis) out.push_back(coordinate_name(formula, axis));
    return out;
}

std::string coordinate_help(Formula formula) {
    const auto names = complex_names(formula);
    if (!names) return "x, y, z, w (real)";
    return mj::format("{0} and {1} (complex, or {0}.re, {0}.im, {1}.re, {1}.im)", names->first,
                      names->second);
}

std::optional<CoordinateRange> find_coordinate(Formula formula, std::string_view name) {
    for (int axis = 0; axis < 4; ++axis)
        if (name == coordinate_name(formula, axis)) return CoordinateRange{axis, 1};
    if (const auto names = complex_names(formula)) {
        if (name == names->first) return CoordinateRange{0, 2};
        if (name == names->second) return CoordinateRange{2, 2};
    }
    return std::nullopt;
}

bool is_coordinate_name(std::string_view name) {
    return find_coordinate(Formula::complex_pair, name) ||
           find_coordinate(Formula::surface, name) ||
           find_coordinate(Formula::quaternion_mandelbrot, name);
}

std::optional<ComplexDecimal> parse_complex(std::string_view text) {
    std::string compact;
    for (const char c : text)
        if (c != ' ' && c != '\t') compact += c;
    const auto digit = [&](size_t k) {
        return k < compact.size() && compact[k] >= '0' && compact[k] <= '9';
    };
    std::optional<Decimal> re, im;
    size_t i = 0;
    while (i < compact.size()) {
        bool negative = false;
        if (compact[i] == '+' || compact[i] == '-')
            negative = compact[i++] == '-';
        else if (i > 0)
            return std::nullopt; // the second part needs a sign
        // Decimal's syntax is JSON's; ".5" and "5." are fine here too.
        std::string number;
        while (digit(i)) number += compact[i++];
        bool any = !number.empty();
        if (!any) number = "0";
        if (i < compact.size() && compact[i] == '.') {
            ++i;
            std::string fraction;
            while (digit(i)) fraction += compact[i++];
            if (!any && fraction.empty()) return std::nullopt;
            any = true;
            if (!fraction.empty()) number += "." + fraction;
        }
        if (any && i < compact.size() && (compact[i] == 'e' || compact[i] == 'E')) {
            size_t k = i + 1;
            if (k < compact.size() && (compact[k] == '+' || compact[k] == '-')) ++k;
            if (!digit(k)) return std::nullopt;
            while (digit(k)) ++k;
            number += compact.substr(i, k - i);
            i = k;
        }
        const bool imaginary = i < compact.size() && compact[i] == 'i';
        if (imaginary) ++i;
        if (!any) {
            if (!imaginary) return std::nullopt;
            number = "1"; // i alone
        }
        auto value = Decimal::parse(number);
        std::optional<Decimal>& part = imaginary ? im : re;
        if (!value || part) return std::nullopt;
        part = negative ? -*value : *value;
    }
    if (!re && !im) return std::nullopt;
    return ComplexDecimal{re.value_or(Decimal()), im.value_or(Decimal())};
}

std::string complex_text(const Decimal& re, const Decimal& im) {
    if (im.is_zero()) return re.to_string();
    const std::string size = (im.negative() ? -im : im).to_string();
    const std::string imaginary = (size == "1" ? "" : size) + "i";
    if (re.is_zero()) return (im.negative() ? "-" : "") + imaginary;
    return re.to_string() + (im.negative() ? "-" : "+") + imaginary;
}

std::string point_text(Formula formula, const Point4& p, bool sparse, std::string_view prefix) {
    std::string out;
    const auto add = [&](std::string_view name, const Decimal& re, const Decimal& im) {
        if (sparse && re.is_zero() && im.is_zero()) return;
        out += mj::format("{}{}{}={}", out.empty() ? "" : " ", prefix, name, complex_text(re, im));
    };
    if (const auto names = complex_names(formula)) {
        add(names->first, p[0], p[1]);
        add(names->second, p[2], p[3]);
    } else {
        for (size_t axis = 0; axis < 4; ++axis) add(k_real_names[axis], p[axis], Decimal());
    }
    return out;
}

} // namespace mj
