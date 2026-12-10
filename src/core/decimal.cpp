#include "core/decimal.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace mj {
namespace {

// Bounds on the digit positions of a parsed value: far beyond any double, small enough that
// aligning two values never allocates much.
constexpr long k_max_magnitude = 308;
constexpr long k_min_position = -1100;

using Digits = std::vector<std::uint8_t>;

// |a| <=> |b| for digit strings with the same exponent (least significant first).
int compare_magnitudes(const Digits& a, const Digits& b) {
    if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    for (size_t i = a.size(); i-- > 0;)
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

Digits add_magnitudes(const Digits& a, const Digits& b) {
    Digits sum(std::max(a.size(), b.size()) + 1, 0);
    int carry = 0;
    for (size_t i = 0; i < sum.size(); ++i) {
        int d = carry + (i < a.size() ? a[i] : 0) + (i < b.size() ? b[i] : 0);
        carry = d >= 10;
        sum[i] = static_cast<std::uint8_t>(d - 10 * carry);
    }
    return sum;
}

// a - b for |a| >= |b|.
Digits subtract_magnitudes(const Digits& a, const Digits& b) {
    Digits difference(a.size(), 0);
    int borrow = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        int d = a[i] - borrow - (i < b.size() ? b[i] : 0);
        borrow = d < 0;
        difference[i] = static_cast<std::uint8_t>(d + 10 * borrow);
    }
    return difference;
}

// The digits of `d` shifted up by `zeros` places.
Digits shifted(const Digits& d, std::int64_t zeros) {
    Digits out(static_cast<size_t>(zeros), 0);
    out.insert(out.end(), d.begin(), d.end());
    return out;
}

} // namespace

Decimal::Decimal(double x) {
    if (!std::isfinite(x) || x == 0.0) return;
    char buffer[64];
    const auto [end, ec] = std::to_chars(buffer, buffer + sizeof buffer, x);
    if (ec == std::errc{})
        *this = *parse(std::string_view(buffer, static_cast<size_t>(end - buffer)));
}

Decimal Decimal::exact(double x) {
    if (!std::isfinite(x) || x == 0.0) return {};
    char buffer[1024];
    const auto [end, ec] =
        std::to_chars(buffer, buffer + sizeof buffer, x, std::chars_format::scientific, 800);
    return ec == std::errc{} ? *parse(std::string_view(buffer, static_cast<size_t>(end - buffer)))
                             : Decimal(x);
}

std::optional<Decimal> Decimal::parse(std::string_view text) {
    size_t i = 0;
    const size_t n = text.size();
    auto is_digit = [&](size_t k) { return k < n && text[k] >= '0' && text[k] <= '9'; };
    Decimal d;
    d.negative_ = i < n && text[i] == '-';
    if (d.negative_) ++i;
    std::string mantissa; // most significant first
    if (!is_digit(i)) return std::nullopt;
    while (is_digit(i)) mantissa += text[i++];
    std::int64_t exponent = 0;
    if (i < n && text[i] == '.') {
        ++i;
        if (!is_digit(i)) return std::nullopt;
        while (is_digit(i)) {
            mantissa += text[i++];
            --exponent;
        }
    }
    if (i < n && (text[i] == 'e' || text[i] == 'E')) {
        ++i;
        const bool negative_exponent = i < n && text[i] == '-';
        if (i < n && (text[i] == '-' || text[i] == '+')) ++i;
        if (!is_digit(i)) return std::nullopt;
        std::int64_t e = 0;
        while (is_digit(i)) {
            e = 10 * e + (text[i++] - '0');
            if (e > 10'000'000) return std::nullopt;
        }
        exponent += negative_exponent ? -e : e;
    }
    if (i != n) return std::nullopt;
    d.exponent_ = exponent;
    d.digits_.resize(mantissa.size());
    for (size_t k = 0; k < mantissa.size(); ++k)
        d.digits_[k] = static_cast<std::uint8_t>(mantissa[mantissa.size() - 1 - k] - '0');
    d.canonicalize();
    if (!d.is_zero() && (d.magnitude() > k_max_magnitude || d.exponent_ < k_min_position))
        return std::nullopt;
    return d;
}

void Decimal::canonicalize() {
    const auto first = std::ranges::find_if(digits_, [](std::uint8_t x) { return x != 0; });
    exponent_ += first - digits_.begin();
    digits_.erase(digits_.begin(), first);
    while (!digits_.empty() && digits_.back() == 0) digits_.pop_back();
    if (digits_.empty()) {
        negative_ = false;
        exponent_ = 0;
    }
}

long Decimal::magnitude() const {
    return is_zero() ? 0
                     : static_cast<long>(exponent_ + static_cast<std::int64_t>(digits_.size())) - 1;
}

std::string Decimal::to_string() const {
    if (is_zero()) return "0";
    std::string digits(digits_.size(), '0');
    for (size_t k = 0; k < digits_.size(); ++k)
        digits[digits_.size() - 1 - k] = static_cast<char>('0' + digits_[k]);
    std::string out = negative_ ? "-" : "";
    const long m = magnitude();
    if (m < -6 || m >= 21) {
        out += digits[0];
        if (digits.size() > 1) out += "." + digits.substr(1);
        return out + "e" + std::to_string(m);
    }
    if (exponent_ >= 0) return out + digits + std::string(static_cast<size_t>(exponent_), '0');
    const size_t places = static_cast<size_t>(-exponent_);
    if (digits.size() > places)
        return out + digits.substr(0, digits.size() - places) + "." +
               digits.substr(digits.size() - places);
    return out + "0." + std::string(places - digits.size(), '0') + digits;
}

