#include "core/path.hpp"

#include "core/state_fields.hpp"

#include <yyjson.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <memory>
#include <numbers>
#include <optional>
#include <sstream>

namespace mj {
namespace {

// --- generic interpolation over the field descriptions -----------------------------------

// Collects the address of every field of a state, in description order.
struct FieldAddresses {
    std::vector<const void*> fields;

    void number(std::string_view, const double& x, Bounds) { fields.push_back(&x); }
    void coordinate(std::string_view, const double& x, Bounds) { fields.push_back(&x); }
    void coordinates(std::string_view, const Vec4& v) { fields.push_back(&v); }
    void point(std::string_view, const Point4& p) { fields.push_back(&p); }
    void columns(std::string_view, const Mat4& m) { fields.push_back(&m); }
    void color(std::string_view, const Color& c) { fields.push_back(&c); }
    void integer(std::string_view, const int& x, int, int) { fields.push_back(&x); }
    void boolean(std::string_view, const bool& x) { fields.push_back(&x); }
    template <class E> void enumeration(std::string_view, const E& x, auto&&) {
        fields.push_back(&x);
    }
    void text(std::string_view, const std::string& x) { fields.push_back(&x); }
    template <class T> void object(std::string_view, const T& x) { describe(*this, x); }
};

// Walks the output state in the same order, mixing the fields of a and b.
struct Mix {
    const FieldAddresses& a;
    const FieldAddresses& b;
    double s;
    size_t index = 0;

