#include "app/field_editor.hpp"

#include "app/widgets.hpp"
#include "core/compat.hpp"
#include "core/field_catalogue.hpp"
#include "core/fields.hpp"
#include "core/help.hpp"
#include "core/state_fields.hpp"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mj {
namespace {

const ImVec4 k_changed{1.0f, 0.85f, 0.35f, 1.0f}; // differs from the default

std::string join_path(std::string_view prefix, std::string_view name) {
    return prefix.empty() ? std::string(name) : mj::format("{}.{}", prefix, name);
}

std::string lowercase(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// The address of every field and object, in description order. Walking the state and the
// defaults with it pairs each field with its default.
struct Addresses {
    std::vector<const void*> all;

    void number(std::string_view, const double& f, Bounds) { all.push_back(&f); }
    void coordinate(std::string_view, const double& f, Bounds) { all.push_back(&f); }
    template <class T, class... A> void coordinates(std::string_view, const T& f, const A&...) {
        all.push_back(&f);
    }
    template <class T, class... A> void point(std::string_view, const T& f, const A&...) {
        all.push_back(&f);
    }
    template <class T, class... A> void columns(std::string_view, const T& f, const A&...) {
        all.push_back(&f);
    }
    template <class T, class... A> void color(std::string_view, const T& f, const A&...) {
        all.push_back(&f);
    }
    template <class T, class... A> void integer(std::string_view, const T& f, const A&...) {
        all.push_back(&f);
    }
    template <class T, class... A> void boolean(std::string_view, const T& f, const A&...) {
        all.push_back(&f);
    }
    template <class T, class... A> void enumeration(std::string_view, const T& f, const A&...) {
        all.push_back(&f);
    }
    template <class T, class... A> void text(std::string_view, const T& f, const A&...) {
        all.push_back(&f);
    }

    template <class T> void object(std::string_view, const T& value) {
        all.push_back(&value);
        describe(*this, value);
    }
};

// Whether any field below an object has a path containing the filter.
struct Matcher {
    std::string path;
    std::string_view filter;
    bool found = false;

    void check(std::string_view name) {
        if (!found && lowercase(join_path(path, name)).find(filter) != std::string::npos)
            found = true;
    }
    void number(std::string_view n, double, Bounds) { check(n); }
    void coordinate(std::string_view n, double, Bounds) { check(n); }
    template <class... A> void coordinates(std::string_view n, const A&...) { check(n); }
    template <class... A> void point(std::string_view n, const A&...) { check(n); }
    template <class... A> void columns(std::string_view n, const A&...) { check(n); }
    template <class... A> void color(std::string_view n, const A&...) { check(n); }
    template <class... A> void integer(std::string_view n, const A&...) { check(n); }
    template <class... A> void boolean(std::string_view n, const A&...) { check(n); }
    template <class... A> void enumeration(std::string_view n, const A&...) { check(n); }
    template <class... A> void text(std::string_view n, const A&...) { check(n); }

    template <class T> void object(std::string_view name, const T& value) {
        check(name);
        if (found) return;
        Matcher nested{join_path(path, name), filter};
        describe(nested, value);
        found = nested.found;
    }
};

struct Context {
    const ViewState& state;
    const ViewState& defaults;
    std::unordered_map<const void*, const void*> default_address;

    template <class T> const T& default_of(const T& field) const {
        return *static_cast<const T*>(default_address.at(&field));
    }
};

// A number widget for the field's bounds: a slider over a range of up to a few hundred
// units, logarithmic over a positive range spanning decades, else a drag in steps of 1 % of
// the value (a zoom-like feel for scales and radii).
bool edit_number(double& value, Bounds bounds) {
    constexpr ImGuiSliderFlags clamp = ImGuiSliderFlags_AlwaysClamp;
    const bool finite = std::isfinite(bounds.min) && std::isfinite(bounds.max);
    if (finite && bounds.min >= 0.0) {
        const double low = bounds.min > 0.0 ? bounds.min : 1e-6 * bounds.max;
        const double decades = std::log10(bounds.max / low);
        if (decades <= 2.0 && bounds.max - bounds.min <= 400.0)
            return ImGui::SliderScalar("##", ImGuiDataType_Double, &value, &bounds.min, &bounds.max,
                                       "%.4g", clamp);
        if (decades <= 16.0)
            return ImGui::SliderScalar("##", ImGuiDataType_Double, &value, &bounds.min, &bounds.max,
                                       "%.4g", clamp | ImGuiSliderFlags_Logarithmic);
    } else if (finite && bounds.max - bounds.min <= 400.0) {
        return ImGui::SliderScalar("##", ImGuiDataType_Double, &value, &bounds.min, &bounds.max,
                                   "%.4g", clamp);
    }
    const float speed = static_cast<float>(std::max(std::abs(value), 1e-3) * 0.01);
    return ImGui::DragScalar("##", ImGuiDataType_Double, &value, speed,
                             std::isfinite(bounds.min) ? &bounds.min : nullptr,
                             std::isfinite(bounds.max) ? &bounds.max : nullptr, "%.6g", clamp);
}

class FieldEditor {
public:
    FieldEditor(const Context& context, std::string path, std::string_view filter)
        : context_(context), path_(std::move(path)), filter_(filter) {}

    bool edited = false;

    void number(std::string_view name, double& value, Bounds bounds) {
        leaf(name, value, [&] { return edit_number(value, bounds); });
    }

    void coordinate(std::string_view name, double& value, Bounds bounds) {
        number(name, value, bounds);
    }

    void coordinates(std::string_view name, Vec4& v) {
        leaf(name, v, [&] {
            return ImGui::DragScalarN("##", ImGuiDataType_Double, v.data(), 4, 0.005f, nullptr,
                                      nullptr, "%.4g");
        });
    }

    // The view origin: moved exactly (Frame::move), in steps of the view's size.
    void point(std::string_view name, Point4& p) {
        leaf(name, p, [&] {
            const double scale = context_.state.frame.scale;
            const Vec4 before = to_vec4(p);
            Vec4 v = before;
            if (!ImGui::DragScalarN("##", ImGuiDataType_Double, v.data(), 4,
                                    static_cast<float>(0.01 * scale), nullptr, nullptr, "%.6g"))
                return false;
            p = add(p, v - before, origin_places(scale));
            return true;
        });
    }

    // The frame's axes: an edited column is kept and the others are made orthonormal to it.
    void columns(std::string_view name, Mat4& m) {
        if (!open_node(name, m)) return;
        for (int col = 0; col < 4; ++col) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(mj::format("  [{}]", col).c_str());
            ImGui::TableSetColumnIndex(1);
            ImGui::PushID(col);
            ImGui::SetNextItemWidth(-FLT_MIN);
            Vec4 column = m[col];
            if (ImGui::DragScalarN("##", ImGuiDataType_Double, column.data(), 4, 0.002f, nullptr,
                                   nullptr, "%.4f")) {
                Mat4 q = m;
                q[col] = column;
                std::swap(q[0], q[col]);
                q = orthonormalize(q);
                std::swap(q[0], q[col]);
                if (orthonormality_error(q) < 1e-6) {
                    m = q;
                    edited = true;
                }
            }
            ImGui::PopID();
        }
        ImGui::TreePop();
    }

    void color(std::string_view name, Color& c) {
        leaf(name, c, [&] {
            float rgb[3] = {static_cast<float>(c[0]), static_cast<float>(c[1]),
                            static_cast<float>(c[2])};
            if (!ImGui::ColorEdit3("##", rgb, ImGuiColorEditFlags_Float)) return false;
            c = {rgb[0], rgb[1], rgb[2]};
            return true;
        });
    }

    // A handful of values: a combo; else a slider, logarithmic over decades.
    void integer(std::string_view name, int& value, int min, int max) {
        leaf(name, value, [&] {
            if (max - min < 8) {
                bool changed = false;
                if (ImGui::BeginCombo("##", mj::format("{}", value).c_str())) {
                    for (int i = min; i <= max; ++i)
                        if (ImGui::Selectable(mj::format("{}", i).c_str(), i == value)) {
                            value = i;
                            changed = true;
                        }
                    ImGui::EndCombo();
                }
                return changed;
            }
            const bool decades = max >= 1000 * std::max(min, 1);
            return ImGui::SliderInt("##", &value, min, max, "%d",
                                    ImGuiSliderFlags_AlwaysClamp |
                                        (decades ? ImGuiSliderFlags_Logarithmic : 0));
        });
    }

    void boolean(std::string_view name, bool& value) {
        leaf(name, value, [&] { return ImGui::Checkbox("##", &value); });
    }

    template <class E>
    void enumeration(std::string_view name, E& value, std::span<const std::string_view> names) {
        leaf(name, value, [&] { return combo("##", value, names); });
    }

    void text(std::string_view name, std::string& value) {
        leaf(name, value, [&] { return input_text("##", value); });
    }

    template <class T> void object(std::string_view name, T& value) {
        const std::string path = join_path(path_, name);
        const bool whole = matches(path); // the object itself matches: all of it shows
        if (!filter_.empty() && !whole) {
            Matcher matcher{path, filter_};
            describe(matcher, value);
            if (!matcher.found) return;
        }
        if (!open_node(name, value)) return;
        FieldEditor nested(context_, path, whole ? std::string_view() : filter_);
        describe(nested, value);
        edited |= nested.edited;
        ImGui::TreePop();
    }

private:
    bool matches(const std::string& path) const {
        return filter_.empty() || lowercase(path).find(filter_) != std::string::npos;
    }

    // The name in the first column: highlighted if not the default, what it does in its tooltip,
    // reset and copy on a right click.
    template <class T> void name_cell(std::string_view name, T& field, bool node, bool& open) {
        const std::string path = join_path(path_, name);
        const T& fallback = context_.default_of(field);
        const bool changed = !(field == fallback);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        if (changed) ImGui::PushStyleColor(ImGuiCol_Text, k_changed);
        const std::string label(name);
        if (node) {
            if (!filter_.empty()) ImGui::SetNextItemOpen(true);
            open = ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_SpanAllColumns |
                                                        ImGuiTreeNodeFlags_FramePadding);
        } else {
            ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_Leaf |
                                                 ImGuiTreeNodeFlags_NoTreePushOnOpen |
                                                 ImGuiTreeNodeFlags_FramePadding);
        }
        if (changed) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) tooltip(path, node);
        if (ImGui::BeginPopupContextItem()) {
            ImGui::TextDisabled("%s", path.c_str());
            if (ImGui::MenuItem("reset to default", nullptr, false, changed)) {
                field = fallback;
                edited = true;
            }
            if (!node && ImGui::MenuItem("copy as set command"))
                if (const auto json = field_json(context_.state, path))
                    ImGui::SetClipboardText(mj::format("set {} {}", path, *json).c_str());
            ImGui::EndPopup();
        }
    }

    // What the field does, when, and its default.
    void tooltip(const std::string& path, bool node) const {
        const FieldInfo* info = field_info(path);
        if (!info || !ImGui::BeginTooltip()) return;
        ImGui::PushTextWrapPos(24.0f * ImGui::GetFontSize());
        ImGui::TextDisabled("%s", path.c_str());
        ImGui::TextUnformatted(info->summary.data(), info->summary.data() + info->summary.size());
        if (!info->detail.empty())
            ImGui::TextUnformatted(info->detail.data(), info->detail.data() + info->detail.size());
        if (const std::string needs = field_condition(path, &context_.state); !needs.empty())
            ImGui::TextDisabled("no effect now, needs %s", needs.c_str());
        if (!node)
            ImGui::TextDisabled("%s\ndefault: %s", range_text(path).c_str(),
                                value_text(context_.defaults, path).c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }

    template <class T> bool open_node(std::string_view name, T& value) {
        bool open = false;
        name_cell(name, value, true, open);
        return open;
    }

    template <class T, class F> void leaf(std::string_view name, T& field, F edit) {
        if (!matches(join_path(path_, name))) return;
        bool open = false;
        name_cell(name, field, false, open);
        ImGui::TableSetColumnIndex(1);
        const std::string id(name);
        ImGui::PushID(id.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        edited |= edit();
        ImGui::PopID();
    }

    const Context& context_;
    std::string path_;
    std::string_view filter_;
};

} // namespace

bool edit_all_fields(ViewState& state, std::string_view filter) {
    static const ViewState defaults;
    Context context{state, defaults, {}};
    Addresses ours, theirs;
    describe(ours, std::as_const(state));
    describe(theirs, defaults);
    for (size_t i = 0; i < ours.all.size(); ++i)
        context.default_address.emplace(ours.all[i], theirs.all[i]);

    const std::string needle = lowercase(filter);
    constexpr ImGuiTableFlags flags =
        ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg;
    if (!ImGui::BeginTable("fields", 2, flags)) return false;
    ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 0.42f);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.58f);
    FieldEditor editor(context, "", needle);
    describe(editor, state);
    ImGui::EndTable();
    return editor.edited;
}

} // namespace mj
