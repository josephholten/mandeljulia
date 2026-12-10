#pragma once

// JSON reading and writing for the field descriptions of core/state_fields.hpp and
// core/settings.hpp: visitors that walk describe(visitor, object). Internal to mj_core (it
// includes yyjson, which only mj_core links).

#include "core/compat.hpp"
#include "core/state.hpp"
#include "core/state_fields.hpp"

#include <yyjson.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mj::json {

// Shortest decimal that round-trips exactly; locale-independent (yyjson, not printf).
inline std::string json_number(double value) {
    if (value == 0.0) value = 0.0; // no "-0"
    yyjson_mut_val number;
    yyjson_mut_set_real(&number, value);
    char buffer[40];
    const char* end = yyjson_mut_write_number(&number, buffer);
    return end ? std::string(buffer, static_cast<size_t>(end - buffer)) : "null";
}

// A JSON string literal: quotes, backslashes and control characters escaped.
inline std::string json_string(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\')
            out += mj::format("\\{}", c);
        else if (static_cast<unsigned char>(c) < 0x20)
            out += mj::format("\\u{:04x}", static_cast<unsigned char>(c));
        else
            out += c;
    }
    return out + "\"";
}

inline std::string join_path(std::string_view prefix, std::string_view name) {
    return prefix.empty() ? std::string(name) : mj::format("{}.{}", prefix, name);
}

// --- reading ---------------------------------------------------------------------------------

class JsonReader {
public:
    // With `unknown`, keys no field reads are listed there instead of being an error.
    JsonReader(yyjson_val* object, std::string path, std::vector<std::string>* unknown = nullptr)
        : object_(object), path_(std::move(path)), unknown_(unknown) {}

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
            store_into(read_coordinate(yyjson_arr_get(value, i), mj::format("{}[{}]", path, i)),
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
            const std::string entry_path = mj::format("{}[{}]", path, i);
            if (yyjson_is_num(entry)) {
                const double x = yyjson_get_num(entry);
                if (!std::isfinite(x)) return fail(entry_path, "non-finite number");
                result[i] = Decimal(x); // a hand-written number: the digits it was written with
            } else if (yyjson_is_str(entry)) {
                auto decimal = Decimal::parse(yyjson_get_str(entry));
                if (!decimal)
                    return fail(entry_path,
                                mj::format("invalid decimal \"{}\"", yyjson_get_str(entry)));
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
            store_into(read_number(yyjson_arr_get(value, i), mj::format("{}[{}]", path, i)),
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
            const std::string column_path = mj::format("{}[{}]", path, col);
            yyjson_val* column = yyjson_arr_get(value, col);
            if (!expect_array(column, column_path)) return;
            for (size_t row = 0; row < 4 && !error; ++row)
                store_into(read_number(yyjson_arr_get(column, row),
                                       mj::format("{}[{}]", column_path, row)),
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
            return fail(path, mj::format("must be in [{}, {}]", min, max));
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
        for (std::string_view candidate : names) expected += mj::format(" \"{}\"", candidate);
        fail(join_path(path_, name), mj::format("expected one of{}", expected));
    }

    void text(std::string_view name, std::string& out) {
        yyjson_val* value = take(name);
        if (!value) return;
        if (!yyjson_is_str(value)) return fail(join_path(path_, name), "expected a string");
        out.assign(yyjson_get_str(value), yyjson_get_len(value));
    }

    void texts(std::string_view name, std::vector<std::string>& out) {
        yyjson_val* value = take(name);
        if (!value) return;
        const std::string path = join_path(path_, name);
        if (!yyjson_is_arr(value)) return fail(path, "expected an array of strings");
        std::vector<std::string> result;
        size_t index, count;
        yyjson_val* entry;
        yyjson_arr_foreach(value, index, count, entry) {
            if (!yyjson_is_str(entry))
                return fail(mj::format("{}[{}]", path, index), "expected a string");
            result.emplace_back(yyjson_get_str(entry), yyjson_get_len(entry));
        }
        out = std::move(result);
    }

    template <class T> void object(std::string_view name, T& out) {
        yyjson_val* value = take(name);
        if (!value) return;
        const std::string path = join_path(path_, name);
        if (!yyjson_is_obj(value)) return fail(path, "expected an object");
        JsonReader nested(value, path, unknown_);
        describe(nested, out);
        nested.reject_unknown_keys();
        if (nested.error) error = nested.error;
    }

    // Every key of the object must have been read by a field (or is listed in `unknown`).
    void reject_unknown_keys() {
        if (error) return;
        size_t index, count;
        yyjson_val *key, *value;
        yyjson_obj_foreach(object_, index, count, key, value) {
            const std::string_view name(yyjson_get_str(key), yyjson_get_len(key));
            if (std::ranges::find(taken_, name) != taken_.end()) continue;
            if (!unknown_) return fail(join_path(path_, name), "unknown key");
            unknown_->push_back(join_path(path_, name));
        }
    }

private:
    yyjson_val* take(std::string_view name) {
        if (error) return nullptr;
        taken_.push_back(name);
        return yyjson_obj_getn(object_, name.data(), name.size());
    }

    void fail(std::string_view path, std::string_view what) {
        if (!error) error = Error{mj::format("{}: {}", path, what)};
    }

    bool expect_array(yyjson_val* value, std::string_view path) {
        if (yyjson_is_arr(value) && yyjson_arr_size(value) == 4) return true;
        fail(path, "expected an array of 4 entries");
        return false;
    }

    Result<double> read_number(yyjson_val* value, std::string_view path) {
        if (!yyjson_is_num(value))
            return mj::unexpected(Error{mj::format("{}: expected a number", path)});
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
            return mj::unexpected(Error{mj::format("{}: invalid decimal \"{}\"", path, text)});
        }
        return mj::unexpected(Error{mj::format("{}: expected a decimal string or a number", path)});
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
                        mj::format("must be in [{:.6g}, {:.6g}]", bounds.min, bounds.max));
        out = *number;
    }

    yyjson_val* object_;
    std::string path_;
    std::vector<std::string_view> taken_;
    std::vector<std::string>* unknown_;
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
            mj::format("[{}, {}, {}, {}]", quoted(v[0]), quoted(v[1]), quoted(v[2]), quoted(v[3]));
    }

