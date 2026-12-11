#include "core/view_store.hpp"

#include "core/compat.hpp"
#include "core/json_fields.hpp"
#include "core/settings.hpp"

#include <yyjson.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <sstream>
#include <system_error>

namespace mj {
namespace {

namespace fs = std::filesystem;

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool name_less(const std::string& a, const std::string& b) {
    return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
                                        [](char x, char y) { return lower(x) < lower(y); }) ||
           (same_view_name(a, b) && a < b);
}

std::string utf8(const fs::path& path) {
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

Error no_view(std::string_view name) {
    return Error{mj::format("no saved view called \"{}\"", name)};
}

// The text yyjson writes without whitespace; nothing if it does not parse.
std::optional<std::string> compact(std::string_view json) {
    const std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
        yyjson_read(json.data(), json.size(), 0), yyjson_doc_free);
    if (!doc) return std::nullopt;
    size_t size = 0;
    const std::unique_ptr<char, decltype(&std::free)> text(yyjson_write(doc.get(), 0, &size),
                                                           &std::free);
    if (!text) return std::nullopt;
    return std::string(text.get(), size);
}

} // namespace

std::optional<std::string> view_name_problem(std::string_view name) {
    if (name.empty()) return "a name is needed";
    if (name.front() == ' ' || name.back() == ' ') return "no spaces at the start or end";
    if (name.front() == '.') return "no dot at the start";
    if (name.back() == '.') return "no dot at the end";
    for (const char c : name) {
        if (static_cast<unsigned char>(c) < 0x20) return "no control characters";
        if (std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos)
            return mj::format("no {} in names: they are file names", c);
    }
    return std::nullopt;
}

bool same_view_name(std::string_view a, std::string_view b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](char x, char y) { return lower(x) == lower(y); });
}

std::optional<std::string> ViewStore::find(std::string_view name) const {
    for (std::string& stored : names())
        if (same_view_name(stored, name)) return std::move(stored);
    return std::nullopt;
}

fs::path views_directory(const fs::path& settings_file) {
    return settings_file.parent_path() / "views";
}

// --- a directory of state files --------------------------------------------------------------

DirectoryViewStore::DirectoryViewStore(fs::path directory) : directory_(std::move(directory)) {}

fs::path DirectoryViewStore::file(std::string_view name) const {
    return directory_ / utf8_path(mj::format("{}.json", name));
}

std::vector<std::string> DirectoryViewStore::names() const {
    std::vector<std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(directory_, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path& path = it->path();
        std::error_code type_error;
        if (path.extension() != ".json" || !it->is_regular_file(type_error)) continue;
        std::string name = utf8(path.stem());
        if (!view_name_problem(name)) names.push_back(std::move(name));
    }
    std::sort(names.begin(), names.end(), name_less);
    return names;
}

