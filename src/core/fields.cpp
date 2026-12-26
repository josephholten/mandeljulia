#include "core/fields.hpp"

#include "core/compat.hpp"
#include "core/json_fields.hpp"
#include "core/state_fields.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace mj {
namespace {

// Finds the field at `target` by walking the description, as state.cpp's FieldFinder.
class NumberFinder {
public:
    NumberFinder(std::string_view target, std::string path)
        : target_(target), path_(std::move(path)) {}

    std::optional<NumberField> found;

    void number(std::string_view name, double value, Bounds b) {
        take(name, {NumberField::Kind::real, value, b.min, b.max});
    }
    void coordinate(std::string_view name, double value, Bounds b) { number(name, value, b); }
    void integer(std::string_view name, int value, int min, int max) {
        take(name, {NumberField::Kind::integer, static_cast<double>(value),
                    static_cast<double>(min), static_cast<double>(max)});
    }
    void boolean(std::string_view name, bool value) {
        take(name, {NumberField::Kind::boolean, value ? 1.0 : 0.0, 0.0, 1.0});
    }
    template <class E>
    void enumeration(std::string_view name, E value, std::span<const std::string_view> names) {
        take(name, {NumberField::Kind::choice, static_cast<double>(value), 0.0,
                    static_cast<double>(names.size()) - 1.0, names});
    }
    template <class... A> void coordinates(std::string_view, const A&...) {}
    template <class... A> void point(std::string_view, const A&...) {}
    template <class... A> void columns(std::string_view, const A&...) {}
    template <class... A> void color(std::string_view, const A&...) {}
    template <class... A> void text(std::string_view, const A&...) {}

    template <class T> void object(std::string_view name, const T& value) {
        std::string path = json::join_path(path_, name);
        if (found || !target_.starts_with(path + ".")) return;
        NumberFinder nested(target_, std::move(path));
        describe(nested, value);
        found = nested.found;
    }

private:
    void take(std::string_view name, const NumberField& field) {
        if (!found && json::join_path(path_, name) == target_) found = field;
    }

    std::string_view target_;
    std::string path_;
};

} // namespace

const std::vector<std::string>& field_paths() {
    static const std::vector<std::string> paths = [] {
        std::vector<std::string> out;
        for (const FieldText& field : list_fields(ViewState{})) {
            std::string path = field.path.substr(0, field.path.find('['));
            for (size_t dot = path.find('.'); dot != std::string::npos;
                 dot = path.find('.', dot + 1))
                out.push_back(path.substr(0, dot));
            out.push_back(std::move(path));
        }
        std::ranges::sort(out);
        // Not std::ranges::unique: its subrange breaks Clang 14 with libstdc++ 11 (Ubuntu 22.04).
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }();
    return paths;
}

Result<std::string> resolve_field(std::string_view name) {
    const std::vector<std::string>& paths = field_paths();
    if (std::ranges::binary_search(paths, name)) return std::string(name);
    std::vector<std::string_view> matches;
    if (!name.empty())
        for (const std::string& path : paths)
            if (path.ends_with(mj::format(".{}", name))) matches.push_back(path);
    if (matches.size() == 1) return std::string(matches.front());
    if (matches.empty()) return mj::unexpected(Error{mj::format("unknown name \"{}\"", name)});
    std::string list;
    for (const std::string_view match : matches)
        list += mj::format("{}{}", list.empty() ? "" : ", ", match);
    return mj::unexpected(Error{mj::format("\"{}\" may be {}", name, list)});
}

std::optional<NumberField> number_field(const ViewState& state, std::string_view path) {
    NumberFinder finder(path, "");
    describe(finder, state);
    return finder.found;
}

Result<void> set_number_field(ViewState& state, std::string_view path, double value) {
    const auto field = number_field(state, path);
    if (!field) return mj::unexpected(Error{mj::format("{} is not a number", path)});
    const auto out_of_range = [&] {
        return mj::unexpected(
            Error{mj::format("{}: must be in [{:.6g}, {:.6g}]", path, field->min, field->max)});
    };
    if (field->kind != NumberField::Kind::real) value = std::round(value);
    if (!(value >= field->min && value <= field->max) || !std::isfinite(value))
        return out_of_range();
    std::string text;
    switch (field->kind) {
    case NumberField::Kind::real:
        text = json::json_number(value);
        break;
    case NumberField::Kind::integer:
        text = mj::format("{}", static_cast<int>(value));
        break;
    case NumberField::Kind::boolean:
        text = value != 0.0 ? "true" : "false";
        break;
    case NumberField::Kind::choice:
        text = mj::format("\"{}\"", field->names[static_cast<size_t>(value)]);
        break;
    }
    return apply_setting(state, mj::format("{}={}", path, text));
}

} // namespace mj
