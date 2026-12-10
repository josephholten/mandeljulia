#pragma once

// Hot reload's loader (app/hot_reload.hpp): loads a shared library through a copy of it and
// watches the original for a new build.
//
// The original is never loaded itself. Windows locks a loaded DLL (and a debugger its PDB),
// so the linker could not replace it; and on glibc a library with STB_GNU_UNIQUE symbols (as
// GCC makes the statics of inline functions and templates, unless -fno-gnu-unique) is never
// really unloaded, so loading the same path again would return the old code. Each load copies
// the file (and a .pdb next to it) to a directory of its own, <copies>/<pid>-<n>/, whose name
// no other load shares. The loader removes its process's copies when destroyed, and on
// construction those of processes that no longer run.
//
// The watch polls the file's time and size (as FileWatch does, with no inotify and no
// ReadDirectoryChangesW: the same code everywhere) and reports a new build once it has
// stopped changing, so that a copy never catches the linker half-way.

#include "core/compat.hpp"

#include <SDL3/SDL_loadso.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace mj {

class ModuleLoader {
public:
    struct Module {
        SDL_SharedObject* object = nullptr;
        SDL_FunctionPointer entry = nullptr; // the symbol named on construction
        std::filesystem::path copy;          // the directory with the copy
    };

    static constexpr double k_poll_seconds = 0.25;
    static constexpr double k_settle_seconds = 0.5;

    ModuleLoader(std::filesystem::path file, std::filesystem::path copies, std::string entry);
    ModuleLoader(const ModuleLoader&) = delete;
    ModuleLoader& operator=(const ModuleLoader&) = delete;
    ~ModuleLoader(); // unload every module first

    const std::filesystem::path& file() const { return file_; }

    // Copies the file and loads the copy. Fails if either fails or the entry symbol is missing.
    mj::expected<Module, std::string> load();
    // Unloads a module; its copy stays until remove().
    static void unload(Module& module);
    void remove(const Module& module);

    // Every k_poll_seconds of `now_seconds`: whether a build other than the one last loaded (or
    // tried) is there and has stayed the same for k_settle_seconds.
    bool changed(double now_seconds);

private:
    struct Stamp {
        std::filesystem::file_time_type time;
        std::uintmax_t size = 0;
        bool operator==(const Stamp&) const = default;
    };
    std::optional<Stamp> stamp() const;

    std::filesystem::path file_, copies_;
    std::string entry_;
    unsigned loads_ = 0;
    std::optional<Stamp> tried_; // the file as it was at the last load
    std::optional<Stamp> seen_;  // as it was at the last poll
    double seen_since_ = 0.0;    // when it last changed
    double last_poll_ = -1e9;
};

} // namespace mj
