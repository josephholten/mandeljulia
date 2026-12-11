#pragma once

// The browser side of the web build (Emscripten only): the page URL carries a state, files
// go out as downloads and come in through the browser's file chooser. Everything else
// (preloaded states, MEMFS, drops) is plain files.

#include <filesystem>
#include <string>

namespace mj::web {

// ?name=value in the page URL; empty if absent.
std::string query_parameter(const char* name);
// A state link: the page URL's #fragment, decoded; empty if there is none.
std::string state_from_link();
// Puts `json` (a full state) into the URL as a link, keeping only what differs from
// `default_json`, and copies the link to the clipboard.
void set_link(const std::string& json, const std::string& default_json);
// The GPU's name, which WebGL hides behind GL_RENDERER (e.g. "WebKit WebGL").
std::string gpu_name();
// Offers a file from the in-memory file system as a download.
void download(const std::filesystem::path& file, const char* mime_type);
// Shows the browser's file chooser for a state, path or PNG. The chosen file is copied into
// the in-memory file system and comes back from opened_file() on a later frame.
void choose_file();
// The file chosen since the last call, once; empty if none.
std::filesystem::path opened_file();
// The same for a state or PNG to take a look from (core/looks.hpp), which comes back from
// look_file().
void choose_look_file();
std::filesystem::path look_file();
// The settings (core/settings.hpp) in localStorage, as JSON text; empty if there are none or
// the browser refuses storage (private mode). store_settings returns false if it refused.
std::string load_settings();
bool store_settings(const std::string& json);
// The same for the saved views (core/view_store.hpp: TextViewStore), under "mj.views".
std::string load_views();
bool store_views(const std::string& json);
// Whether the page holds the pointer lock that mouse look asks for. The browser grants it
// only after a key press or click, and ends it itself on Esc.
bool pointer_locked();

} // namespace mj::web
