#pragma once

// Draws a ViewState into the current framebuffer. Owns the shader programs; shader files are
// re-read and rebuilt on request (hot reload) while the previous build keeps drawing.

#include "core/perturbation.hpp"
#include "core/state.hpp"
#include "gpu/program.hpp"

#include <array>
#include <filesystem>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace mj {

class FunctionRenderer; // the complex function view (formula surface)

enum class RenderOutput {
    color,  // display / PNG colours
    values, // RGBA32F, for testing against the CPU. 2D: (smooth escape count or -1, steps,
            // 0, 1); 3D: (t or -1, diffuse, shadow visibility, march steps)
};

// How the last draw of a 2D slice was computed.
enum class DrawMode {
    float32,      // absolute fp32 coordinates (slice2d.frag), or a 3D view
    double_float, // absolute coordinates in pairs of floats (slice2d.frag, MJ_DOUBLE_FLOAT)
    perturbation, // with the current reference (slice2d_perturb.frag)
    no_reference, // perturbation wanted, but no usable reference yet: drawn in pairs of
                  // floats where the GPU path has them, else in fp32
};

class Renderer {
public:
    Renderer(ShaderFiles shader_files, GlslTarget target,
             RenderOutput output = RenderOutput::color);
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    ~Renderer();

    // Re-read shader files and start background builds. Errors reading files are reported
    // through error(); the running programs stay in use.
    void reload_shaders();
    void poll();
    // Start building the programs `state` needs that are built on first use (draw() does
    // this too, and draws without them until they are ready).
    void prepare(const ViewState& state);
    // With background compiles only (parallel_shader_compile()): while nothing else builds,
    // starts building one of the variants a single feature away from what `state` uses, so
    // that switching a feature in the overlay finds its program ready. The viewer calls it
    // every frame; finishing such a build does not count as a new build_generation.
    void prewarm(const ViewState& state);
    // Block until no build is in flight (headless rendering). Returns error().
    std::string wait_for_shaders();
    // Whether the program that draws `state` is built and not being rebuilt, so that a draw
    // now shows `state` as it will look (prepare() starts the build; until then draw() falls
    // back to a simpler program or draws nothing). Deep views also need a reference.
    bool ready(const ViewState& state) const;

    struct DrawOptions {
        float jitter_x = 0.0f, jitter_y = 0.0f; // sub-pixel sample offset, pixels
        bool clear = true;                      // false when blending into an accumulation
        // Depth of field: lens samples first..first+count-1 of total; count 0 takes all of
        // lens.samples in this draw (offscreen), the viewer takes one per frame.
        int lens_first = 0, lens_count = 0, lens_total = 0;
        // Global illumination (lighting.gi) takes the same samples, lighting.gi_samples per
        // draw offscreen. The viewer sets this: its sample 0, the one shown while the view
        // moves, gets ambient occlusion instead of a bounce.
        bool preview_first = false;
        // The viewer's view is moving: 3D marches and shadow rays take k_preview_coarse times
        // longer steps and skip bisection. Iteration counts stay, they define the shape; an
        // image drawn without preview is the state's exactly.
        bool preview = false;
        // Only rows [row_begin, row_end) of the image (row_end 0: all of them); the viewer
        // spreads a slow sample over several frames this way. The pixels are the same as in
        // a whole draw.
        int row_begin = 0, row_end = 0;
        // Part of a larger image (gpu/tiled.hpp). The view's screen spans view_width x
        // view_height pixels; this framebuffer (width x height) holds those from (x, y) on,
        // which may lie outside the view (an export framed to show more than the view) and be
        // fractional. `image` is the rectangle (x0, y0, x1, y1) of all the pixels that make up
        // the image, so that what depends on the whole image (deep zoom's BLA table) is the
        // same in every part. The pixels are those of a whole draw of the image.
        struct Region {
            double view_width = 0.0, view_height = 0.0;
            double x = 0.0, y = 0.0;
            std::array<double, 4> image{};
        };
        std::optional<Region> region; // none: the framebuffer is the whole view
    };
    static constexpr float k_preview_coarse = 2.0f;
    void draw(const ViewState& state, int width, int height, DrawOptions options);
    void draw(const ViewState& state, int width, int height) { draw(state, width, height, {}); }
    // Stretches `texture` over the current framebuffer, width x height (gpu/accumulator).
    void present(GLuint texture, int width, int height);
    // Counts finished shader builds, so a cached image can tell it is stale.
    int build_generation() const { return build_generation_; }
    DrawMode last_draw_mode() const { return last_mode_; }
    // Whether the last draw drew nothing: its program was still being built.
    bool last_draw_empty() const { return last_empty_; }
    // For passes drawn elsewhere (gpu/bloom): the k_programs program `index` (0 while it
    // builds), a uniform's location in it, and one triangle covering the viewport.
    GLuint program(int index) const { return programs_[index].id(); }
    GLint location(int index, int uniform) const { return locations_[index][uniform]; }
    void draw_fullscreen() const;