    template <class T> std::pair<const T&, const T&> next() {
        const size_t i = index++;
        return {*static_cast<const T*>(a.fields[i]), *static_cast<const T*>(b.fields[i])};
    }
    void number(std::string_view, double& out, Bounds) {
        const auto [x, y] = next<double>();
        out = std::lerp(x, y, s);
    }
    void coordinate(std::string_view name, double& out, Bounds bounds) {
        number(name, out, bounds);
    }
    void coordinates(std::string_view, Vec4& out) {
        const auto [x, y] = next<Vec4>();
        for (int k = 0; k < 4; ++k) out[k] = std::lerp(x[k], y[k], s);
    }
    void point(std::string_view, Point4& out) {
        const auto [x, y] = next<Point4>();
        out = s < 1.0 ? x : y; // the origin is handled separately
    }
    void color(std::string_view, Color& out) {
        const auto [x, y] = next<Color>();
        for (int k = 0; k < 3; ++k) out[k] = std::lerp(x[k], y[k], s);
    }
    void columns(std::string_view, Mat4& out) {
        const auto [x, y] = next<Mat4>();
        out = s < 1.0 ? x : y; // axes are handled separately
    }
    void integer(std::string_view, int& out, int, int) {
        const auto [x, y] = next<int>();
        out = static_cast<int>(std::lround(std::lerp(double(x), double(y), s)));
    }
    void boolean(std::string_view, bool& out) {
        const auto [x, y] = next<bool>();
        out = s < 1.0 ? x : y;
    }
    template <class E> void enumeration(std::string_view, E& out, auto&&) {
        const auto [x, y] = next<E>();
        out = s < 1.0 ? x : y;
    }
    void text(std::string_view, std::string& out) {
        const auto [x, y] = next<std::string>();
        out = s < 1.0 ? x : y;
    }
    template <class T> void object(std::string_view, T& x) { describe(*this, x); }
};

double ease(Ease e, double s) {
    switch (e) {
    case Ease::in:
        return s * s;
    case Ease::out:
        return 1.0 - (1.0 - s) * (1.0 - s);
    case Ease::in_out:
        return 0.5 - 0.5 * std::cos(std::numbers::pi * s);
    case Ease::linear:
        break;
    }
    return s;
}

// --- parsing -------------------------------------------------------------------------------

std::unexpected<Error> fail(std::string message) {
    return std::unexpected(Error{std::move(message)});
}

Result<double> number_of(yyjson_val* value, std::string_view what) {
    if (!yyjson_is_num(value)) return fail(std::format("{}: expected a number", what));
    return yyjson_get_num(value);
}

Result<Keyframe> parse_key(yyjson_val* key, const Keyframe& previous, size_t index) {
    const std::string where = std::format("keys[{}]", index);
    if (!yyjson_is_obj(key)) return fail(where + ": expected an object");
    Keyframe k;
    k.state = previous.state;

    size_t i, count;
    yyjson_val *name, *value;
    bool has_time = false;
    std::vector<PlaneRotation> rotations;
    std::optional<Vec4> move;
    double zoom = 1.0;
    yyjson_obj_foreach(key, i, count, name, value) {
        const std::string_view field = yyjson_get_str(name);
        const std::string what = std::format("{}.{}", where, field);
        if (field == "t") {
            auto t = number_of(value, what);
            if (!t) return std::unexpected(t.error());
            k.time = *t;
            has_time = true;
        } else if (field == "state") {
            if (!yyjson_is_obj(value)) return fail(what + ": expected an object");
            size_t length = 0;
            std::unique_ptr<char, decltype(&std::free)> text(yyjson_val_write(value, 0, &length),
                                                             std::free);
            if (!text) return fail(what + ": cannot re-serialise");
            if (auto applied = apply_json(k.state, std::string_view(text.get(), length)); !applied)
                return fail(std::format("{}: {}", what, applied.error().message));
        } else if (field == "rotate") {
            if (!yyjson_is_arr(value)) return fail(what + ": expected [[i, j, degrees], ...]");
            size_t r, n;
            yyjson_val* item;
            yyjson_arr_foreach(value, r, n, item) {
                if (!yyjson_is_arr(item) || yyjson_arr_size(item) != 3 ||
                    !yyjson_is_int(yyjson_arr_get(item, 0)) ||
                    !yyjson_is_int(yyjson_arr_get(item, 1)) ||
                    !yyjson_is_num(yyjson_arr_get(item, 2)))
                    return fail(what + ": expected [i, j, degrees] with axes 0-3");
                const int a = static_cast<int>(yyjson_get_int(yyjson_arr_get(item, 0)));
                const int b = static_cast<int>(yyjson_get_int(yyjson_arr_get(item, 1)));
                if (a < 0 || a > 3 || b < 0 || b > 3 || a == b)
                    return fail(what + ": axes must be two different numbers 0-3");
                rotations.push_back(
                    {a, b, yyjson_get_num(yyjson_arr_get(item, 2)) * std::numbers::pi / 180.0});
            }
        } else if (field == "move") {
            if (!yyjson_is_arr(value) || yyjson_arr_size(value) != 4)
                return fail(what + ": expected four numbers");
            Vec4 v{};
            for (size_t c = 0; c < 4; ++c) {
                auto x = number_of(yyjson_arr_get(value, c), what);
                if (!x) return std::unexpected(x.error());
                v[c] = *x;
            }
            move = v;
        } else if (field == "zoom") {
            auto z = number_of(value, what);
            if (!z) return std::unexpected(z.error());
            if (!(*z > 0.0)) return fail(what + ": must be positive");
            zoom = *z;
        } else if (field == "ease") {
            const char* text = yyjson_get_str(value);
            const std::string_view e = text ? text : "";
            if (e == "linear")
                k.ease = Ease::linear;
            else if (e == "in")
                k.ease = Ease::in;
            else if (e == "out")
                k.ease = Ease::out;
            else if (e == "in_out")
                k.ease = Ease::in_out;
            else
                return fail(what + ": expected linear, in, out or in_out");
        } else {
            return fail(what + ": unknown key");
        }
    }
    if (!has_time) return fail(where + ": missing \"t\"");

    Frame& f = k.state.frame;
    k.axes_before_rotations = f.axes;
    k.rotations = std::move(rotations);
    for (const PlaneRotation& r : k.rotations) f.axes = rotate_local(f.axes, r.i, r.j, r.radians);
    if (move) {
        Vec4 offset{};
        for (int c = 0; c < 4; ++c) offset = offset + (*move)[c] * f.axes[c];
        f.move(offset);
    }
    f.scale /= zoom;
    return k;
}

} // namespace

int Path::frame_count() const {
    return static_cast<int>(std::floor((end() - start()) * fps + 1e-9)) + 1;
}

Result<Path> parse_path(std::string_view json, const std::filesystem::path& directory) {
    yyjson_read_err read_error{};
    std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
        yyjson_read_opts(const_cast<char*>(json.data()), json.size(), 0, nullptr, &read_error),
        yyjson_doc_free);
    if (!doc) return fail(std::format("JSON error at byte {}: {}", read_error.pos, read_error.msg));
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    if (!yyjson_is_obj(root)) return fail("expected a JSON object");

