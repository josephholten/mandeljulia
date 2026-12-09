#pragma once

// The serialisable fields of the state structs, described once. Visitors walk these
// descriptions: JSON reading and writing (state.cpp) and the overlay's field listing.
// Adding a field to a state struct means adding one line here.
//
// A visitor provides:
//   number(name, double&, Bounds)           JSON number
//   coordinate(name, double&, Bounds)       decimal string (arbitrary precision later)
//   coordinates(name, Vec4&)                four decimal strings
//   columns(name, Mat4&)                    four columns of four numbers
//   integer(name, int&, int min, int max)
//   enumeration(name, E&, names)            string; names[i] is the name of value i
//   object(name, T&)                        nested struct, described by describe(visitor, T&)
// `Self` may be const-qualified, so one description serves readers and writers.

#include "core/state.hpp"

#include <concepts>
#include <limits>
#include <string_view>
#include <type_traits>

namespace mj {

struct Bounds {
    double min = -std::numeric_limits<double>::infinity();
    double max = std::numeric_limits<double>::infinity();
};

inline constexpr std::string_view k_formula_names[] = {"complex_pair"};

template <class Self, class T>
concept same_or_const = std::same_as<std::remove_const_t<Self>, T>;

template <class V, same_or_const<Palette> Self> void describe(V& v, Self& palette) {
    v.number("frequency", palette.frequency, {0.0, 1e3});
    v.number("phase", palette.phase, {});
}

template <class V, same_or_const<Frame> Self> void describe(V& v, Self& frame) {
    v.coordinates("origin", frame.origin);
    v.columns("axes", frame.axes);
    v.coordinate("scale", frame.scale, {std::numeric_limits<double>::min(), 1e6});
}

template <class V, same_or_const<ViewState> Self> void describe(V& v, Self& state) {
    v.enumeration("formula", state.formula, k_formula_names);
    v.integer("slice", state.slice_dim, 2, 3);
    v.object("frame", state.frame);
    v.integer("iterations", state.max_iterations, 1, 100'000'000);
    v.number("bailout", state.bailout, {2.0, 1e300});
    v.object("palette", state.palette);
}

} // namespace mj
