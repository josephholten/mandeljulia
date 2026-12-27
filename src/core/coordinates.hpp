#pragma once

// The world coordinates of R^4 by name, and complex values as typed. Every formula has one set of
// names:
//   complex_pair, burning_ship, tricorn          z0, c       (complex, or z0.re, z0.im, c.re, c.im)
//   quaternion_*, bicomplex_*, bristorbrot_*     x, y, z, w  (real)
//   surface, u -> (z(u), w(u))                   z, w        (complex, or z.re, z.im, w.re, w.im)
// Values are decimals and keep every digit: nothing here goes through double.

#include "core/state.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mj {

// Coordinate `axis` (0 to 3): "z0.re", "x".
std::string coordinate_name(Formula formula, int axis);
// The same as written in a figure: "Re z0", "x".
std::string axis_label(Formula formula, int axis);
// All names a command takes, the complex ones first: "z0", "c", "z0.re", ...
std::vector<std::string> coordinate_names(Formula formula);
// "z0 and c (complex, or z0.re, z0.im, c.re, c.im)", for messages.
std::string coordinate_help(Formula formula);

// The coordinates a name covers: one, or the two parts of a complex number.
struct CoordinateRange {
    int first = 0, count = 1;
};
std::optional<CoordinateRange> find_coordinate(Formula formula, std::string_view name);
// Whether some formula has a coordinate of this name.
bool is_coordinate_name(std::string_view name);

struct ComplexDecimal {
    Decimal re, im;
    bool operator==(const ComplexDecimal&) const = default;
};
// "-0.7436+0.1318i", "2", "i", "-i", "1e-3-2e-5i", "0.5i+1", ".5", with spaces around the signs.
std::optional<ComplexDecimal> parse_complex(std::string_view text);
// The same way back: "1-2i", "i", "0".
std::string complex_text(const Decimal& re, const Decimal& im);

// "c=1 z0=i" for the four coordinates of `p`; with `sparse`, without the zeros. `prefix` goes in
// front of every name.
std::string point_text(Formula formula, const Point4& p, bool sparse = false,
                       std::string_view prefix = "");

} // namespace mj
