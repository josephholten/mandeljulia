#pragma once

// Draws the complex function view (formula "surface", core/function_view.hpp) for Renderer:
// the 2D phase portrait (function2d.frag) and the 3D mesh (function3d.vert/frag).
//
// The expressions are compiled into the programs as the defines MJ_Z(u) and MJ_W(u). When
// they change, the programs are rebuilt in the background and the previous build keeps
// drawing; an expression that does not parse keeps the last good one and is reported
// through error(), with its column.
//
// The mesh needs a depth buffer in the framebuffer (needs_depth). To blend into the viewer's
// running mean exactly once per pixel, it is drawn in two passes: depth only, then colour
// where the depth is equal; the background fills what the mesh leaves free.

#include "gpu/renderer.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace mj {

// Whether drawing `state` needs a depth attachment: the 3D view of a complex function.
bool needs_depth(const ViewState& state);

class FunctionRenderer {
public:
    // Files the programs are assembled from are appended to `shader_files` (file watcher).
    FunctionRenderer(const ShaderFiles& shader_source, GlslTarget target, RenderOutput output,
                     std::vector<std::filesystem::path>& shader_files);
    FunctionRenderer(const FunctionRenderer&) = delete;
    FunctionRenderer& operator=(const FunctionRenderer&) = delete;
    ~FunctionRenderer();

    // Parses the expressions if they changed, and starts building what `state` needs.
    void prepare(const ViewState& state);
    // `region`: the part of the view this framebuffer (width x height) holds.
    void draw(const ViewState& state, int width, int height,
              const Renderer::DrawOptions::Region& region, const Renderer::DrawOptions& options);

    void reload(); // shader files changed: rebuild the programs in use
    bool poll();   // finishes builds; true if a program changed
    bool building() const;
    bool ready(const ViewState& state) const; // see Renderer::ready
    double last_build_seconds() const;
    std::string error() const; // the expression's, else the programs' build errors

    enum Uniform {
        u_origin,
        u_axes,
        u_scale,
        u_center,
        u_resolution,
        u_jitter,
        u_tan_half_fov,
        u_domain,
        u_grid,
        u_tolerance,
        u_fourth_weight,
        u_pass,
        u_target,
        u_clip,
        u_bands,
        u_color,
        u_band,
        u_band_range,
        u_light_view,
        u_exposure,
        u_contrast,
        u_saturation,
        u_tone_mapping,
        u_vignette,
        u_tile,
        uniform_count
    };

private:
    static constexpr int k_program_count = std::size(k_function_programs);

    void set_expressions(const std::string& z, const std::string& w);
    void build(int index);
    void draw_mesh(GLint vertices);

    const ShaderFiles& shader_source_;
    GlslTarget target_;
    RenderOutput output_;
    std::vector<std::filesystem::path>& shader_files_;
    Program programs_[k_program_count];
    bool wanted_[k_program_count] = {};
    GLint locations_[k_program_count][uniform_count];
    GLuint empty_vao_ = 0;
    bool parsed_ = false;
    std::string z_text_, w_text_;      // the expressions last given
    std::vector<std::string> defines_; // of the last good ones; empty before any
    std::string expression_error_, assemble_error_;
};

} // namespace mj