double Decimal::to_double() const {
    if (is_zero()) return 0.0;
    if (magnitude() > 309) return negative_ ? -HUGE_VAL : HUGE_VAL;
    if (magnitude() < -330) return negative_ ? -0.0 : 0.0;
    std::string text(digits_.size(), '0');
    for (size_t k = 0; k < digits_.size(); ++k)
        text[digits_.size() - 1 - k] = static_cast<char>('0' + digits_[k]);
    text += "e" + std::to_string(exponent_);
    // strtod rather than std::from_chars, which Apple's libc++ lacks for floating point. The
    // text has no decimal point, so the locale does not matter; out of range it returns
    // HUGE_VAL or 0.
    const double x = std::strtod(text.c_str(), nullptr);
    return negative_ ? -x : x;
}

Decimal Decimal::rounded(long places) const {
    const std::int64_t drop = -static_cast<std::int64_t>(places) - exponent_;
    if (is_zero() || drop <= 0) return *this;
    Decimal r;
    r.negative_ = negative_;
    r.exponent_ = -static_cast<std::int64_t>(places);
    const size_t k = static_cast<size_t>(drop);
    if (k <= digits_.size())
        r.digits_.assign(digits_.begin() + static_cast<std::ptrdiff_t>(k), digits_.end());
    // Round half to even on the dropped digits.
    const int first = k <= digits_.size() ? digits_[k - 1] : 0;
    const bool rest =
        k >= 2 &&
        std::any_of(digits_.begin(),
                    digits_.begin() + static_cast<std::ptrdiff_t>(std::min(k - 1, digits_.size())),
                    [](std::uint8_t x) { return x != 0; });
    const bool odd = !r.digits_.empty() && r.digits_[0] % 2 == 1;
    if (first > 5 || (first == 5 && (rest || odd))) {
        Digits one{1};
        r.digits_ = add_magnitudes(r.digits_, one);
    }
    r.canonicalize();
    return r;
}

Decimal Decimal::operator-() const {
    Decimal r = *this;
    if (!r.is_zero()) r.negative_ = !r.negative_;
    return r;
}

Decimal operator+(const Decimal& a, const Decimal& b) {
    if (a.is_zero()) return b;
    if (b.is_zero()) return a;
    const std::int64_t e = std::min(a.exponent_, b.exponent_);
    const Digits x = shifted(a.digits_, a.exponent_ - e), y = shifted(b.digits_, b.exponent_ - e);
    Decimal r;
    r.exponent_ = e;
    if (a.negative_ == b.negative_) {
        r.digits_ = add_magnitudes(x, y);
        r.negative_ = a.negative_;
    } else if (compare_magnitudes(x, y) >= 0) {
        r.digits_ = subtract_magnitudes(x, y);
        r.negative_ = a.negative_;
    } else {
        r.digits_ = subtract_magnitudes(y, x);
        r.negative_ = b.negative_;
    }
    r.canonicalize();
    return r;
}

Decimal operator-(const Decimal& a, const Decimal& b) {
    return a + (-b);
}

Decimal operator*(const Decimal& a, const Decimal& b) {
    if (a.is_zero() || b.is_zero()) return {};
    std::vector<std::uint32_t> product(a.digits_.size() + b.digits_.size() + 1, 0);
    for (size_t i = 0; i < a.digits_.size(); ++i) {
        std::uint32_t carry = 0;
        for (size_t j = 0; j < b.digits_.size(); ++j) {
            const std::uint32_t t = product[i + j] + a.digits_[i] * b.digits_[j] + carry;
            product[i + j] = t % 10;
            carry = t / 10;
        }
        for (size_t k = i + b.digits_.size(); carry; ++k) {
            const std::uint32_t t = product[k] + carry;
            product[k] = t % 10;
            carry = t / 10;
        }
    }
    Decimal r;
    r.negative_ = a.negative_ != b.negative_;
    r.exponent_ = a.exponent_ + b.exponent_;
    r.digits_.assign(product.begin(), product.end());
    r.canonicalize();
    return r;
}

Point4 to_point4(const Vec4& v) {
    return {Decimal(v[0]), Decimal(v[1]), Decimal(v[2]), Decimal(v[3])};
}

Vec4 to_vec4(const Point4& p) {
    return {p[0].to_double(), p[1].to_double(), p[2].to_double(), p[3].to_double()};
}

Vec4 difference(const Point4& a, const Point4& b) {
    Vec4 d;
    for (size_t k = 0; k < 4; ++k) d[k] = (a[k] - b[k]).to_double();
    return d;
}

Point4 add_scaled(const Point4& p, const Decimal& s, const Point4& d, long places) {
    Point4 out;
    for (size_t k = 0; k < 4; ++k) out[k] = (p[k] + s * d[k]).rounded(places);
    return out;
}

Point4 add(const Point4& p, const Vec4& offset, long places) {
    Point4 out;
    for (size_t k = 0; k < 4; ++k)
        out[k] = offset[k] == 0.0 ? p[k] : (p[k] + Decimal(offset[k])).rounded(places);
    return out;
}

} // namespace mj
