#include "app/file_watch.hpp"

namespace mj {
namespace {

constexpr double k_poll_interval = 0.25; // seconds

} // namespace

void FileWatch::watch(std::vector<std::filesystem::path> paths) {
    std::vector<Entry> entries;
    for (auto& path : paths) {
        Entry entry{std::move(path), {}, false};
        // Keep the known time of already-watched files, so re-watching does not fire.
        for (const Entry& old : entries_)
            if (old.path == entry.path) entry = old;
        if (!entry.exists) {
            std::error_code ec;
            entry.time = std::filesystem::last_write_time(entry.path, ec);
            entry.exists = !ec;
        }
        entries.push_back(std::move(entry));
    }
    entries_ = std::move(entries);
}

std::vector<std::filesystem::path> FileWatch::poll(double now_seconds) {
    std::vector<std::filesystem::path> changed;
    if (now_seconds - last_poll_ < k_poll_interval) return changed;
    last_poll_ = now_seconds;
    for (Entry& entry : entries_) {
        std::error_code ec;
        const auto time = std::filesystem::last_write_time(entry.path, ec);
        if (ec) continue; // missing for now (mid-rename); report once it is back
        if (!entry.exists || time != entry.time) changed.push_back(entry.path);
        entry.time = time;
        entry.exists = true;
    }
    return changed;
}

} // namespace mj
