#pragma once

// Files compiled into the executable (cmake/Embed.cmake): shaders and licence texts, so a
// release is one self-contained binary.

#include <span>
#include <string_view>

namespace mj {

struct EmbeddedFile {
    std::string_view name;
    std::string_view data;
};

std::span<const EmbeddedFile> embedded_shaders();  // shaders/*, named relative to shaders/
std::span<const EmbeddedFile> embedded_licenses(); // third-party licences (app only)

} // namespace mj
