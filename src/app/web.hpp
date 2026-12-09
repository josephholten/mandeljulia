#pragma once

// The browser side of the web build (Emscripten only): the page URL carries a state, files
// go out as downloads. Everything else (preloaded states, MEMFS, drops) is plain files.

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

} // namespace mj::web
