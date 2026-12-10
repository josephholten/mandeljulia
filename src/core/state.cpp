#include "core/state.hpp"

#include "core/compat.hpp"
#include "core/json_fields.hpp"
#include "core/state_fields.hpp"

#include <yyjson.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <sstream>
#include <vector>

namespace mj {
namespace {

using json::join_path;
using json::json_string;
using json::JsonReader;
using json::JsonWriter;

// --- listing for display ---------------------------------------------------------------------

class FieldLister {
public:
    explicit FieldLister(std::string path) : path_(std::move(path)) {}

    std::vector<FieldText> fields;

    void number(std::string_view name, double value, Bounds) {
        add(name, mj::format("{:.6g}", value));
    }
    void coordinate(std::string_view name, double value, Bounds) {
        add(name, mj::format("{:.10g}", value));
    }
    void coordinates(std::string_view name, const Vec4& v) { add(name, vec4(v, "{:.10g}")); }
    void point(std::string_view name, const Point4& p) { add(name, vec4(to_vec4(p), "{:.10g}")); }

    void color(std::string_view name, const Color& c) {
        add(name, mj::format("({:.3g}, {:.3g}, {:.3g})", c[0], c[1], c[2]));
    }

    void columns(std::string_view name, const Mat4& m) {
        for (size_t col = 0; col < 4; ++col)
            add(mj::format("{}[{}]", name, col), vec4(m[col], "{:.4f}"));
    }

    void integer(std::string_view name, int value, int, int) { add(name, mj::format("{}", value)); }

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
            result += mj::vformat(format, mj::make_format_args(v[i])) + (i < 3 ? ", " : ")");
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
        return mj::unexpected(
            Error{mj::format("JSON error at byte {}: {}", read_error.pos, read_error.msg)});
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    if (!yyjson_is_obj(root)) return mj::unexpected(Error{"expected a JSON object"});

    ViewState next = state;
    JsonReader reader(root, "");
    int schema = k_state_schema;
    reader.integer("schema", schema, 1, k_state_schema);
    describe(reader, next);
    reader.reject_unknown_keys();
    if (reader.error) return mj::unexpected(*reader.error);

    const Vec4& domain = next.function.domain;
    if (!(domain[0] < domain[1] && domain[2] < domain[3]))
        return mj::unexpected(
            Error{"function.domain: expected [re_min, re_max, im_min, im_max], min < max"});

    // Hand-written axes (e.g. 0.7071) are accepted if nearly orthonormal and then cleaned up;
    // axes that are orthonormal up to rounding are kept bit for bit.
    const double error = orthonormality_error(next.frame.axes);
    if (error > 1e-3)
        return mj::unexpected(
            Error{mj::format("frame.axes: columns are not orthonormal (error {:.3g})", error)});
    if (error > 1e-12) next.frame.axes = orthonormalize(next.frame.axes);

    state = next;
    return {};
}

Result<void> apply_setting(ViewState& state, std::string_view setting) {
    const auto equals = setting.find('=');
    if (equals == std::string_view::npos || equals == 0)
        return mj::unexpected(Error{mj::format("\"{}\": expected key=value", setting)});
    const std::string_view key = setting.substr(0, equals), value = setting.substr(equals + 1);
    auto nested = [&](std::string_view json_value) {
        std::string json(json_value), path(key);
        for (size_t end = path.size();;) {
            const size_t dot = path.rfind('.', end - 1);
            const size_t begin = dot == std::string::npos ? 0 : dot + 1;
            json = mj::format("{{\"{}\": {}}}", path.substr(begin, end - begin), json);
            if (dot == std::string::npos) break;
            end = dot;
        }
        return json;
    };
    if (auto applied = apply_json(state, nested(value)); applied) return applied;
    // Not valid as JSON (or the wrong type): try it as a string, e.g. march=distance.
    auto as_string = apply_json(state, nested(mj::format("\"{}\"", value)));
    if (as_string) return as_string;
    return mj::unexpected(Error{mj::format("--set {}: {}", setting, as_string.error().message)});
}

std::string to_json(const ViewState& state) {
    JsonWriter writer(1);
    writer.integer("schema", k_state_schema, 1, k_state_schema);
    describe(writer, state);
    return mj::format("{{\n{}\n}}\n", writer.out);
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
    if (!file) return mj::unexpected(Error{mj::format("{}: cannot open", path.string())});
    std::ostringstream text;
    text << file.rdbuf();
    if (auto applied = apply_json(base, text.str()); !applied)
        return mj::unexpected(Error{mj::format("{}: {}", path.string(), applied.error().message)});
    return base;
}

Result<void> save_state_file(const std::filesystem::path& path, const ViewState& state) {
    // Write next to the target and rename, so a watching editor never sees a partial file.
    std::filesystem::path temporary = path;
    temporary += ".tmp";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        file << to_json(state);
        if (!file) return mj::unexpected(Error{mj::format("{}: cannot write", temporary.string())});
    }
    std::error_code ec;
    std::filesystem::rename(temporary, path, ec);
    if (ec) return mj::unexpected(Error{mj::format("{}: {}", path.string(), ec.message())});
    return {};
}

} // namespace mj
