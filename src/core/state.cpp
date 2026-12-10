#include "core/state.hpp"

#include "core/state_fields.hpp"

#include <yyjson.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <sstream>
#include <vector>

namespace mj {
namespace {

// Shortest decimal that round-trips exactly; locale-independent (yyjson, not printf).
std::string json_number(double value) {
    if (value == 0.0) value = 0.0; // no "-0"
    yyjson_mut_val number;
    yyjson_mut_set_real(&number, value);
    char buffer[40];
    const char* end = yyjson_mut_write_number(&number, buffer);
    return end ? std::string(buffer, static_cast<size_t>(end - buffer)) : "null";
}

// A JSON string literal: quotes, backslashes and control characters escaped.
std::string json_string(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\')
            out += std::format("\\{}", c);
        else if (static_cast<unsigned char>(c) < 0x20)
            out += std::format("\\u{:04x}", static_cast<unsigned char>(c));
        else
            out += c;
    }
    return out + "\"";
}

std::string join_path(std::string_view prefix, std::string_view name) {
    return prefix.empty() ? std::string(name) : std::format("{}.{}", prefix, name);
}

// --- reading ---------------------------------------------------------------------------------

class JsonReader {
public:
    JsonReader(yyjson_val* object, std::string path) : object_(object), path_(std::move(path)) {}

    std::optional<Error> error;

    void number(std::string_view name, double& out, Bounds bounds) {
        if (yyjson_val* value = take(name))
            store(name, read_number(value, join_path(path_, name)), bounds, out);
    }

    void coordinate(std::string_view name, double& out, Bounds bounds) {
        if (yyjson_val* value = take(name))
            store(name, read_coordinate(value, join_path(path_, name)), bounds, out);
    }

    void coordinates(std::string_view name, Vec4& out) {
        yyjson_val* value = take(name);
        if (!value) return;
        const std::string path = join_path(path_, name);
        if (!expect_array(value, path)) return;
        Vec4 result{};
        for (size_t i = 0; i < 4 && !error; ++i)
            store_into(read_coordinate(yyjson_arr_get(value, i), std::format("{}[{}]", path, i)),
                       result[i]);
        if (!error) out = result;
    }

    void point(std::string_view name, Point4& out) {
        yyjson_val* value = take(name);
        if (!value) return;
        const std::string path = join_path(path_, name);
        if (!expect_array(value, path)) return;
        Point4 result;
        for (size_t i = 0; i < 4 && !error; ++i) {
            yyjson_val* entry = yyjson_arr_get(value, i);
            const std::string entry_path = std::format("{}[{}]", path, i);
            if (yyjson_is_num(entry)) {
                const double x = yyjson_get_num(entry);
                if (!std::isfinite(x)) return fail(entry_path, "non-finite number");
                result[i] = Decimal(x); // a hand-written number: the digits it was written with
            } else if (yyjson_is_str(entry)) {
                auto decimal = Decimal::parse(yyjson_get_str(entry));
                if (!decimal)
                    return fail(entry_path,
                                std::format("invalid decimal \"{}\"", yyjson_get_str(entry)));
                result[i] = *decimal;
            } else {
                return fail(entry_path, "expected a decimal string or a number");
            }
        }
        if (!error) out = result;
    }

    void color(std::string_view name, Color& out) {
        yyjson_val* value = take(name);
        if (!value) return;
        const std::string path = join_path(path_, name);
        if (!yyjson_is_arr(value) || yyjson_arr_size(value) != 3)
            return fail(path, "expected [r, g, b]");
        Color result{};
        for (size_t i = 0; i < 3 && !error; ++i)
            store_into(read_number(yyjson_arr_get(value, i), std::format("{}[{}]", path, i)),
                       result[i]);
        if (!error) out = result;
    }

    void columns(std::string_view name, Mat4& out) {
        yyjson_val* value = take(name);
        if (!value) return;
        const std::string path = join_path(path_, name);
        if (!expect_array(value, path)) return;
        Mat4 result{};
        for (size_t col = 0; col < 4 && !error; ++col) {
            const std::string column_path = std::format("{}[{}]", path, col);
            yyjson_val* column = yyjson_arr_get(value, col);
            if (!expect_array(column, column_path)) return;
            for (size_t row = 0; row < 4 && !error; ++row)
                store_into(read_number(yyjson_arr_get(column, row),
                                       std::format("{}[{}]", column_path, row)),
                           result[col][row]);
        }
        if (!error) out = result;
    }

