#include "app/module_loader.hpp"

#include <SDL3/SDL_error.h>

#include <charconv>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <cerrno>
#include <csignal>
#include <unistd.h>
#endif

namespace mj {
namespace {

unsigned long process_id() {
#ifdef _WIN32
    return static_cast<unsigned long>(_getpid());
#else
    return static_cast<unsigned long>(getpid());
#endif
}

// Whether process `pid` still runs, and so may have a copy loaded.
bool running([[maybe_unused]] unsigned long pid) {
#ifdef _WIN32
    return false; // removing a copy that another process has loaded fails anyway
#else
    return pid != 0 && (kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM);
#endif
}

// The process that made copy directory <pid>-<n>.
std::optional<unsigned long> owner(const std::string& name) {
    unsigned long pid = 0;
    const char* end = name.data() + name.size();
    const auto [last, ec] = std::from_chars(name.data(), end, pid);
    if (ec != std::errc{} || last == end || *last != '-') return std::nullopt;
    return pid;
}

// SDL takes file names in UTF-8.
std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

// Removes the copy directories of process `pid`, or with `pid` 0 those of processes that no
// longer run.
void remove_copies(const std::filesystem::path& copies, unsigned long pid) {
    std::error_code ec;
    std::vector<std::filesystem::path> stale;
    for (const auto& entry : std::filesystem::directory_iterator(copies, ec)) {
        const auto made_by = owner(entry.path().filename().string());
        if (made_by && (pid ? *made_by == pid : !running(*made_by))) stale.push_back(entry.path());
    }
    for (const auto& path : stale) std::filesystem::remove_all(path, ec);
}

} // namespace

ModuleLoader::ModuleLoader(std::filesystem::path file, std::filesystem::path copies,
                           std::string entry)
    : file_(std::move(file)), copies_(std::move(copies)), entry_(std::move(entry)) {
    remove_copies(copies_, 0);
}

ModuleLoader::~ModuleLoader() {
    remove_copies(copies_, process_id());
}

std::optional<ModuleLoader::Stamp> ModuleLoader::stamp() const {
    std::error_code ec;
    Stamp stamp{std::filesystem::last_write_time(file_, ec), 0};
    if (!ec) stamp.size = std::filesystem::file_size(file_, ec);
    if (ec) return std::nullopt;
    return stamp;
}

mj::expected<ModuleLoader::Module, std::string> ModuleLoader::load() {
    tried_ = stamp(); // a load that fails is tried again only once the file changes
    if (!tried_) return mj::unexpected(mj::format("{}: not found", utf8(file_)));
    Module module;
    module.copy = copies_ / mj::format("{}-{}", process_id(), ++loads_);
    const std::filesystem::path copy = module.copy / file_.filename();
    std::error_code ec;
    std::filesystem::create_directories(module.copy, ec);
    if (!ec)
        std::filesystem::copy_file(file_, copy, std::filesystem::copy_options::overwrite_existing,
                                   ec);
    if (ec) {
        remove(module);
        return mj::unexpected(
            mj::format("cannot copy {} to {}: {}", utf8(file_), utf8(copy), ec.message()));
    }
    // MSVC: the module names its PDB without a directory (/PDBALTPATH), so a debugger looks
    // for it next to the copy and never locks the one the linker writes.
    std::filesystem::path pdb = file_;
    pdb.replace_extension(".pdb");
    if (std::filesystem::exists(pdb, ec))
        std::filesystem::copy_file(pdb, module.copy / pdb.filename(),
                                   std::filesystem::copy_options::overwrite_existing, ec);

    module.object = SDL_LoadObject(utf8(copy).c_str());
    if (!module.object) {
        std::string error = mj::format("{}: {}", utf8(file_.filename()), SDL_GetError());
        remove(module);
        return mj::unexpected(std::move(error));
    }
    module.entry = SDL_LoadFunction(module.object, entry_.c_str());
    if (!module.entry) {
        std::string error = mj::format("{} has no {}", utf8(file_.filename()), entry_);
        unload(module);
        remove(module);
        return mj::unexpected(std::move(error));
    }
    return module;
}

void ModuleLoader::unload(Module& module) {
    if (module.object) SDL_UnloadObject(module.object);
    module.object = nullptr;
    module.entry = nullptr;
}

void ModuleLoader::remove(const Module& module) {
    std::error_code ec;
    if (!module.copy.empty()) std::filesystem::remove_all(module.copy, ec);
}

bool ModuleLoader::changed(double now_seconds) {
    if (now_seconds - last_poll_ < k_poll_seconds) return false;
    last_poll_ = now_seconds;
    const auto current = stamp();
    if (!current) return false; // missing for now (being linked); reported once it is back
    if (current != seen_) {
        seen_ = current;
        seen_since_ = now_seconds;
        return false;
    }
    return current != tried_ && now_seconds - seen_since_ >= k_settle_seconds;
}

} // namespace mj
