#pragma once

// Saved views (Jan's viewpoint bookmarks): full states kept under a name, to go back to
// (core/looks.hpp applies them as a view, a look or both). Names are unique regardless of
// case, and listed sorted that way.
//
// Natively they are a directory of ordinary state files, views/ next to settings.json
// (views_directory; core/settings.hpp says where that is): NAME.json, which mj, mjrender and
// mjmesh open like any state file. The web build keeps one JSON object in the browser's
// localStorage, {"NAME": state, ...} (TextViewStore, app/web.hpp).

#include "core/state.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mj {

// What is wrong with `name` as the name of a saved view, if anything: it must not be empty,
// start or end with a space or start with a dot, and must not contain / \ : * ? " < > | or
// control characters, so that it is a file name on every system.
std::optional<std::string> view_name_problem(std::string_view name);
// Whether two names are the same view: equal regardless of ASCII case.
bool same_view_name(std::string_view a, std::string_view b);

class ViewStore {
public:
    virtual ~ViewStore() = default;
    // Sorted regardless of case.
    virtual std::vector<std::string> names() const = 0;
    // The state text of a view, as saved.
    virtual Result<std::string> read(std::string_view name) const = 0;
    // Saves `state` under `name`, replacing a view of that name (in any case).
    virtual Result<void> write(std::string_view name, const ViewState& state) = 0;
    virtual Result<void> remove(std::string_view name) = 0;
    // Fails if another view is called `to` already.
    virtual Result<void> rename(std::string_view from, std::string_view to) = 0;
    // Where the views are, for the overlay: a directory or "browser storage".
    virtual std::string location() const = 0;

    // The name of the stored view called `name` (in any case), if there is one.
    std::optional<std::string> find(std::string_view name) const;
};

// views/ next to the settings file.
std::filesystem::path views_directory(const std::filesystem::path& settings_file);

// NAME.json files in a directory, created on the first save.
class DirectoryViewStore final : public ViewStore {
public:
    explicit DirectoryViewStore(std::filesystem::path directory);
    std::vector<std::string> names() const override;
    Result<std::string> read(std::string_view name) const override;
    Result<void> write(std::string_view name, const ViewState& state) override;
    Result<void> remove(std::string_view name) override;
    Result<void> rename(std::string_view from, std::string_view to) override;
    std::string location() const override;

    std::filesystem::path file(std::string_view name) const;

private:
    std::filesystem::path directory_;
};

// One JSON object {"NAME": state, ...} as text; `store` keeps the new text after every change
// (the web: localStorage) and returns false if that was refused.
class TextViewStore final : public ViewStore {
public:
    using Store = std::function<bool(const std::string&)>;
    // Text that is not such an object is reported in `error` and replaced on the first change.
    TextViewStore(std::string_view text, Store store, std::string location);
    std::vector<std::string> names() const override;
    Result<std::string> read(std::string_view name) const override;
    Result<void> write(std::string_view name, const ViewState& state) override;
    Result<void> remove(std::string_view name) override;
    Result<void> rename(std::string_view from, std::string_view to) override;
    std::string location() const override;

    std::string text() const; // what `store` was last given
    std::string error;

private:
    Result<void> save();

    std::vector<std::pair<std::string, std::string>> views_; // name, compact state JSON
    Store store_;
    std::string location_;
};

} // namespace mj
