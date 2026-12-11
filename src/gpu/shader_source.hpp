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

// The orbit maps besides the complex pair's (Algebra after `none`, in order): each has a block
// of programs of its own after the complex pair's, its slice2d and raymarch3d variants built
// with MJ_ORBIT4 and its defines (shaders/algebra.glsl); the complex pair variants with MJ_PAIR.
struct ProgramAlgebra {
    const char* name;
    const char* define; // defined as 1
};
inline constexpr ProgramAlgebra k_program_algebras[] = {
    {"quaternion", "MJ_QUATERNION"},
    {"bicomplex", "MJ_BICOMPLEX"},
    {"power", "MJ_PAIR 1\n#define MJ_POWER"},
    {"burning_ship", "MJ_PAIR 1\n#define MJ_BURNING_SHIP"},
    {"tricorn", "MJ_PAIR 1\n#define MJ_TRICORN"},
    {"bristorbrot", "MJ_BRISTORBROT"},
};
inline constexpr int k_algebra_count = 1 + static_cast<int>(std::size(k_program_algebras));
static_assert(static_cast<int>(Algebra::quaternion) == 1 &&
              static_cast<int>(Algebra::bicomplex) == 2 && static_cast<int>(Algebra::power) == 3 &&
              static_cast<int>(Algebra::burning_ship) == 4 &&
              static_cast<int>(Algebra::tricorn) == 5 &&
              static_cast<int>(Algebra::bristorbrot) == 6 && k_algebra_count == 7);

namespace detail {

struct VariantText {
    char name[96]{};
    char define[256]{};
};

constexpr void append(char* out, const char* text) {
    while (*out) ++out;
    while (*text) *out++ = *text++;
}

// The programs of algebra a (0: the complex pair): slice2d at variant -1, then raymarch3d.
constexpr VariantText variant_text(int algebra, int variant) {
    VariantText text;
    append(text.name, variant < 0 ? "slice2d" : "raymarch3d");
    if (algebra > 0) {
        append(text.name, "_");
        append(text.name, k_program_algebras[algebra - 1].name);
        append(text.define, "MJ_ORBIT4 1\n#define ");
        append(text.define, k_program_algebras[algebra - 1].define);
        append(text.define, " 1");
    }
    for (const ProgramFeature& feature : k_raymarch_features) {
        if (variant < 0 || !(variant & feature.bit)) continue;
        append(text.name, "_");
        append(text.name, feature.name);
        if (text.define[0]) append(text.define, "\n#define ");
        append(text.define, feature.define);
        append(text.define, " 1");
    }
    return text;
}

inline constexpr int k_algebra_block = k_raymarch_variants + 1;
// The complex pair's programs: slice2d, raymarch3d, slice2d_perturb, present, the raymarch3d
// variants, three bloom passes and slice2d_double; then the algebras' blocks.
inline constexpr int k_slice2d_double = 3 + k_raymarch_variants + 3;
inline constexpr int k_first_algebra_program = k_slice2d_double + 1;

constexpr auto variant_texts() {
    std::array<VariantText, k_first_algebra_program + (k_algebra_count - 1) * k_algebra_block>
        texts{};
    for (int variant = 1; variant < k_raymarch_variants; ++variant)
        texts[3 + variant] = variant_text(0, variant);
    for (int a = 1; a < k_algebra_count; ++a)
        for (int variant = -1; variant < k_raymarch_variants; ++variant)
            texts[k_first_algebra_program + (a - 1) * k_algebra_block + 1 + variant] =
                variant_text(a, variant);
    return texts;
}
inline constexpr auto k_variant_texts = variant_texts();

constexpr auto programs() {
    std::array<ProgramSpec, k_variant_texts.size()> specs{{
        {"slice2d", "fullscreen.vert", "slice2d.frag"},
        {"raymarch3d", "fullscreen.vert", "raymarch3d.frag"},
        {"slice2d_perturb", "fullscreen.vert", "slice2d_perturb.frag"},
        {"present", "fullscreen.vert", "present.frag"}, // Renderer::present
    }};
    for (int variant = 1; variant < k_raymarch_variants; ++variant)
        specs[3 + variant] = {k_variant_texts[3 + variant].name, "fullscreen.vert",
                              "raymarch3d.frag", k_variant_texts[3 + variant].define};
    // atmosphere.bloom (gpu/bloom.cpp), found by name with program_index:
    specs[3 + k_raymarch_variants] = {"bloom_down", "fullscreen.vert", "bloom_down.frag"};
    specs[4 + k_raymarch_variants] = {"bloom_up", "fullscreen.vert", "bloom_up.frag"};
    specs[5 + k_raymarch_variants] = {"bloom_present", "fullscreen.vert", "bloom_present.frag"};
    // The complex pair's 2D slice in pairs of floats (core/perturbation.hpp, slice_path):
    specs[k_slice2d_double] = {"slice2d_double", "fullscreen.vert", "slice2d.frag",
                               "MJ_DOUBLE_FLOAT 1"};
    for (int i = k_first_algebra_program; i < static_cast<int>(specs.size()); ++i) {
        const bool slice = (i - k_first_algebra_program) % k_algebra_block == 0;
        specs[i] = {k_variant_texts[i].name, "fullscreen.vert",
                    slice ? "slice2d.frag" : "raymarch3d.frag", k_variant_texts[i].define};
    }
    return specs;
}

} // namespace detail

// The renderer draws ViewState::slice_dim 2 of z^2 + c with the first, slice2d_double or the
// third (core/perturbation.hpp, slice_path), and 3 with the second or one of its variants; any
// other formula with its algebra's block.
inline constexpr auto k_programs = detail::programs();

// The k_programs index of algebra a's (0: the complex pair) slice2d program (variant -1) or of
// its raymarch3d variant (feature bits, k_raymarch_features).
constexpr int formula_program(int algebra, int variant) {
    if (algebra == 0) return variant < 0 ? 0 : variant == 0 ? 1 : 3 + variant;
    return detail::k_first_algebra_program + (algebra - 1) * detail::k_algebra_block + 1 + variant;
}

// The feature bits of raymarch3d program `index`, -1 for other programs.
constexpr int raymarch_variant(int index) {
    if (index == 1) return 0;
    if (index >= 4 && index < 3 + k_raymarch_variants) return index - 3;
    if (index < detail::k_first_algebra_program) return -1;
    return (index - detail::k_first_algebra_program) % detail::k_algebra_block - 1;
}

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
    {"voxel_field_quaternion", "fullscreen.vert", "voxel_field.frag",
     "MJ_ORBIT4 1\n#define MJ_QUATERNION 1"},
    {"voxel_field_bicomplex", "fullscreen.vert", "voxel_field.frag",
     "MJ_ORBIT4 1\n#define MJ_BICOMPLEX 1"},
    {"voxel_field_burning_ship", "fullscreen.vert", "voxel_field.frag",
     "MJ_ORBIT4 1\n#define MJ_PAIR 1\n#define MJ_BURNING_SHIP 1"},
    {"voxel_field_bristorbrot", "fullscreen.vert", "voxel_field.frag",
     "MJ_ORBIT4 1\n#define MJ_BRISTORBROT 1"},
};

} // namespace mj