    void integer(std::string_view name, int& out, int min, int max) {
        yyjson_val* value = take(name);
        if (!value) return;
        const std::string path = join_path(path_, name);
        if (!yyjson_is_int(value)) return fail(path, "expected an integer");
        const int64_t number = yyjson_get_sint(value);
        if (number < min || number > max)
            return fail(path, std::format("must be in [{}, {}]", min, max));
        out = static_cast<int>(number);
    }

    void boolean(std::string_view name, bool& out) {
        yyjson_val* value = take(name);
        if (!value) return;
        if (!yyjson_is_bool(value)) return fail(join_path(path_, name), "expected true or false");
        out = yyjson_get_bool(value);
    }

    template <class E>
    void enumeration(std::string_view name, E& out, std::span<const std::string_view> names) {
        yyjson_val* value = take(name);
        if (!value) return;
        if (yyjson_is_str(value))
            for (size_t i = 0; i < names.size(); ++i)
                if (names[i] == yyjson_get_str(value)) {
                    out = static_cast<E>(i);
                    return;
                }
        std::string expected;
        for (std::string_view candidate : names) expected += std::format(" \"{}\"", candidate);
        fail(join_path(path_, name), std::format("expected one of{}", expected));
    }

    void text(std::string_view name, std::string& out) {
        yyjson_val* value = take(name);
        if (!value) return;
        if (!yyjson_is_str(value)) return fail(join_path(path_, name), "expected a string");
        out.assign(yyjson_get_str(value), yyjson_get_len(value));
    }

    template <class T> void object(std::string_view name, T& out) {
        yyjson_val* value = take(name);
        if (!value) return;
        const std::string path = join_path(path_, name);
        if (!yyjson_is_obj(value)) return fail(path, "expected an object");
        JsonReader nested(value, path);
        describe(nested, out);
        nested.reject_unknown_keys();
        if (nested.error) error = nested.error;
    }

    // Every key of the object must have been read by a field.
    void reject_unknown_keys() {
        if (error) return;
        size_t index, count;
        yyjson_val *key, *value;
        yyjson_obj_foreach(object_, index, count, key, value) {
            const std::string_view name(yyjson_get_str(key), yyjson_get_len(key));
            if (std::ranges::find(taken_, name) == taken_.end())
                return fail(join_path(path_, name), "unknown key");
        }
    }

private:
    yyjson_val* take(std::string_view name) {
        if (error) return nullptr;
        taken_.push_back(name);
        return yyjson_obj_getn(object_, name.data(), name.size());
    }

    void fail(std::string_view path, std::string_view what) {
        if (!error) error = Error{std::format("{}: {}", path, what)};
    }

    bool expect_array(yyjson_val* value, std::string_view path) {
        if (yyjson_is_arr(value) && yyjson_arr_size(value) == 4) return true;
        fail(path, "expected an array of 4 entries");
        return false;
    }

    Result<double> read_number(yyjson_val* value, std::string_view path) {
        if (!yyjson_is_num(value))
            return std::unexpected(Error{std::format("{}: expected a number", path)});
        return yyjson_get_num(value);
    }

    // Decimal strings, or plain numbers for hand-written files.
    Result<double> read_coordinate(yyjson_val* value, std::string_view path) {
        if (yyjson_is_num(value)) return yyjson_get_num(value);
        if (yyjson_is_str(value)) {
            const char* text = yyjson_get_str(value);
            yyjson_val number;
            const char* end = yyjson_read_number(text, &number, 0, nullptr, nullptr);
            if (end == text + yyjson_get_len(value) && yyjson_is_num(&number))
                return yyjson_get_num(&number);
            return std::unexpected(Error{std::format("{}: invalid decimal \"{}\"", path, text)});
        }
        return std::unexpected(
            Error{std::format("{}: expected a decimal string or a number", path)});
    }