    // The reference orbit for deep zoom (core/perturbation.hpp), uploaded as a texture. A 2D
    // view with use_perturbation(state) is drawn with it when reference_fit is not `none`.
    // The viewer computes references in the background; offscreen.hpp computes them on demand.
    void set_reference(std::shared_ptr<const ReferenceOrbit> reference);
    const std::shared_ptr<const ReferenceOrbit>& reference() const { return reference_; }

    // Files the current programs were built from (for the file watcher).
    const std::vector<std::filesystem::path>& shader_files() const { return shader_files_; }
    const ShaderFiles& shader_source() const { return shader_source_; }
    std::string error() const;
    bool building() const;
    double last_build_seconds() const;

    // Uniform names, one table for all programs; a program lacking one gets location -1,
    // which glUniform* ignores.
    enum Uniform {
        u_origin,
        u_eye,
        u_axes,
        u_scale,
        u_resolution,
        u_max_iterations,
        u_bailout2,
        u_palette,
        u_tan_half_fov,
        u_max_distance,
        u_bound_radius,
        u_max_steps,
        u_step,
        u_shading_iterations,
        u_shadow_steps,
        u_shadow_bias,
        u_detail_scale,
        u_surface_glow,
        u_flags,
        u_light,
        u_light_radius,
        u_scale_exp,
        u_offset,
        u_orbit,
        u_orbit_shift,
        u_orbit_layout,
        u_palette_style,
        u_color_mode,
        u_smooth_scale,
        u_mono_color,
        u_palette_point,
        u_exposure,
        u_contrast,
        u_saturation,
        u_tone_mapping,
        u_vignette,
        u_jitter,
        u_image,
        u_material,
        u_material_params,
        u_bounces,
        u_floor_mode,
        u_floor_params,
        u_floor_color,
        u_divider,
        u_divider_offset,
        u_projection,
        u_morph,
        u_distortion,
        u_aperture,
        u_focus_distance,
        u_lens,
        u_chromatic,
        u_unblocked,
        u_ghost_palette,
        u_ghost_rays,
        u_period,
        u_period_epsilon,
        u_trap_mode,
        u_trap,
        u_trap_mix,
        u_lines,
        u_lines_params,
        u_lines_color,
        u_lighting,
        u_sky,
        u_gi_sample,
        u_glow,
        u_glow_color,
        u_fog,
        u_fog_color,
        u_bloom,
        u_texel,
        u_bloom_image,
        u_bla,
        u_bla_tree,
        u_bla_min_level,
        u_coarse,
        u_tile,
        u_fixed,
        u_julia,
        u_power,
        u_origin_low,
        uniform_count
    };

private:
    static constexpr int k_program_count = std::size(k_programs);

    void build_program(int index);
    void request(int index);
    // The BLA table for the current reference and a view whose largest |dc| is `max_dc`:
    // rebuilt and uploaded when it does not cover max_dc or covers far more.
    void update_bla(double max_dc);

    ShaderFiles shader_source_;
    GlslTarget target_;
    RenderOutput output_;
    Program programs_[k_program_count];
    bool wanted_[k_program_count] = {};    // built (or building); variants only once used
    bool prewarmed_[k_program_count] = {}; // built by prewarm() and not asked for since
    int build_generation_ = 0;
    GLint locations_[k_program_count][uniform_count];
    GLuint empty_vao_ = 0;
    GLuint orbit_texture_ = 0;
    int orbit_shift_ = 0;
    bool orbit_uploaded_ = false;
    GLuint bla_texture_ = 0;
    BlaTable bla_;                                  // uploaded to bla_texture_
    const ReferenceOrbit* bla_reference_ = nullptr; // what bla_ was built from
    std::shared_ptr<const ReferenceOrbit> reference_;
    DrawMode last_mode_ = DrawMode::float32;
    bool last_empty_ = false;
    std::vector<std::filesystem::path> shader_files_;
    std::string assemble_error_;
    std::unique_ptr<FunctionRenderer> function_;
};

} // namespace mj
