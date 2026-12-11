#pragma once

// Files compiled into the executable (cmake/Embed.cmake): shaders, licence texts and the
// example states, so a release is one self-contained binary.

#include <span>
#include <string_view>

namespace mj {

struct EmbeddedFile {
    std::string_view name;
    std::string_view data;
};

std::span<const EmbeddedFile> embedded_shaders();  // shaders/*, named relative to shaders/
std::span<const EmbeddedFile> embedded_licenses(); // third-party licences (app only)
// states/*.json as NAME and docs/tour/*.json as tour/NAME (core/image.hpp: load_example).
std::span<const EmbeddedFile> embedded_states();
// looks/*.json as NAME (core/looks.hpp: look_json).
std::span<const EmbeddedFile> embedded_looks();

} // namespace mj