    void point(std::string_view name, const Point4& p) {
        key(name);
        out += mj::format("[\"{}\", \"{}\", \"{}\", \"{}\"]", p[0].to_string(), p[1].to_string(),
                          p[2].to_string(), p[3].to_string());
    }

    void color(std::string_view name, const Color& c) {
        key(name);
        out += mj::format("[{}, {}, {}]", json_number(c[0]), json_number(c[1]), json_number(c[2]));
    }

    void columns(std::string_view name, const Mat4& m) {
        key(name);
        out += "[\n";
        for (int col = 0; col < 4; ++col)
            out += mj::format("{}[{}, {}, {}, {}]{}\n", indent(depth_ + 1), json_number(m[col][0]),
                              json_number(m[col][1]), json_number(m[col][2]),
                              json_number(m[col][3]), col < 3 ? "," : "");
        out += indent(depth_) + "]";
    }

    void integer(std::string_view name, int value, int, int) {
        key(name);
        out += mj::format("{}", value);
    }

    void boolean(std::string_view name, bool value) {
        key(name);
        out += value ? "true" : "false";
    }

    template <class E>
    void enumeration(std::string_view name, E value, std::span<const std::string_view> names) {
        key(name);
        out += mj::format("\"{}\"", names[static_cast<size_t>(value)]);
    }

    void text(std::string_view name, const std::string& value) {
        key(name);
        out += json_string(value);
    }

    void texts(std::string_view name, const std::vector<std::string>& values) {
        key(name);
        out += "[";
        for (size_t i = 0; i < values.size(); ++i) out += (i ? ", " : "") + json_string(values[i]);
        out += "]";
    }

    template <class T> void object(std::string_view name, const T& value) {
        key(name);
        out += begin_object(value, depth_ + 1);
    }

    template <class T> static std::string begin_object(const T& value, int depth) {
        JsonWriter nested(depth);
        describe(nested, value);
        return mj::format("{{\n{}\n{}}}", nested.out, indent(depth - 1));
    }

    void key(std::string_view name) {
        if (!out.empty()) out += ",\n";
        out += mj::format("{}\"{}\": ", indent(depth_), name);
    }

private:
    static std::string indent(int depth) {
        return std::string(2 * static_cast<size_t>(depth), ' ');
    }
    static std::string quoted(double value) { return mj::format("\"{}\"", json_number(value)); }

    int depth_;
};

} // namespace mj::json
