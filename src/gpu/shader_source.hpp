#pragma once

// GLSL assembly: version header per target, defines, and `#include "file"` resolved relative
// to the shader root. Each file gets a source-string number via `#line <n> <file>`, so driver
// errors can be mapped back to file:line.

#include "core/state.hpp"

#include <array>
#include <filesystem>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mj {

enum class GlslTarget {
    gl460, // desktop OpenGL 4.6 core
    gl410, // OpenGL 4.1 core: macOS
    es300, // OpenGL ES 3.0 / WebGL2
};

// Where shader files are read from: a directory (editable, hot-reloaded) or the copies
// compiled into the executable.
class ShaderFiles {
public:
    static ShaderFiles directory(std::filesystem::path root) {
        return ShaderFiles(std::move(root));
    }
    static ShaderFiles embedded() { return ShaderFiles({}); }
    // The usual choice: `requested` if given; else the source tree this binary was built from,
    // if it still exists (development builds, MJ_SOURCE_SHADERS); else the built-in copies.
    static ShaderFiles find(const std::filesystem::path& requested);

    Result<std::string> read(const std::filesystem::path& file) const;
    // The file on disk, for the file watcher; nothing when embedded.
    std::optional<std::filesystem::path> disk_path(const std::filesystem::path& file) const;
    // For the overlay: the directory, or "built in".
    std::string description() const;

private:
    explicit ShaderFiles(std::filesystem::path root) : root_(std::move(root)) {}
    std::filesystem::path root_; // empty: embedded
};

struct ShaderSource {
    std::string text;
    std::vector<std::filesystem::path> files; // index = GLSL source-string number
};

Result<ShaderSource> assemble_shader(const ShaderFiles& files, const std::filesystem::path& file,
                                     GlslTarget target, std::span<const std::string> defines = {});

// Replace "<n>:<line>" / "<n>(<line>)" source-string references in a driver log by file names.
std::string map_log_to_files(const std::string& log, const ShaderSource& source);

// Every shader program the renderer uses; shared with the shader validation test.
struct ProgramSpec {
    const char* name = nullptr;
    const char* vertex = nullptr;
    const char* fragment = nullptr;
    const char* define = nullptr; // a variant of `fragment`: "NAME value", or none
};

// Features compiled into variants of raymarch3d.frag, each one bit: a state that needs some
// of them is drawn with k_programs[3 + the sum of their bits], built on first use.
struct ProgramFeature {
    int bit;
    const char* name;   // in the program's name
    const char* define; // defined as 1
};
inline constexpr ProgramFeature k_raymarch_features[] = {
    {1, "optics", "MJ_OPTICS"},        // Jan's materials and floor (optics.glsl)
    {2, "lens", "MJ_LENS"},            // his lens (lens.glsl)
    {4, "ghost", "MJ_GHOST"},          // his ghost colouring
    {8, "ghostrays", "MJ_GHOST_RAYS"}, // his ghost-ray overlay (ghost_rays.glsl)
    {16, "lighting", "MJ_LIGHTING"},   // AO, soft shadows, GI (lighting.glsl)
};
inline constexpr int k_raymarch_variants = 1 << std::size(k_raymarch_features);

namespace detail {

struct VariantText {
    char name[96]{};
    char define[192]{};
};

constexpr void append(char* out, const char* text) {
    while (*out) ++out;
    while (*text) *out++ = *text++;
}

constexpr std::array<VariantText, k_raymarch_variants> variant_texts() {
    std::array<VariantText, k_raymarch_variants> texts{};
    for (int variant = 1; variant < k_raymarch_variants; ++variant) {
        VariantText& text = texts[variant];
        append(text.name, "raymarch3d");
        for (const ProgramFeature& feature : k_raymarch_features) {
            if (!(variant & feature.bit)) continue;
            append(text.name, "_");
            append(text.name, feature.name);
            if (text.define[0]) append(text.define, "\n#define ");
            append(text.define, feature.define);
            append(text.define, " 1");
        }
    }
    return texts;
}
inline constexpr auto k_variant_texts = variant_texts();

constexpr auto programs() {
    std::array<ProgramSpec, 3 + k_raymarch_variants + 4> specs{{
        {"slice2d", "fullscreen.vert", "slice2d.frag"},
        {"raymarch3d", "fullscreen.vert", "raymarch3d.frag"},
        {"slice2d_perturb", "fullscreen.vert", "slice2d_perturb.frag"},
        {"present", "fullscreen.vert", "present.frag"}, // Renderer::present
    }};
    for (int variant = 1; variant < k_raymarch_variants; ++variant)
        specs[3 + variant] = {k_variant_texts[variant].name, "fullscreen.vert", "raymarch3d.frag",
                              k_variant_texts[variant].define};
    // atmosphere.bloom (gpu/bloom.cpp), found by name with program_index:
    specs[3 + k_raymarch_variants] = {"bloom_down", "fullscreen.vert", "bloom_down.frag"};
    specs[4 + k_raymarch_variants] = {"bloom_up", "fullscreen.vert", "bloom_up.frag"};
    specs[5 + k_raymarch_variants] = {"bloom_present", "fullscreen.vert", "bloom_present.frag"};
    // The 2D slice in pairs of floats (core/perturbation.hpp, SlicePath::double_float):
    specs[6 + k_raymarch_variants] = {"slice2d_double", "fullscreen.vert", "slice2d.frag",
                                      "MJ_DOUBLE_FLOAT 1"};
    return specs;
}

} // namespace detail

// The renderer draws ViewState::slice_dim 2 with the first, slice2d_double or the third
// (core/perturbation.hpp, slice_path), and 3 with the second or one of its variants.
inline constexpr auto k_programs = detail::programs();

// The complex function view's programs (gpu/function_renderer.*): the 2D phase portrait and
// the 3D mesh. Both stages are built with the defines MJ_Z(u) and MJ_W(u), the user's
// expressions translated to GLSL (core/expression.hpp).
inline constexpr ProgramSpec k_function_programs[] = {
    {"function2d", "fullscreen.vert", "function2d.frag"},
    {"function3d", "function3d.vert", "function3d.frag"},
};

// The k_programs index of the program called `name`, -1 if none.
constexpr int program_index(std::string_view name) {
    for (int i = 0; i < static_cast<int>(std::size(k_programs)); ++i)
        if (name == k_programs[i].name) return i;
    return -1;
}

// Programs of the command-line tools, which build their own; validated like k_programs.
inline constexpr ProgramSpec k_tool_programs[] = {
    {"voxel_field", "fullscreen.vert", "voxel_field.frag"}, // mjmesh
};

} // namespace mj