    void store_into(Result<double> number, double& out) {
        if (!number)
            error = number.error();
        else if (!std::isfinite(*number))
            error = Error{"non-finite number"};
        else
            out = *number;
    }

    void store(std::string_view name, Result<double> number, Bounds bounds, double& out) {
        if (!number) {
            error = number.error();
            return;
        }
        if (!std::isfinite(*number) || *number < bounds.min || *number > bounds.max)
            return fail(join_path(path_, name),
                        std::format("must be in [{:.6g}, {:.6g}]", bounds.min, bounds.max));
        out = *number;
    }

    yyjson_val* object_;
    std::string path_;
    std::vector<std::string_view> taken_;
};

// --- writing ---------------------------------------------------------------------------------

class JsonWriter {
public:
    explicit JsonWriter(int depth) : depth_(depth) {}

    std::string out;

    void number(std::string_view name, double value, Bounds) {
        key(name);
        out += json_number(value);
    }
    void coordinate(std::string_view name, double value, Bounds) {
        key(name);
        out += quoted(value);
    }

    void coordinates(std::string_view name, const Vec4& v) {
        key(name);
        out +=
            std::format("[{}, {}, {}, {}]", quoted(v[0]), quoted(v[1]), quoted(v[2]), quoted(v[3]));
    }

    void point(std::string_view name, const Point4& p) {
        key(name);
        out += std::format("[\"{}\", \"{}\", \"{}\", \"{}\"]", p[0].to_string(), p[1].to_string(),
                           p[2].to_string(), p[3].to_string());
    }

    void color(std::string_view name, const Color& c) {
        key(name);
        out += std::format("[{}, {}, {}]", json_number(c[0]), json_number(c[1]), json_number(c[2]));
    }

    void columns(std::string_view name, const Mat4& m) {
        key(name);
        out += "[\n";
        for (int col = 0; col < 4; ++col)
            out += std::format("{}[{}, {}, {}, {}]{}\n", indent(depth_ + 1), json_number(m[col][0]),
                               json_number(m[col][1]), json_number(m[col][2]),
                               json_number(m[col][3]), col < 3 ? "," : "");
        out += indent(depth_) + "]";
    }

    void integer(std::string_view name, int value, int, int) {
        key(name);
        out += std::format("{}", value);
    }

    void boolean(std::string_view name, bool value) {
        key(name);
        out += value ? "true" : "false";
    }

    template <class E>
    void enumeration(std::string_view name, E value, std::span<const std::string_view> names) {
        key(name);
        out += std::format("\"{}\"", names[static_cast<size_t>(value)]);
    }

    void text(std::string_view name, const std::string& value) {
        key(name);
        out += json_string(value);
    }

    template <class T> void object(std::string_view name, const T& value) {
        key(name);
        out += begin_object(value, depth_ + 1);
    }

    template <class T> static std::string begin_object(const T& value, int depth) {
        JsonWriter nested(depth);
        describe(nested, value);
        return std::format("{{\n{}\n{}}}", nested.out, indent(depth - 1));
    }

    void key(std::string_view name) {
        if (!out.empty()) out += ",\n";
        out += std::format("{}\"{}\": ", indent(depth_), name);
    }

private:
    static std::string indent(int depth) {
        return std::string(2 * static_cast<size_t>(depth), ' ');
    }
    static std::string quoted(double value) { return std::format("\"{}\"", json_number(value)); }

    int depth_;
};

// --- listing for display ---------------------------------------------------------------------

class FieldLister {
public:
    explicit FieldLister(std::string path) : path_(std::move(path)) {}

    std::vector<FieldText> fields;

    void number(std::string_view name, double value, Bounds) {
        add(name, std::format("{:.6g}", value));
    }
    void coordinate(std::string_view name, double value, Bounds) {
        add(name, std::format("{:.10g}", value));
    }
    void coordinates(std::string_view name, const Vec4& v) { add(name, vec4(v, "{:.10g}")); }
    void point(std::string_view name, const Point4& p) { add(name, vec4(to_vec4(p), "{:.10g}")); }

    void color(std::string_view name, const Color& c) {
        add(name, std::format("({:.3g}, {:.3g}, {:.3g})", c[0], c[1], c[2]));
    }

