#pragma once

// The complete, serialisable view state. One state file is one preset; partial files layer
// on top of a full state (apply_json only touches the keys it contains).

#include "core/so4.hpp"

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace mj {

struct Error {
    std::string message;
};

template <class T> using Result = std::expected<T, Error>;

inline constexpr int k_state_schema = 1;

enum class Formula {
    complex_pair, // z <- z^2 + c on (z0, c) in C^2 = R^4: (x, y, z, w) = (Re z0, Im z0, Re c, Im c)
};

// An affine frame in R^4. The slice is spanned by the first `slice_dim` axes through `origin`.
struct Frame {
    Vec4 origin{0.0, 0.0, -0.5, 0.0};
    Mat4 axes = {Vec4{0, 0, 1, 0}, Vec4{0, 0, 0, 1}, Vec4{1, 0, 0, 0}, Vec4{0, 1, 0, 0}};
    double scale = 1.25; // half the view height, in world units

    bool operator==(const Frame&) const = default;
};

struct Palette {
    double frequency = 0.03; // palette cycles per smooth iteration
    double phase = 0.0;

    bool operator==(const Palette&) const = default;
};

struct ViewState {
    Formula formula = Formula::complex_pair;
    int slice_dim = 2;
    Frame frame;
    int max_iterations = 500;
    double bailout = 256.0; // escape radius
    Palette palette;

    bool operator==(const ViewState&) const = default;
};

// Apply the keys present in `json` to `state`. Unknown keys and invalid values are errors;
// on error `state` is left unchanged.
Result<void> apply_json(ViewState& state, std::string_view json);

// Full state as JSON, with a stable key order and layout (diff-friendly).
std::string to_json(const ViewState& state);

// Every field as (dotted path, display text), in description order. For the overlay.
struct FieldText {
    std::string path;
    std::string value;
};
std::vector<FieldText> list_fields(const ViewState& state);

// Read a state file and apply it on top of `base`.
Result<ViewState> load_state_file(const std::filesystem::path& path, ViewState base = {});
Result<void> save_state_file(const std::filesystem::path& path, const ViewState& state);

std::string_view formula_name(Formula formula);

} // namespace mj
