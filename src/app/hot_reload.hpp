#pragma once

// Hot reload of the viewer's C++ code (MJ_HOT_RELOAD, a development build; docs/SETUP.md). mj
// is then a small host (app/hot_reload_host.cpp) that owns SDL, the window and the GL context,
// and the viewer itself (app/main.cpp and everything it uses) is the shared library mj_app,
// which the host loads and replaces whenever the build writes a new one, keeping the window.
//
// A reload goes through text, never through live objects, whose layout the new code may have
// changed: the old module saves the view and whatever else should survive, tears itself down
// (threads, GL objects, ImGui; not the window, the context or SDL), and the new module starts
// from the window, the context and that text. The two sides share only this header's C
// interface, and SDL, which is one shared library for both.

#include <SDL3/SDL.h>

#include <cstddef>
#include <cstdint>

// Raised whenever these structs or the meaning of their members change: a host refuses a
// module built for another version, which then needs mj restarted.
#define MJ_HOT_RELOAD_VERSION 1
// The module's one exported function: extern "C" const MjModule* mj_hot_reload_module(void).
#define MJ_HOT_RELOAD_ENTRY "mj_hot_reload_module"

#ifdef _WIN32
#define MJ_HOT_RELOAD_EXPORT __declspec(dllexport)
#else
#define MJ_HOT_RELOAD_EXPORT __attribute__((visibility("default")))
#endif

// The host's side, handed to each module and kept across reloads.
struct MjHost {
    // Created by the first module (with SDL_Init), which sets them here; every later module
    // takes them from here. The host destroys them at exit.
    SDL_Window* window;
    SDL_GLContext gl;
    // The command line, which each module reads again.
    int argc;
    char** argv;
    // The native file dialog's callback, which lives in the host: the dialog may answer after
    // the module that opened it was unloaded.
    SDL_DialogFileCallback file_chosen;
    // Set by the module (the reload_code action): the host reloads before the next frame, even
    // an unchanged file.
    bool reload_requested;
    // What the host last reported (a reload and its time, or why one failed); the serial goes
    // up with each. The module shows it in the overlay.
    const char* message;
    std::uint32_t message_serial;
};

// The module's side: SDL's callbacks and the two steps of a reload.
struct MjModule {
    std::uint32_t version; // MJ_HOT_RELOAD_VERSION; first, so that any host can read it
    // SDL_AppInit, from `saved` (what the old module's unload returned; empty on the first
    // load). On failure, error() says why: exceptions are caught.
    SDL_AppResult (*init)(void** appstate, MjHost* host, const char* saved, std::size_t size);
    SDL_AppResult (*iterate)(void* appstate);
    SDL_AppResult (*event)(void* appstate, SDL_Event* event);
    // SDL_AppQuit without the window and the context.
    void (*quit)(void* appstate, SDL_AppResult result);
    // Saves what survives a reload as text, then tears down as quit does. The text stays valid
    // until the module is unloaded.
    const char* (*unload)(void* appstate, std::size_t* size);
    const char* (*error)(); // why the last init failed
};

using MjModuleEntry = const MjModule* (*)();
