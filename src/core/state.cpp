#include "core/state.hpp"

#include <yyjson.h>

#include <charconv>
#include <cmath>
#include <format>
#include <fstream>
#include <memory>
#include <sstream>

namespace mj {
namespace {

using Doc = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;

Error error_at(std::string_view path, std::string_view what) {
    return Error{std::format("{}: {}", path, what)};
}

// Shortest decimal that round-trips exactly.
std::string decimal(double value) {
    if (value == 0.0) value = 0.0; // no "-0"
    char buffer[32];
    auto [end, ec] = std::to_chars(buffer, buffer + sizeof buffer, value);
    return std::string(buffer, end);
}

Result<double> read_number(yyjson_val* value, std::string_view path) {
    if (!yyjson_is_num(value)) return std::unexpected(error_at(path, "expected a number"));
    const double number = yyjson_get_num(value);
    if (!std::isfinite(number)) return std::unexpected(error_at(path, "not finite"));
    return number;
}

// Coordinates are written as decimal strings so that future arbitrary-precision code can
// read them without loss; plain numbers are accepted for hand-written files.
Result<double> read_coordinate(yyjson_val* value, std::string_view path) {
    if (yyjson_is_num(value)) return read_number(value, path);
    if (!yyjson_is_str(value))
        return std::unexpected(error_at(path, "expected a decimal string or a number"));
    const char* text = yyjson_get_str(value);
    const char* end = text + yyjson_get_len(value);
    double number = 0.0;
    auto [last, ec] = std::from_chars(text, end, number);
    if (ec != std::errc{} || last != end || !std::isfinite(number))
        return std::unexpected(error_at(path, std::format("invalid decimal \"{}\"", text)));
    return number;
}

Result<int> read_int(yyjson_val* value, std::string_view path, int lo, int hi) {
    if (!yyjson_is_int(value)) return std::unexpected(error_at(path, "expected an integer"));
    const int64_t number = yyjson_get_sint(value);
    if (number < lo || number > hi)
        return std::unexpected(error_at(path, std::format("must be in [{}, {}]", lo, hi)));
    return static_cast<int>(number);
}

Result<Vec4> read_vec4(yyjson_val* value, std::string_view path, bool coordinates) {
    if (!yyjson_is_arr(value) || yyjson_arr_size(value) != 4)
        return std::unexpected(error_at(path, "expected an array of 4 entries"));
    Vec4 result{};
    for (size_t i = 0; i < 4; ++i) {
        const std::string entry = std::format("{}[{}]", path, i);
        auto number = coordinates ? read_coordinate(yyjson_arr_get(value, i), entry)
                                  : read_number(yyjson_arr_get(value, i), entry);
        if (!number) return std::unexpected(number.error());
        result[i] = *number;
    }
    return result;
}

Result<void> apply_frame(Frame& frame, yyjson_val* object) {
    if (!yyjson_is_obj(object)) return std::unexpected(Error{"frame: expected an object"});
    size_t index, count;
    yyjson_val *key, *value;
    yyjson_obj_foreach(object, index, count, key, value) {
        const std::string_view name = yyjson_get_str(key);
        const std::string path = std::format("frame.{}", name);
        if (name == "origin") {
            auto origin = read_vec4(value, path, true);
            if (!origin) return std::unexpected(origin.error());
            frame.origin = *origin;
        } else if (name == "axes") {
            if (!yyjson_is_arr(value) || yyjson_arr_size(value) != 4)
                return std::unexpected(error_at(path, "expected 4 columns"));
            for (size_t col = 0; col < 4; ++col) {
                auto column = read_vec4(yyjson_arr_get(value, col),
                                        std::format("{}[{}]", path, col), false);
                if (!column) return std::unexpected(column.error());
                frame.axes[col] = *column;
            }
        } else if (name == "scale") {
            auto scale = read_coordinate(value, path);
            if (!scale) return std::unexpected(scale.error());
            if (*scale <= 0.0) return std::unexpected(error_at(path, "must be positive"));
            frame.scale = *scale;
        } else {
            return std::unexpected(error_at(path, "unknown key"));
        }
    }
    return {};
}

Result<void> apply_palette(Palette& palette, yyjson_val* object) {
    if (!yyjson_is_obj(object)) return std::unexpected(Error{"palette: expected an object"});
    size_t index, count;
    yyjson_val *key, *value;
    yyjson_obj_foreach(object, index, count, key, value) {
        const std::string_view name = yyjson_get_str(key);
        const std::string path = std::format("palette.{}", name);
        double* target = name == "frequency" ? &palette.frequency
                         : name == "phase"   ? &palette.phase
                                             : nullptr;
        if (!target) return std::unexpected(error_at(path, "unknown key"));
        auto number = read_number(value, path);
        if (!number) return std::unexpected(number.error());
        *target = *number;
    }
    return {};
}

Result<Formula> parse_formula(yyjson_val* value) {
    if (yyjson_is_str(value) && std::string_view(yyjson_get_str(value)) == "complex_pair")
        return Formula::complex_pair;
    return std::unexpected(Error{"formula: expected \"complex_pair\""});
}

} // namespace

std::string_view formula_name(Formula formula) {
    switch (formula) {
    case Formula::complex_pair: return "complex_pair";
    }
    return "?";
}

Result<void> apply_json(ViewState& state, std::string_view json) {
    yyjson_read_err read_error{};
    Doc doc(yyjson_read_opts(const_cast<char*>(json.data()), json.size(), 0, nullptr, &read_error),
            yyjson_doc_free);
    if (!doc)
        return std::unexpected(
            Error{std::format("JSON error at byte {}: {}", read_error.pos, read_error.msg)});
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    if (!yyjson_is_obj(root)) return std::unexpected(Error{"expected a JSON object"});

    ViewState next = state;
    size_t index, count;
    yyjson_val *key, *value;
    yyjson_obj_foreach(root, index, count, key, value) {
        const std::string_view name = yyjson_get_str(key);
        Result<void> applied;
        if (name == "schema") {
            auto schema = read_int(value, "schema", 1, k_state_schema);
            if (!schema) applied = std::unexpected(schema.error());
        } else if (name == "formula") {
            auto formula = parse_formula(value);
            if (formula) next.formula = *formula;
            else applied = std::unexpected(formula.error());
        } else if (name == "slice") {
            auto slice = read_int(value, "slice", 2, 3);
            if (slice) next.slice_dim = *slice;
            else applied = std::unexpected(slice.error());
        } else if (name == "frame") {
            applied = apply_frame(next.frame, value);
        } else if (name == "iterations") {
            auto iterations = read_int(value, "iterations", 1, 100'000'000);
            if (iterations) next.max_iterations = *iterations;
            else applied = std::unexpected(iterations.error());
        } else if (name == "bailout") {
            auto bailout = read_number(value, "bailout");
            if (bailout && *bailout < 2.0)
                bailout = std::unexpected(Error{"bailout: must be at least 2"});
            if (bailout) next.bailout = *bailout;
            else applied = std::unexpected(bailout.error());
        } else if (name == "palette") {
            applied = apply_palette(next.palette, value);
        } else {
            applied = std::unexpected(Error{std::format("{}: unknown key", name)});
        }
        if (!applied) return applied;
    }

    // Hand-written axes (e.g. 0.7071) are accepted if nearly orthonormal and then cleaned up.
    const double error = orthonormality_error(next.frame.axes);
    if (error > 1e-3)
        return std::unexpected(Error{
            std::format("frame.axes: columns are not orthonormal (error {:.3g})", error)});
    if (error > 0.0) next.frame.axes = orthonormalize(next.frame.axes);

    state = next;
    return {};
}

std::string to_json(const ViewState& state) {
    const Frame& f = state.frame;
    std::string axes;
    for (int col = 0; col < 4; ++col)
        axes += std::format("      [{}, {}, {}, {}]{}\n", decimal(f.axes[col][0]),
                            decimal(f.axes[col][1]), decimal(f.axes[col][2]),
                            decimal(f.axes[col][3]), col < 3 ? "," : "");
    return std::format(
        "{{\n"
        "  \"schema\": {},\n"
        "  \"formula\": \"{}\",\n"
        "  \"slice\": {},\n"
        "  \"frame\": {{\n"
        "    \"origin\": [\"{}\", \"{}\", \"{}\", \"{}\"],\n"
        "    \"axes\": [\n{}    ],\n"
        "    \"scale\": \"{}\"\n"
        "  }},\n"
        "  \"iterations\": {},\n"
        "  \"bailout\": {},\n"
        "  \"palette\": {{\"frequency\": {}, \"phase\": {}}}\n"
        "}}\n",
        k_state_schema, formula_name(state.formula), state.slice_dim, decimal(f.origin[0]),
        decimal(f.origin[1]), decimal(f.origin[2]), decimal(f.origin[3]), axes, decimal(f.scale),
        state.max_iterations, decimal(state.bailout), decimal(state.palette.frequency),
        decimal(state.palette.phase));
}

Result<ViewState> load_state_file(const std::filesystem::path& path, ViewState base) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::unexpected(Error{std::format("{}: cannot open", path.string())});
    std::ostringstream text;
    text << file.rdbuf();
    if (auto applied = apply_json(base, text.str()); !applied)
        return std::unexpected(Error{std::format("{}: {}", path.string(), applied.error().message)});
    return base;
}

Result<void> save_state_file(const std::filesystem::path& path, const ViewState& state) {
    // Write next to the target and rename, so a watching editor never sees a partial file.
    std::filesystem::path temporary = path;
    temporary += ".tmp";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        file << to_json(state);
        if (!file)
            return std::unexpected(Error{std::format("{}: cannot write", temporary.string())});
    }
    std::error_code ec;
    std::filesystem::rename(temporary, path, ec);
    if (ec) return std::unexpected(Error{std::format("{}: {}", path.string(), ec.message())});
    return {};
}

} // namespace mj