    Path path;
    Keyframe start; // the state before the first key
    yyjson_val* keys = nullptr;
    size_t i, count;
    yyjson_val *name, *value;
    yyjson_obj_foreach(root, i, count, name, value) {
        const std::string_view field = yyjson_get_str(name);
        if (field == "schema") {
            if (!yyjson_is_int(value) || yyjson_get_int(value) != 1)
                return fail("schema: expected 1");
        } else if (field == "fps") {
            auto fps = number_of(value, "fps");
            if (!fps) return std::unexpected(fps.error());
            if (!(*fps > 0.0 && *fps <= 1000.0)) return fail("fps: expected 0 < fps <= 1000");
            path.fps = *fps;
        } else if (field == "base") {
            if (!yyjson_is_str(value)) return fail("base: expected a file name");
            auto base = load_state_file(directory / yyjson_get_str(value));
            if (!base) return fail(std::format("base: {}", base.error().message));
            start.state = *base;
        } else if (field == "keys") {
            keys = value;
        } else {
            return fail(std::format("{}: unknown key", field));
        }
    }
    if (!keys || !yyjson_is_arr(keys) || yyjson_arr_size(keys) == 0)
        return fail("keys: expected a non-empty array");

    const Keyframe* previous = &start;
    size_t index;
    yyjson_val* key;
    yyjson_arr_foreach(keys, index, count, key) {
        auto parsed = parse_key(key, *previous, index);
        if (!parsed) return std::unexpected(parsed.error());
        if (!path.keys.empty() && !(parsed->time > path.keys.back().time))
            return fail(std::format("keys[{}].t: times must increase", index));
        path.keys.push_back(std::move(*parsed));
        previous = &path.keys.back();
    }
    // The first key is a starting point: nothing to interpolate towards it.
    path.keys.front().rotations.clear();
    path.keys.front().axes_before_rotations = path.keys.front().state.frame.axes;
    return path;
}

Result<Path> load_path_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return fail(std::format("{}: cannot open", file.string()));
    std::ostringstream text;
    text << in.rdbuf();
    auto path = parse_path(text.str(), file.parent_path());
    if (!path) return fail(std::format("{}: {}", file.string(), path.error().message));
    return path;
}

Result<double> append_keyframe(const std::filesystem::path& file, const ViewState& state,
                               double seconds) {
    std::string text = R"({"schema": 1, "fps": 30, "keys": []})";
    if (std::filesystem::exists(file)) {
        std::ifstream in(file, std::ios::binary);
        std::ostringstream content;
        content << in.rdbuf();
        text = content.str();
        // Never append to a file that does not load: the user would lose the error.
        if (auto existing = parse_path(text, file.parent_path()); !existing)
            return fail(std::format("{}: {}", file.string(), existing.error().message));
    }
    using MutableDoc = std::unique_ptr<yyjson_mut_doc, decltype(&yyjson_mut_doc_free)>;
    using Doc = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;
    Doc read(yyjson_read(text.data(), text.size(), 0), yyjson_doc_free);
    const std::string state_text = to_json(state);
    Doc state_doc(yyjson_read(state_text.data(), state_text.size(), 0), yyjson_doc_free);
    if (!read || !state_doc) return fail(file.string() + ": cannot parse");
    MutableDoc doc(yyjson_doc_mut_copy(read.get(), nullptr), yyjson_mut_doc_free);
    yyjson_mut_val* keys = yyjson_mut_obj_get(yyjson_mut_doc_get_root(doc.get()), "keys");
    if (!keys) {
        keys = yyjson_mut_arr(doc.get());
        yyjson_mut_obj_add_val(doc.get(), yyjson_mut_doc_get_root(doc.get()), "keys", keys);
    }

    double time = 0.0;
    yyjson_mut_val* key = yyjson_mut_obj(doc.get());
    if (const size_t count = yyjson_mut_arr_size(keys); count > 0) {
        time = yyjson_mut_get_num(yyjson_mut_obj_get(yyjson_mut_arr_get(keys, count - 1), "t")) +
               seconds;
        yyjson_mut_obj_add_real(doc.get(), key, "t", time);
        yyjson_mut_obj_add_str(doc.get(), key, "ease", "in_out");
    } else {
        yyjson_mut_obj_add_real(doc.get(), key, "t", time);
    }
    yyjson_mut_val* key_state =
        yyjson_val_mut_copy(doc.get(), yyjson_doc_get_root(state_doc.get()));
    yyjson_mut_obj_remove_key(key_state, "schema");
    yyjson_mut_obj_add_val(doc.get(), key, "state", key_state);
    yyjson_mut_arr_append(keys, key);

    size_t length = 0;
    std::unique_ptr<char, decltype(&std::free)> out(
        yyjson_mut_write(doc.get(), YYJSON_WRITE_PRETTY_TWO_SPACES, &length), std::free);
    if (!out) return fail(file.string() + ": cannot write");
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        stream.write(out.get(), static_cast<std::streamsize>(length)) << '\n';
        if (!stream) return fail(std::format("{}: cannot write", temporary.string()));
    }
    std::error_code ec;
    std::filesystem::rename(temporary, file, ec);
    if (ec) return fail(std::format("{}: {}", file.string(), ec.message()));
    return time;
}