Result<std::string> DirectoryViewStore::read(std::string_view name) const {
    const auto stored = find(name);
    if (!stored) return mj::unexpected(no_view(name));
    std::ifstream in(file(*stored), std::ios::binary);
    if (!in) return mj::unexpected(Error{mj::format("{}: cannot open", file(*stored).string())});
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

Result<void> DirectoryViewStore::write(std::string_view name, const ViewState& state) {
    if (auto problem = view_name_problem(name)) return mj::unexpected(Error{*problem});
    // Another case of the name: renamed first, so that no system keeps both.
    if (const auto stored = find(name); stored && *stored != name)
        if (auto renamed = rename(*stored, name); !renamed) return renamed;
    return write_file_atomically(file(name), to_json(state));
}

Result<void> DirectoryViewStore::remove(std::string_view name) {
    const auto stored = find(name);
    if (!stored) return mj::unexpected(no_view(name));
    std::error_code ec;
    if (!fs::remove(file(*stored), ec) || ec)
        return mj::unexpected(Error{
            mj::format("{}: {}", file(*stored).string(), ec ? ec.message() : "cannot remove")});
    return {};
}

Result<void> DirectoryViewStore::rename(std::string_view from, std::string_view to) {
    if (auto problem = view_name_problem(to)) return mj::unexpected(Error{*problem});
    const auto stored = find(from);
    if (!stored) return mj::unexpected(no_view(from));
    if (!same_view_name(from, to) && find(to))
        return mj::unexpected(Error{mj::format("a view called \"{}\" exists already", to)});
    std::error_code ec;
    // Only the case: through another name, as a case-insensitive file system (Windows, macOS,
    // Wine) may take the direct rename for a no-op.
    fs::path source = file(*stored);
    if (same_view_name(*stored, to)) {
        const fs::path between = directory_ / (fs::path(".renaming-") += source.filename());
        fs::rename(source, between, ec);
        if (ec) return mj::unexpected(Error{mj::format("{}: {}", between.string(), ec.message())});
        source = between;
    }
    fs::rename(source, file(to), ec);
    if (ec) return mj::unexpected(Error{mj::format("{}: {}", file(to).string(), ec.message())});
    return {};
}

std::string DirectoryViewStore::location() const {
    return directory_.string();
}

// --- one JSON object, as text ----------------------------------------------------------------

TextViewStore::TextViewStore(std::string_view text, Store store, std::string location)
    : store_(std::move(store)), location_(std::move(location)) {
    if (text.empty()) return;
    const std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
        yyjson_read(text.data(), text.size(), 0), yyjson_doc_free);
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    if (!yyjson_is_obj(root)) {
        error = mj::format("{}: the saved views are not a JSON object; the next save replaces "
                           "them",
                           location_);
        return;
    }
    size_t index = 0, count = 0;
    yyjson_val *key = nullptr, *value = nullptr;
    yyjson_obj_foreach(root, index, count, key, value) {
        size_t size = 0;
        const std::unique_ptr<char, decltype(&std::free)> json(yyjson_val_write(value, 0, &size),
                                                               &std::free);
        const std::string name(yyjson_get_str(key), yyjson_get_len(key));
        if (json && !view_name_problem(name) && !find(name))
            views_.emplace_back(name, std::string(json.get(), size));
    }
}

std::vector<std::string> TextViewStore::names() const {
    std::vector<std::string> names;
    for (const auto& view : views_) names.push_back(view.first);
    std::sort(names.begin(), names.end(), name_less);
    return names;
}

Result<std::string> TextViewStore::read(std::string_view name) const {
    for (const auto& [stored, json] : views_)
        if (same_view_name(stored, name)) return json;
    return mj::unexpected(no_view(name));
}

Result<void> TextViewStore::write(std::string_view name, const ViewState& state) {
    if (auto problem = view_name_problem(name)) return mj::unexpected(Error{*problem});
    auto json = compact(to_json(state));
    if (!json) return mj::unexpected(Error{"the state did not serialise"}); // cannot happen
    const auto stored = std::find_if(views_.begin(), views_.end(), [&](const auto& view) {
        return same_view_name(view.first, name);
    });
    if (stored == views_.end())
        views_.emplace_back(std::string(name), std::move(*json));
    else
        *stored = {std::string(name), std::move(*json)};
    return save();
}

Result<void> TextViewStore::remove(std::string_view name) {
    const auto stored = std::find_if(views_.begin(), views_.end(), [&](const auto& view) {
        return same_view_name(view.first, name);
    });
    if (stored == views_.end()) return mj::unexpected(no_view(name));
    views_.erase(stored);
    return save();
}

Result<void> TextViewStore::rename(std::string_view from, std::string_view to) {
    if (auto problem = view_name_problem(to)) return mj::unexpected(Error{*problem});
    const auto stored = std::find_if(views_.begin(), views_.end(), [&](const auto& view) {
        return same_view_name(view.first, from);
    });
    if (stored == views_.end()) return mj::unexpected(no_view(from));
    if (!same_view_name(from, to) && find(to))
        return mj::unexpected(Error{mj::format("a view called \"{}\" exists already", to)});
    stored->first = to;
    return save();
}

std::string TextViewStore::location() const {
    return location_;
}

std::string TextViewStore::text() const {
    std::string text = "{";
    for (const auto& [name, json] : views_)
        text += mj::format("{}{}:{}", text.size() > 1 ? "," : "", json::json_string(name), json);
    return text + "}";
}

Result<void> TextViewStore::save() {
    if (!store_(text()))
        return mj::unexpected(Error{mj::format("{}: storing the views was refused", location_)});
    error.clear();
    return {};
}

} // namespace mj