    void columns(std::string_view name, const Mat4& m) {
        for (size_t col = 0; col < 4; ++col)
            add(std::format("{}[{}]", name, col), vec4(m[col], "{:.4f}"));
    }

    void integer(std::string_view name, int value, int, int) {
        add(name, std::format("{}", value));
    }

    void boolean(std::string_view name, bool value) { add(name, value ? "true" : "false"); }

    template <class E>
    void enumeration(std::string_view name, E value, std::span<const std::string_view> names) {
        add(name, std::string(names[static_cast<size_t>(value)]));
    }

    void text(std::string_view name, const std::string& value) { add(name, json_string(value)); }

    template <class T> void object(std::string_view name, const T& value) {
        FieldLister nested(join_path(path_, name));
        describe(nested, value);
        fields.insert(fields.end(), nested.fields.begin(), nested.fields.end());
    }

private:
    void add(std::string_view name, std::string value) {
        fields.push_back({join_path(path_, name), std::move(value)});
    }

    static std::string vec4(const Vec4& v, std::string_view format) {
        std::string result = "(";
        for (size_t i = 0; i < 4; ++i)
            result += std::vformat(format, std::make_format_args(v[i])) + (i < 3 ? ", " : ")");
        return result;
    }

    std::string path_;
};

// --- one field as JSON -----------------------------------------------------------------------

// Writes the field at `target` with JsonWriter, without its key.
class FieldFinder {
public:
    FieldFinder(std::string_view target, std::string path)
        : target_(target), path_(std::move(path)) {}

    std::optional<std::string> found;

    void number(std::string_view n, double v, Bounds b) { write(n, &JsonWriter::number, v, b); }
    void coordinate(std::string_view n, double v, Bounds b) {
        write(n, &JsonWriter::coordinate, v, b);
    }
    template <class... A> void coordinates(std::string_view n, const A&... a) {
        write(n, &JsonWriter::coordinates, a...);
    }
    template <class... A> void point(std::string_view n, const A&... a) {
        write(n, &JsonWriter::point, a...);
    }
    template <class... A> void columns(std::string_view n, const A&... a) {
        write(n, &JsonWriter::columns, a...);
    }
    template <class... A> void color(std::string_view n, const A&... a) {
        write(n, &JsonWriter::color, a...);
    }
    template <class... A> void integer(std::string_view n, const A&... a) {
        write(n, &JsonWriter::integer, a...);
    }
    template <class... A> void boolean(std::string_view n, const A&... a) {
        write(n, &JsonWriter::boolean, a...);
    }
    template <class... A> void text(std::string_view n, const A&... a) {
        write(n, &JsonWriter::text, a...);
    }

    template <class E>
    void enumeration(std::string_view name, E value, std::span<const std::string_view> names) {
        if (!matches(name)) return;
        JsonWriter writer(0);
        writer.enumeration(name, value, names);
        take(name, writer);
    }

    template <class T> void object(std::string_view name, const T& value) {
        if (found) return;
        const std::string path = join_path(path_, name);
        if (path == target_) {
            JsonWriter writer(0);
            writer.object(name, value);
            return take(name, writer);
        }
        if (!target_.starts_with(path + ".")) return;
        FieldFinder nested(target_, path);
        describe(nested, value);
        found = std::move(nested.found);
    }

private:
    bool matches(std::string_view name) const {
        return !found && join_path(path_, name) == target_;
    }

    template <class F, class... A> void write(std::string_view name, F method, const A&... a) {
        if (!matches(name)) return;
        JsonWriter writer(0);
        (writer.*method)(name, a...);
        take(name, writer);
    }

    void take(std::string_view name, const JsonWriter& writer) {
        found = writer.out.substr(name.size() + 4); // "name": value
    }

    std::string_view target_;
    std::string path_;
};

} // namespace

long origin_places(double scale) {
    return std::max(0L, static_cast<long>(std::ceil(-std::log10(scale)))) + 20;
}

void Frame::move(const Vec4& offset) {
    origin = add(origin, offset, origin_places(scale));
}

void Frame::zoom(double factor, double u, double v) {
    const double shift = scale * (1.0 - factor);
    scale *= factor;
    move((shift * u) * axes[0] + (shift * v) * axes[1]);
}