ViewState interpolate(const ViewState& a, const ViewState& b, const Mat4& b_axes_before_rotations,
                      const std::vector<PlaneRotation>& rotations, double s) {
    if (s >= 1.0) return b;
    FieldAddresses fa, fb;
    describe(fa, a);
    describe(fb, b);
    ViewState out = a;
    Mix mix{fa, fb, s};
    describe(mix, out);

    const Frame &fa_frame = a.frame, &fb_frame = b.frame;
    Frame& f = out.frame;
    // Geometric zoom; the origin follows the scale, so that a zoom whose end view keeps a point
    // fixed on screen keeps it fixed all the way (exactly, for a pure zoom about that point).
    // In decimal: at deep zooms the origins differ in far more digits than a double holds. The
    // weight is measured from the end with the smaller scale, where it is small and has full
    // relative precision, so the error stays a fraction of the current scale. The result keeps
    // the digits the current scale needs, and at least those of both ends (exact at s = 0).
    const double sa = fa_frame.scale, sb = fb_frame.scale;
    f.scale = sa * std::pow(sb / sa, s);
    const bool zooming = std::abs(std::log(sb / sa)) > 1e-9;
    const long places = std::max(
        {origin_places(f.scale), fa_frame.origin[0].places(), fa_frame.origin[1].places(),
         fa_frame.origin[2].places(), fa_frame.origin[3].places(), fb_frame.origin[0].places(),
         fb_frame.origin[1].places(), fb_frame.origin[2].places(), fb_frame.origin[3].places()});
    const Point4 b_minus_a = add_scaled(fb_frame.origin, Decimal(-1.0), fa_frame.origin, 100000);
    if (!zooming)
        f.origin = add_scaled(fa_frame.origin, Decimal(s), b_minus_a, places);
    else if (sb < sa) // origin = b + (1 - w) (a - b)
        f.origin =
            add_scaled(fb_frame.origin, Decimal((sb - f.scale) / (sa - sb)), b_minus_a, places);
    else
        f.origin =
            add_scaled(fa_frame.origin, Decimal((f.scale - sa) / (sb - sa)), b_minus_a, places);
    f.axes = interpolate_rotation(fa_frame.axes, b_axes_before_rotations, s);
    for (const PlaneRotation& r : rotations) f.axes = rotate_local(f.axes, r.i, r.j, s * r.radians);
    return out;
}

ViewState state_at(const Path& path, double time) {
    const auto& keys = path.keys;
    if (time <= keys.front().time) return keys.front().state;
    if (time >= keys.back().time) return keys.back().state;
    const auto next = std::ranges::upper_bound(keys, time, {}, &Keyframe::time);
    const Keyframe& b = *next;
    const Keyframe& a = *(next - 1);
    const double s = ease(b.ease, (time - a.time) / (b.time - a.time));
    return interpolate(a.state, b.state, b.axes_before_rotations, b.rotations, s);
}

} // namespace mj
