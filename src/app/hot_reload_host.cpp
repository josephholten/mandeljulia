// mj as a hot-reload host (MJ_HOT_RELOAD; app/hot_reload.hpp): SDL's four callbacks, forwarded
// to the module mj_app next to this executable, which is reloaded once the build has replaced
// it (ModuleLoader's watch) or on the reload_code action (F5).
//
// A new build that does not load, lacks the entry, speaks another interface version, or whose
// init fails (an exception, or SDL_APP_FAILURE) leaves the old code running, restarted from the
// state it saved; the overlay says why. A crash in new code ends the process like any crash.

#define SDL_MAIN_USE_CALLBACKS 1
#include "app/hot_reload.hpp"
#include "app/module_loader.hpp"
#include "core/compat.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <tuple>
#include <utility>

namespace {

using namespace mj;

struct Host {
    MjHost shared{}; // what the modules see
    std::unique_ptr<ModuleLoader> loader;
    ModuleLoader::Module module;
    const MjModule* code = nullptr; // the loaded module's interface
    void* app = nullptr;            // its appstate
    std::string message;            // shared.message
    std::string saved;              // what the old module saved at the last reload
};

double now_seconds() {
    return static_cast<double>(SDL_GetTicksNS()) * 1e-9;
}

// As app/main.cpp's without hot reload: the choice goes back to the main loop as an event of
// the module's type, data1 the chosen file or data2 the error, both from SDL_strdup.
void SDLCALL file_chosen(void* event_type, const char* const* files, int) {
    if (files && !files[0]) return; // cancelled
    SDL_Event event{};
    event.type = static_cast<Uint32>(reinterpret_cast<std::uintptr_t>(event_type));
    if (files)
        event.user.data1 = SDL_strdup(files[0]);
    else
        event.user.data2 = SDL_strdup(SDL_GetError());
    SDL_PushEvent(&event);
}

// Logged, and shown in the overlay by the module.
void report(Host& host, std::string text, bool error) {
    if (error)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", text.c_str());
    else
        SDL_Log("%s", text.c_str());
    host.message = std::move(text);
    host.shared.message = host.message.c_str();
    ++host.shared.message_serial;
}

// The module's interface, if it is this host's version.
mj::expected<const MjModule*, std::string> interface_of(const ModuleLoader::Module& module,
                                                        const std::filesystem::path& file) {
    const MjModule* code = reinterpret_cast<MjModuleEntry>(module.entry)();
    if (!code || code->version != MJ_HOT_RELOAD_VERSION)
        return mj::unexpected(mj::format("{} has hot-reload interface {}, this mj {}: restart mj",
                                         file.filename().string(), code ? code->version : 0,
                                         MJ_HOT_RELOAD_VERSION));
    return code;
}

// The file's current build, loaded and checked; unloaded again if it does not fit.
mj::expected<std::pair<ModuleLoader::Module, const MjModule*>, std::string> load(Host& host) {
    auto module = host.loader->load();
    if (!module) return mj::unexpected(module.error());
    auto code = interface_of(*module, host.loader->file());
    if (!code) {
        ModuleLoader::unload(*module);
        host.loader->remove(*module);
        return mj::unexpected(code.error());
    }
    return std::pair{*module, *code};
}

SDL_AppResult start(Host& host, const MjModule* code) {
    return code->init(&host.app, &host.shared, host.saved.data(), host.saved.size());
}

// Replaces the running module with the file's current build. The old one stays loaded until
// the new one has started, so that a failure goes back to it.
SDL_AppResult reload(Host& host) {
    const Uint64 started = SDL_GetTicksNS();
    auto next = load(host);
    if (!next) {
        report(host, mj::format("code reload: {}; the old code keeps running", next.error()), true);
        return SDL_APP_CONTINUE;
    }
    auto [module, code] = *next;
    std::size_t size = 0;
    const char* saved = host.code->unload(host.app, &size);
    host.saved.assign(saved, size);
    host.app = nullptr;
    if (start(host, code) == SDL_APP_CONTINUE) {
        ModuleLoader::unload(host.module);
        host.loader->remove(host.module);
        host.module = module;
        host.code = code;
        const double ms = static_cast<double>(SDL_GetTicksNS() - started) * 1e-6;
        report(host, mj::format("code reloaded in {:.0f} ms", ms), false);
        return SDL_APP_CONTINUE;
    }
    const std::string error = code->error();
    ModuleLoader::unload(module);
    host.loader->remove(module);
    if (start(host, host.code) != SDL_APP_CONTINUE) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "code reload failed (%s), and so did going back to the old code (%s)",
                     error.c_str(), host.code->error());
        return SDL_APP_FAILURE;
    }
    report(host, mj::format("code reload failed, back to the old code: {}", error), true);
    return SDL_APP_CONTINUE;
}

} // namespace

SDL_AppResult SDL_AppInit(void** appstate, int argc, char** argv) {
    auto* host = new Host;
    *appstate = host;
    host->shared.argc = argc;
    host->shared.argv = argv;
    host->shared.file_chosen = file_chosen;
    const char* base = SDL_GetBasePath();
    const std::filesystem::path dir =
        base ? std::filesystem::path(reinterpret_cast<const char8_t*>(base))
             : std::filesystem::path();
    host->loader =
        std::make_unique<ModuleLoader>(dir / MJ_APP_MODULE, dir / "hot", MJ_HOT_RELOAD_ENTRY);
    auto loaded = load(*host);
    if (!loaded) {
        SDL_Log("%s", loaded.error().c_str());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "mj", loaded.error().c_str(), nullptr);
        return SDL_APP_FAILURE;
    }
    std::tie(host->module, host->code) = *loaded;
    return start(*host, host->code);
}

SDL_AppResult SDL_AppIterate(void* appstate) {
    Host& host = *static_cast<Host*>(appstate);
    if (std::exchange(host.shared.reload_requested, false) || host.loader->changed(now_seconds()))
        if (const SDL_AppResult result = reload(host); result != SDL_APP_CONTINUE) return result;
    return host.code->iterate(host.app);
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event) {
    Host& host = *static_cast<Host*>(appstate);
    return host.code->event(host.app, event);
}

void SDL_AppQuit(void* appstate, SDL_AppResult result) {
    std::unique_ptr<Host> host(static_cast<Host*>(appstate));
    if (!host) return;
    if (host->app) host->code->quit(host->app, result);
    ModuleLoader::unload(host->module);
    if (host->shared.gl) SDL_GL_DestroyContext(host->shared.gl);
    if (host->shared.window) SDL_DestroyWindow(host->shared.window);
}
