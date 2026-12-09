#pragma once

// Arbitrary-precision decimal numbers, for the coordinates that must survive deep zooms (the
// view origin). Addition, subtraction and multiplication are exact; rounding happens only where
// asked for. State files store the decimal text itself, so JSON round trips are exact, and
// nothing here needs MPFR.

#include "core/so4.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mj {

class Decimal {
public:
    Decimal() = default;
    // The shortest decimal that rounds to x (the digits JSON shows for x); 0 if not finite.
    Decimal(double x);

    // JSON number syntax: -?digits(.digits)?([eE][+-]?digits)?. Nothing for anything else, or
    // for values outside about 1e-1100 ... 1e308.
    static std::optional<Decimal> parse(std::string_view text);
    // The exact value of x (up to 767 significant digits).
    static Decimal exact(double x);

    // Canonical text: positional for 1e-7 <= |x| < 1e21, else d.ddde-N (as JSON writers do).
    std::string to_string() const;
    // Correctly rounded; 0 or +-infinity outside the double range.
    double to_double() const;

    bool is_zero() const { return digits_.empty(); }
    bool negative() const { return negative_; }
    // Decimal places in use: the value is a multiple of 10^-places() (0 has none).
    long places() const { return digits_.empty() ? 0 : -static_cast<long>(exponent_); }
    // floor(log10 |x|); 0 for 0.
    long magnitude() const;

    // The nearest multiple of 10^-places, ties to even.
    Decimal rounded(long places) const;

    Decimal operator-() const;
    friend Decimal operator+(const Decimal& a, const Decimal& b);
    friend Decimal operator-(const Decimal& a, const Decimal& b);
    friend Decimal operator*(const Decimal& a, const Decimal& b);
    bool operator==(const Decimal&) const = default; // the representation is canonical

private:
    void canonicalize();

    bool negative_ = false;
    std::int64_t exponent_ = 0;        // value = (-1)^negative * digits * 10^exponent
    std::vector<std::uint8_t> digits_; // least significant first; no zeros at either end
};

// A point of R^4 with decimal coordinates.
using Point4 = std::array<Decimal, 4>;

Point4 to_point4(const Vec4& v); // shortest decimals, as Decimal(double)
Vec4 to_vec4(const Point4& p);
// a - b, computed exactly and then rounded to double: accurate even when a and b agree in more
// digits than a double holds.
Vec4 difference(const Point4& a, const Point4& b);
// p + s * d, exact, then rounded to `places` decimal places.
Point4 add_scaled(const Point4& p, const Decimal& s, const Point4& d, long places);
Point4 add(const Point4& p, const Vec4& offset, long places);

} // namespace mj