void place_section(ViewState& state) {
    Divider& d = state.divider;
    if (!d.follow_camera) return;
    const Frame& frame = state.frame;
    const double eye_distance =
        frame.scale / std::tan(0.5 * state.raymarch.fov * std::numbers::pi / 180.0);
    d.point = to_vec4(frame.origin) + ((d.depth - 1.0) * eye_distance) * frame.axes[2];
    d.normal = frame.axes[2];
    d.keep_positive = true;
}

std::string_view formula_name(Formula formula) {
    return k_formula_names[static_cast<size_t>(formula)];
}

Result<void> apply_json(ViewState& state, std::string_view json) {
    yyjson_read_err read_error{};
    std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
        yyjson_read_opts(const_cast<char*>(json.data()), json.size(), 0, nullptr, &read_error),
        yyjson_doc_free);
    if (!doc)
        return std::unexpected(
            Error{std::format("JSON error at byte {}: {}", read_error.pos, read_error.msg)});
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    if (!yyjson_is_obj(root)) return std::unexpected(Error{"expected a JSON object"});

    ViewState next = state;
    JsonReader reader(root, "");
    int schema = k_state_schema;
    reader.integer("schema", schema, 1, k_state_schema);
    describe(reader, next);
    reader.reject_unknown_keys();
    if (reader.error) return std::unexpected(*reader.error);

    const Vec4& domain = next.function.domain;
    if (!(domain[0] < domain[1] && domain[2] < domain[3]))
        return std::unexpected(
            Error{"function.domain: expected [re_min, re_max, im_min, im_max], min < max"});

    // Hand-written axes (e.g. 0.7071) are accepted if nearly orthonormal and then cleaned up;
    // axes that are orthonormal up to rounding are kept bit for bit.
    const double error = orthonormality_error(next.frame.axes);
    if (error > 1e-3)
        return std::unexpected(
            Error{std::format("frame.axes: columns are not orthonormal (error {:.3g})", error)});
    if (error > 1e-12) next.frame.axes = orthonormalize(next.frame.axes);

    state = next;
    return {};
}

Result<void> apply_setting(ViewState& state, std::string_view setting) {
    const auto equals = setting.find('=');
    if (equals == std::string_view::npos || equals == 0)
        return std::unexpected(Error{std::format("\"{}\": expected key=value", setting)});
    const std::string_view key = setting.substr(0, equals), value = setting.substr(equals + 1);
    auto nested = [&](std::string_view json_value) {
        std::string json(json_value), path(key);
        for (size_t end = path.size();;) {
            const size_t dot = path.rfind('.', end - 1);
            const size_t begin = dot == std::string::npos ? 0 : dot + 1;
            json = std::format("{{\"{}\": {}}}", path.substr(begin, end - begin), json);
            if (dot == std::string::npos) break;
            end = dot;
        }
        return json;
    };
    if (auto applied = apply_json(state, nested(value)); applied) return applied;
    // Not valid as JSON (or the wrong type): try it as a string, e.g. march=distance.
    auto as_string = apply_json(state, nested(std::format("\"{}\"", value)));
    if (as_string) return as_string;
    return std::unexpected(Error{std::format("--set {}: {}", setting, as_string.error().message)});
}

std::string to_json(const ViewState& state) {
    JsonWriter writer(1);
    writer.integer("schema", k_state_schema, 1, k_state_schema);
    describe(writer, state);
    return std::format("{{\n{}\n}}\n", writer.out);
}

std::vector<FieldText> list_fields(const ViewState& state) {
    FieldLister lister("");
    describe(lister, state);
    return std::move(lister.fields);
}

std::optional<std::string> field_json(const ViewState& state, std::string_view path) {
    FieldFinder finder(path, "");
    describe(finder, state);
    return std::move(finder.found);
}

Result<ViewState> load_state_file(const std::filesystem::path& path, ViewState base) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::unexpected(Error{std::format("{}: cannot open", path.string())});
    std::ostringstream text;
    text << file.rdbuf();
    if (auto applied = apply_json(base, text.str()); !applied)
        return std::unexpected(
            Error{std::format("{}: {}", path.string(), applied.error().message)});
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
