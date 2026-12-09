#pragma once

// Portable file watching by polling modification times (no inotify / ReadDirectoryChangesW
// split). Editors that save by rename are handled: a briefly missing file is not a change.

#include <filesystem>
#include <vector>

namespace mj {

class FileWatch {
public:
    void watch(std::vector<std::filesystem::path> paths);

    // Paths whose modification time changed since the last call. Rate-limited internally.
    std::vector<std::filesystem::path> poll(double now_seconds);

private:
    struct Entry {
        std::filesystem::path path;
        std::filesystem::file_time_type time;
        bool exists = false;
    };

    std::vector<Entry> entries_;
    double last_poll_ = 0.0;
};

} // namespace mj
