#include "gpu/renderer.hpp"

#include "gpu/function_renderer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <numbers>
#include <thread>

namespace mj {
namespace {

// clang-format off
constexpr const char* k_uniform_names[] = {
    "u_origin",         "u_eye",
    "u_axes",           "u_scale",
    "u_resolution",     "u_max_iterations",
    "u_bailout2",       "u_palette",
    "u_tan_half_fov",   "u_max_distance",
    "u_bound_radius",   "u_max_steps",
    "u_step",           "u_shading_iterations",
    "u_shadow_steps",   "u_shadow_bias",
    "u_detail_scale",   "u_surface_glow",
    "u_flags",          "u_light",
    "u_light_radius",   "u_scale_exp",
    "u_offset",         "u_orbit",
    "u_orbit_shift",    "u_orbit_layout",
    "u_palette_style",  "u_color_mode",
    "u_smooth_scale",   "u_mono_color",
    "u_palette_point",  "u_exposure",
    "u_contrast",       "u_saturation",
    "u_tone_mapping",   "u_vignette",
    "u_jitter",         "u_image",
    "u_material",       "u_material_params",
    "u_bounces",        "u_floor_mode",
    "u_floor_params",   "u_floor_color",
    "u_divider",        "u_divider_offset",
    "u_projection",     "u_morph",
    "u_distortion",     "u_aperture",
    "u_focus_distance", "u_lens",
    "u_chromatic",      "u_unblocked",
    "u_ghost_palette",  "u_ghost_rays",
    "u_period",         "u_period_epsilon",
    "u_trap_mode",      "u_trap",
    "u_trap_mix",       "u_lines",
    "u_lines_params",   "u_lines_color",
    "u_lighting",       "u_sky",
    "u_gi_sample",      "u_glow",
    "u_glow_color",     "u_fog",
    "u_fog_color",      "u_bloom",
    "u_texel",          "u_bloom_image",
    "u_bla",            "u_bla_tree",
    "u_bla_min_level",  "u_coarse",
    "u_tile",           "u_fixed",
    "u_julia",          "u_power",
    "u_origin_low",
};
// clang-format on
static_assert(std::size(k_uniform_names) == Renderer::uniform_count);

// Iteration steps per GPU submission at most, counting every pixel as iterating to the limit:
// ~0.1 s on a Radeon 780M, so a GPU ten times slower still stays below the timeouts.
constexpr double k_band_steps = 4e9;

constexpr int k_slice2d_double = program_index("slice2d_double");
static_assert(k_slice2d_double > 2);

// Bits of u_flags in raymarch3d.frag.
constexpr int k_flag_distance = 1, k_flag_bisect = 2, k_flag_mid_guard = 4,
              k_flag_escape_normal = 8, k_flag_smooth = 16, k_flag_divider = 32,
              k_flag_escape_parameter = 64, k_flag_flat_cut = 128;

// Pixels per GPU submission at most for a 3D view, counting each traced ray of a pixel:
// ~0.1 s on a Radeon 780M for Jan's default view.
constexpr double k_band_rays = 4e6;

// Jan's materials and floor need the raymarch3d_optics program.
bool needs_optics(const ViewState& state) {
    return state.slice_dim == 3 &&
           (state.material.mode != MaterialMode::standard || state.floor.enabled);
}

// Jan's smooth colouring; ghost colouring replaces it.
bool smooth_colouring(const ViewState& state) {
    return state.surface.smooth && state.surface.color_mode != ColorMode::ghost;
}

// Jan's lens needs a raymarch3d_lens program.
bool needs_lens(const ViewState& state) {
    const Lens& l = state.lens;
    return state.slice_dim == 3 &&
           (l.projection != Projection::perspective || l.distortion != 0.0 || l.depth_of_field ||
            l.chromatic_aberration > 0.0);
}

// Jan's ghost-ray overlay needs a raymarch3d_*ghostrays program.
bool needs_ghost_rays(const ViewState& state) {
    return state.slice_dim == 3 && state.ghost_rays.enabled && state.ghost_rays.strength > 0.0;
}

// Ambient occlusion, soft shadows and global illumination need a lighting program.
bool needs_lighting(const ViewState& state) {
    const Lighting& l = state.lighting;
    return state.slice_dim == 3 && (l.ao || l.soft_shadows || l.gi);
}

// Bits of the raymarch3d variants (k_raymarch_features).
constexpr int k_variant_optics = 1, k_variant_lens = 2, k_variant_ghost = 4,
              k_variant_ghost_rays = 8, k_variant_lighting = 16;
static_assert(k_raymarch_features[1].bit == k_variant_lens &&
              k_raymarch_features[3].bit == k_variant_ghost_rays &&
              k_raymarch_features[4].bit == k_variant_lighting);

// Whether k_programs[index] is a raymarch3d variant with feature `bit`.
bool has_variant(int index, int bit) {
    const int variant = raymarch_variant(index);
    return variant >= 0 && (variant & bit) != 0;
}

// The block of programs of the state's formula (k_program_algebras; 0: the complex pair).
int algebra_index(const ViewState& state) {
    return static_cast<int>(algebra(state));
}

int raymarch_features(const ViewState& state) {
    return (needs_optics(state) ? k_variant_optics : 0) | (needs_lens(state) ? k_variant_lens : 0) |
           (state.surface.color_mode == ColorMode::ghost ? k_variant_ghost : 0) |
           (needs_ghost_rays(state) ? k_variant_ghost_rays : 0) |
           (needs_lighting(state) ? k_variant_lighting : 0);
}

// The program `state` is drawn with when everything is built, perturbation aside (it also
// needs a reference): k_programs index.
int wanted_program(const ViewState& state) {
    if (state.slice_dim != 3 && slice_path(state) == SlicePath::double_float)
        return k_slice2d_double;
    return formula_program(algebra_index(state),
                           state.slice_dim == 3 ? raymarch_features(state) : -1);
}

// Rays per pixel at most in one pass, relative to the plain 3D view.
double rays_per_pixel(const ViewState& state) {
    const Lighting& l = state.lighting;
    const double lighting =
        needs_lighting(state)
            ? (l.ao || l.gi ? 0.5 : 0.0) + (l.soft_shadows ? 1.0 : 0.0) + (l.gi ? 2.0 : 0.0)
            : 0.0;
    return (needs_optics(state) ? 2.0 + state.material.bounces : 1.0) +
           (needs_ghost_rays(state) ? 2.0 * state.ghost_rays.count : 0.0) + lighting;
}

// surface.lines as bits of world coordinates (coloring.glsl), without those constant in the
// slice: on them every point would lie on a line or none would.
int line_mask(const ViewState& state) {
    const Lines& lines = state.surface.lines;
    if (!lines.enabled || lines.width <= 0.0) return 0;
    const int wanted = lines.coordinates == LineCoordinates::c    ? 0b1100
                       : lines.coordinates == LineCoordinates::z0 ? 0b0011
                                                                  : 0b1111;
    int mask = 0;
    for (int k = 0; k < 4; ++k) {
        double along = 0.0;
        for (int i = 0; i < 3; ++i) along += state.frame.axes[i][k] * state.frame.axes[i][k];
        if ((wanted >> k & 1) && along > 1e-10) mask |= 1 << k;
    }
    return mask;
}

// Extra iterations per pixel of the period colouring (period.glsl), at most.
double period_iterations(const ViewState& state) {
    const Period& p = state.surface.period;
    return state.surface.color_mode == ColorMode::period ? p.iterations + p.max_period : 0.0;
}

float to_float(double x) {
    // Squared bailouts may exceed the float range; keep them finite.
    return static_cast<float>(std::clamp(x, -double(std::numeric_limits<float>::max()),
                                         double(std::numeric_limits<float>::max())));
}

void uniform(GLint location, const Vec4& v) {
    glUniform4f(location, to_float(v[0]), to_float(v[1]), to_float(v[2]), to_float(v[3]));
}

} // namespace

Renderer::Renderer(ShaderFiles shader_files, GlslTarget target, RenderOutput output)
    : shader_source_(std::move(shader_files)), target_(target), output_(output) {
    std::ranges::fill(&locations_[0][0], &locations_[0][0] + std::size(locations_) * uniform_count,
                      -1);
    for (int i = 0; i < k_program_count; ++i) wanted_[i] = k_programs[i].define == nullptr;
    enable_parallel_shader_compile();
    glGenVertexArrays(1, &empty_vao_); // core profile: drawing needs a bound VAO
    function_ = std::make_unique<FunctionRenderer>(shader_source_, target_, output_, shader_files_);
    reload_shaders();
}

Renderer::~Renderer() {
    if (empty_vao_) glDeleteVertexArrays(1, &empty_vao_);
    if (orbit_texture_) glDeleteTextures(1, &orbit_texture_);
    if (bla_texture_) glDeleteTextures(1, &bla_texture_);
}

void Renderer::set_reference(std::shared_ptr<const ReferenceOrbit> reference) {
    if (reference == reference_) return;
    reference_ = std::move(reference);
    orbit_uploaded_ = false;
    bla_reference_ = nullptr;
    if (!reference_) return;
    // Rows of 2^shift texels: 1D textures are too short for long orbits.
    GLint max_size = 2048;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_size);
    orbit_shift_ = 12;
    while ((1 << orbit_shift_) > max_size) --orbit_shift_;
    const int width = 1 << orbit_shift_;
    const int length = reference_->length();
    const int height = (length + width - 1) / width;
    if (height > max_size) return; // ~10^8 iterations: drawn in fp32
    // (re, im, 0) as floats, or (mantissa re, mantissa im, k) for 0 < |Z| < 2^-60, which
    // floats cannot hold to full precision deep in a minibrot (slice2d_perturb.frag).
    std::vector<float> texels(4 * static_cast<size_t>(width) * height, 0.0f);
    for (int i = 0; i < length; ++i) {
        const double re = reference_->orbit[2 * i], im = reference_->orbit[2 * i + 1];
        const double magnitude = std::max(std::abs(re), std::abs(im));
        const int k = magnitude == 0.0 || magnitude >= 0x1p-60 ? 0 : std::ilogb(magnitude);
        texels[4 * i] = static_cast<float>(std::ldexp(re, -k));
        texels[4 * i + 1] = static_cast<float>(std::ldexp(im, -k));
        texels[4 * i + 2] = static_cast<float>(k);
    }
    if (!orbit_texture_) glGenTextures(1, &orbit_texture_);
    glBindTexture(GL_TEXTURE_2D, orbit_texture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, width, height, 0, GL_RGBA, GL_FLOAT, texels.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    orbit_uploaded_ = true;
}

void Renderer::update_bla(double max_dc) {
    // Built with some room, so that a view moving or zooming out a little keeps its table;
    // one that zooms in rebuilds after halving its |dc| (smaller c, longer valid steps).
    constexpr double k_room = 1.25;
    if (bla_reference_ == reference_.get() && max_dc <= bla_.max_dc && max_dc >= 0.5 * bla_.max_dc)
        return;
    bla_ = build_bla(*reference_, k_room * max_dc);
    bla_reference_ = reference_.get();
    const int width = 1 << orbit_shift_;
    const int texels = static_cast<int>(bla_.texels.size() / 4);
    const int height = std::max(1, (texels + width - 1) / width);
    GLint max_size = 2048;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_size);
    if (height > max_size) {
        bla_.steps[0] = bla_.steps[1] = 0; // drawn without
        return;
    }
    std::vector<float> data(4 * static_cast<size_t>(width) * height, 0.0f);
    std::ranges::copy(bla_.texels, data.begin());
    if (!bla_texture_) glGenTextures(1, &bla_texture_);
    glBindTexture(GL_TEXTURE_2D, bla_texture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, width, height, 0, GL_RGBA, GL_FLOAT, data.data());
    glBindTexture(GL_TEXTURE_2D, 0);
}

void Renderer::reload_shaders() {
    assemble_error_.clear();
    for (int i = 0; i < k_program_count; ++i)
        if (wanted_[i]) build_program(i);
    function_->reload();
}

void Renderer::build_program(int index) {
    const ProgramSpec& spec = k_programs[index];
    std::vector<std::string> defines;
    if (output_ == RenderOutput::values) defines.push_back("MJ_OUTPUT_VALUES 1");
    if (spec.define) defines.emplace_back(spec.define);
    auto vertex = assemble_shader(shader_source_, spec.vertex, target_);
    auto fragment = assemble_shader(shader_source_, spec.fragment, target_, defines);
    if (!vertex || !fragment) {
        assemble_error_ = !vertex ? vertex.error().message : fragment.error().message;
        return;
    }
    for (const ShaderSource* source : {&*vertex, &*fragment})
        for (const auto& file : source->files)
            if (std::ranges::find(shader_files_, file) == shader_files_.end())
                shader_files_.push_back(file);
    programs_[index].build(std::move(*vertex), std::move(*fragment));
}

void Renderer::request(int index) {
    prewarmed_[index] = false;
    if (wanted_[index]) return;
    wanted_[index] = true;
    build_program(index);
}

void Renderer::prepare(const ViewState& state) {
    if (state.formula == Formula::surface) return function_->prepare(state);
    request(wanted_program(state));
    // Every 2D view of z^2 + c, so that zooming past k_perturbation_scale finds it built and
    // it can stand in for perturbation until a reference arrives.
    if (k_have_double_float && state.slice_dim == 2 && algebra(state) == Algebra::none)
        request(k_slice2d_double);
}

void Renderer::prewarm(const ViewState& state) {
    if (!parallel_shader_compile() || building()) return;
    if (state.formula == Formula::surface || state.slice_dim != 3) return;
    const int variant = raymarch_features(state);
    for (const ProgramFeature& feature : k_raymarch_features) {
        const int other = variant ^ feature.bit;
        const int other_index = formula_program(algebra_index(state), other);
        if (wanted_[other_index]) continue;
        wanted_[other_index] = prewarmed_[other_index] = true;
        build_program(other_index);
        return; // one at a time, so a program the view needs never waits behind several
    }
}

void Renderer::poll() {
    for (int i = 0; i < k_program_count; ++i) {
        if (!programs_[i].poll()) continue;
        if (!prewarmed_[i]) ++build_generation_; // a prewarmed program changes no image yet
        for (int u = 0; u < uniform_count; ++u)
            locations_[i][u] = glGetUniformLocation(programs_[i].id(), k_uniform_names[u]);
    }
    if (function_->poll()) ++build_generation_;
}

std::string Renderer::wait_for_shaders() {
    while (building()) {
        poll();
        if (building()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return error();
}

bool Renderer::ready(const ViewState& state) const {
    if (state.formula == Formula::surface) return function_->ready(state);
    const int index = state.slice_dim != 3 && slice_path(state) == SlicePath::perturbation
                          ? 2
                          : wanted_program(state);
    return programs_[index].id() != 0 && !programs_[index].building();
}

bool Renderer::building() const {
    return std::ranges::any_of(programs_, &Program::building) || function_->building();
}

double Renderer::last_build_seconds() const {
    double seconds = 0.0;
    for (const Program& program : programs_)
        seconds = std::max(seconds, program.last_build_seconds());
    return std::max(seconds, function_->last_build_seconds());
}

std::string Renderer::error() const {
    if (!assemble_error_.empty()) return assemble_error_;
    std::string errors;
    for (const Program& program : programs_)
        if (!program.error().empty()) errors += (errors.empty() ? "" : "\n") + program.error();
    if (std::string function = function_->error(); !function.empty())
        errors += (errors.empty() ? "" : "\n") + function;
    return errors;
}

void Renderer::present(GLuint texture, int width, int height) {
    constexpr int index = 3;
    if (!programs_[index].id()) return;
    glViewport(0, 0, width, height);
    glUseProgram(programs_[index].id());
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    glUniform1i(locations_[index][u_image], 0);
    glUniform2f(locations_[index][u_resolution], static_cast<float>(width),
                static_cast<float>(height));
    glBindVertexArray(empty_vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void Renderer::draw_fullscreen() const {
    glBindVertexArray(empty_vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void Renderer::draw(const ViewState& state, int width, int height, DrawOptions options) {
    glViewport(0, 0, width, height);
    if (options.clear) {
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    const int row_begin = options.row_end > 0 ? std::clamp(options.row_begin, 0, height) : 0;
    const int row_end =
        options.row_end > 0 ? std::clamp(options.row_end, row_begin, height) : height;
    const int rows = row_end - row_begin;
    const DrawOptions::Region region = options.region.value_or(
        DrawOptions::Region{static_cast<double>(width),
                            static_cast<double>(height),
                            0.0,
                            0.0,
                            {0.0, 0.0, static_cast<double>(width), static_cast<double>(height)}});
    if (state.formula == Formula::surface) {
        last_mode_ = DrawMode::float32;
        last_empty_ = false;
        if (rows < height) {
            glEnable(GL_SCISSOR_TEST); // the depth clear and the mesh, both on those rows only
            glScissor(0, row_begin, width, rows);
        }
        function_->draw(state, width, height, region, options);
        glDisable(GL_SCISSOR_TEST);
        return;
    }
    const SlicePath path = slice_path(state);
    const bool deep = path == SlicePath::perturbation;
    const bool with_reference = deep && reference_ && orbit_uploaded_ &&
                                reference_fit(*reference_, state) != ReferenceFit::none;
    // The formula's plain 2D or 3D program while the one wanted builds.
    int index = formula_program(algebra_index(state), state.slice_dim == 3 ? 0 : -1);
    if (with_reference && programs_[2].id()) index = 2;
    prepare(state);
    if (programs_[wanted_program(state)].id() && index != 2) index = wanted_program(state);
    // Pairs of floats also stand in for perturbation until its reference arrives: just past
    // k_double_float_scale, where the viewer starts one, they are still close to exact, and
    // fp32 would be blocky.
    if (deep && index != 2 && programs_[k_slice2d_double].id()) index = k_slice2d_double;
    last_mode_ = index == 2                  ? DrawMode::perturbation
                 : deep                      ? DrawMode::no_reference
                 : index == k_slice2d_double ? DrawMode::double_float
                                             : DrawMode::float32;
    const Program& program = programs_[index];
    last_empty_ = !program.id();
    if (last_empty_) return;
    const GLint* loc = locations_[index];

    const Frame& f = state.frame;
    float axes[16];
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row)
            axes[4 * col + row] = static_cast<float>(f.axes[col][row]);

    glUseProgram(program.id());
    // TODO(deep zoom): fp32 absolute coordinates; switch to origin-relative deltas.
    uniform(loc[u_origin], to_vec4(f.origin));
    glUniformMatrix4fv(loc[u_axes], 1, GL_FALSE, axes);
    glUniform1f(loc[u_scale], to_float(f.scale));
    glUniform2f(loc[u_resolution], static_cast<float>(region.view_width),
                static_cast<float>(region.view_height));
    glUniform2f(loc[u_jitter], options.jitter_x, options.jitter_y);
    glUniform2f(loc[u_tile], static_cast<float>(region.x), static_cast<float>(region.y));
    glUniform1i(loc[u_max_iterations], state.max_iterations);
    glUniform2f(loc[u_palette], to_float(state.palette.frequency), to_float(state.palette.phase));
    if (algebra(state) != Algebra::none) {
        const bool julia = is_julia(state.formula);
        uniform(loc[u_fixed], julia ? state.fixed.c : state.fixed.z0);
        glUniform1i(loc[u_julia], julia ? 1 : 0);
        glUniform1i(loc[u_power], state.power);
    }

    const int lens_samples = !state.lens.depth_of_field ? 1
                             : options.lens_count > 0   ? options.lens_count
                                                        : state.lens.samples;
    if (state.slice_dim == 3) {
        const Raymarch& r = state.raymarch;
        const double tan_half_fov = std::tan(0.5 * r.fov * std::numbers::pi / 180.0);
        uniform(loc[u_eye], to_vec4(f.origin) + (-f.scale / tan_half_fov) * f.axes[2]);
        glUniform1f(loc[u_tan_half_fov], to_float(tan_half_fov));
        glUniform1f(loc[u_bailout2], to_float(r.bailout * r.bailout));
        glUniform1f(loc[u_max_distance], to_float(r.max_distance));
        glUniform1f(loc[u_bound_radius], to_float(r.bound_radius));
        glUniform1i(loc[u_max_steps], r.max_steps);
        glUniform1f(loc[u_step], to_float(r.step));
        glUniform1i(loc[u_shading_iterations], r.shading_iterations);
        glUniform1i(loc[u_shadow_steps], r.shadows ? r.shadow_steps : 0);
        glUniform1f(loc[u_shadow_bias], to_float(r.shadow_bias));
        glUniform1f(loc[u_detail_scale], to_float(r.detail_scale));
        glUniform1f(loc[u_surface_glow], to_float(r.surface_glow));
        glUniform1f(loc[u_coarse], options.preview ? k_preview_coarse : 1.0f);
        glUniform1i(loc[u_flags],
                    (r.march == MarchStep::distance ? k_flag_distance : 0) |
                        (r.refine == HitRefine::bisect && !options.preview ? k_flag_bisect : 0) |
                        (r.mid_guard ? k_flag_mid_guard : 0) |
                        (r.normal == SurfaceNormal::escape ? k_flag_escape_normal : 0) |
                        (smooth_colouring(state) ? k_flag_smooth : 0) |
                        (state.divider.enabled ? k_flag_divider : 0) |
                        (r.escape_radius == EscapeRadius::parameter ? k_flag_escape_parameter : 0) |
                        (state.divider.face == CutFace::flat ? k_flag_flat_cut : 0));
        {
            // The kept side as dot(p, n) >= offset, n a unit normal towards it (Jan: a
            // degenerate normal means +y).
            const Divider& d = state.divider;
            Vec4 n = d.normal;
            const double length = std::sqrt(dot(n, n));
            n = length > 1e-5 ? (d.keep_positive ? 1.0 : -1.0) / length * n
                              : Vec4{0.0, d.keep_positive ? 1.0 : -1.0, 0.0, 0.0};
            uniform(loc[u_divider], n);
            glUniform1f(loc[u_divider_offset], to_float(dot(n, d.point)));
            const bool light_kept =
                !d.enabled || dot(n, state.light.position) - dot(n, d.point) >= -1e-5;
            glUniform1f(loc[u_unblocked], light_kept ? 1.0f : 0.2f);
        }
        uniform(loc[u_light], state.light.position);
        glUniform1f(loc[u_light_radius], to_float(state.light.radius));
        const Surface& s = state.surface;
        glUniform1i(loc[u_palette_style], static_cast<int>(s.palette));
        glUniform1i(loc[u_color_mode], static_cast<int>(s.color_mode));
        glUniform1i(loc[u_ghost_palette], static_cast<int>(s.ghost_palette));
        glUniform1f(loc[u_smooth_scale], to_float(s.smooth_scale));
        glUniform3f(loc[u_mono_color], to_float(s.mono_color[0]), to_float(s.mono_color[1]),
                    to_float(s.mono_color[2]));
        uniform(loc[u_palette_point], s.palette_point);
        const Trap& trap = s.trap;
        glUniform3i(loc[u_trap_mode], static_cast<int>(trap.shape), trap.iteration ? 1 : 0,
                    trap.iterations);
        glUniform4f(loc[u_trap], to_float(trap.center_re), to_float(trap.center_im),
                    to_float(trap.radius), to_float(trap.scale));
        glUniform1f(loc[u_trap_mix], to_float(trap.mix));
        glUniform1i(loc[u_lines], line_mask(state));
        glUniform2f(loc[u_lines_params], to_float(s.lines.spacing), to_float(s.lines.width));
        glUniform3f(loc[u_lines_color], to_float(s.lines.color[0]), to_float(s.lines.color[1]),
                    to_float(s.lines.color[2]));
        const Camera& c = state.camera;
        glUniform1f(loc[u_exposure], to_float(std::exp2(c.exposure)));
        glUniform1f(loc[u_contrast], to_float(c.contrast));
        glUniform1f(loc[u_saturation], to_float(c.saturation));
        glUniform1i(loc[u_tone_mapping], static_cast<int>(c.tone_mapping));
        glUniform1f(loc[u_vignette], to_float(c.vignette));
        const Lens& lens = state.lens;
        glUniform1i(loc[u_projection], static_cast<int>(lens.projection));
        glUniform1f(loc[u_morph], to_float(lens.morph));
        glUniform1f(loc[u_distortion], to_float(lens.distortion));
        // A lens radius of aperture * F * tan(fov / 2) / 2 blurs a point at distance d into a
        // circle of aperture * |d - F| / d * height / 4 pixels: Jan's blur radius.
        glUniform1f(loc[u_aperture],
                    lens.depth_of_field
                        ? to_float(0.5 * lens.aperture * lens.focus_distance * tan_half_fov)
                        : 0.0f);
        glUniform1f(loc[u_focus_distance], to_float(lens.focus_distance));
        const Material& m = state.material;
        glUniform1i(loc[u_material], static_cast<int>(m.mode));
        glUniform4f(loc[u_material_params], to_float(m.roughness), to_float(m.ior),
                    to_float(m.reflection), to_float(m.transmission));
        glUniform1i(loc[u_bounces], m.bounces);
        const Floor& fl = state.floor;
        glUniform1i(loc[u_floor_mode], fl.enabled ? static_cast<int>(fl.mode) : -1);
        glUniform4f(loc[u_floor_params], to_float(fl.height), to_float(fl.roughness),
                    to_float(fl.reflection), fl.shadows ? 1.0f : 0.0f);
        glUniform3f(loc[u_floor_color], to_float(fl.color[0]), to_float(fl.color[1]),
                    to_float(fl.color[2]));
        const GhostRays& g = state.ghost_rays;
        glUniform3f(loc[u_ghost_rays], to_float(g.strength),
                    to_float(g.angle * std::numbers::pi / 180.0), static_cast<float>(g.count));
        const Lighting& li = state.lighting;
        // Ambient occlusion also stands in for global illumination in the viewer's preview.
        glUniform4f(loc[u_lighting], li.ao || li.gi ? to_float(li.ao_strength) : 0.0f,
                    to_float(li.ao_radius), li.soft_shadows ? to_float(li.softness) : 0.0f,
                    to_float(li.bounce));
        glUniform3f(loc[u_sky], to_float(li.sky_strength * li.sky_color[0]),
                    to_float(li.sky_strength * li.sky_color[1]),
                    to_float(li.sky_strength * li.sky_color[2]));
        const Atmosphere& a = state.atmosphere;
        glUniform4f(loc[u_glow], a.glow ? to_float(a.glow_strength) : 0.0f,
                    to_float(1.0 / a.glow_radius), static_cast<float>(a.glow_color_mode), 0.0f);
        glUniform3f(loc[u_glow_color], to_float(a.glow_color[0]), to_float(a.glow_color[1]),
                    to_float(a.glow_color[2]));
        // Fog from frame.scale / 2 in front of the point looked at, in units of frame.scale.
        glUniform2f(loc[u_fog], to_float(f.scale / tan_half_fov - 0.5 * f.scale),
                    a.fog ? to_float(a.fog_density / f.scale) : 0.0f);
        glUniform3f(loc[u_fog_color], to_float(a.fog_color[0]), to_float(a.fog_color[1]),
                    to_float(a.fog_color[2]));
    } else {
        glUniform1f(loc[u_bailout2], to_float(state.bailout * state.bailout));
        glUniform1i(loc[u_color_mode], static_cast<int>(state.surface.color_mode));
        if (index == k_slice2d_double) {
            // The origin as hi + lo floats: what float rounding left of the double.
            const Vec4 origin = to_vec4(f.origin);
            Vec4 low;
            for (int i = 0; i < 4; ++i)
                low[i] = origin[i] - static_cast<double>(static_cast<float>(origin[i]));
            uniform(loc[u_origin_low], low);
        }
    }
    {
        const Period& p = state.surface.period;
        glUniform4i(loc[u_period], p.iterations, p.max_period, p.rings,
                    p.fallback == PeriodFallback::grey ? 1 : 0);
        glUniform1f(loc[u_period_epsilon], to_float(p.epsilon));
    }
    if (index == 2) {
        int exponent = 0;
        const double mantissa = 2.0 * std::frexp(f.scale, &exponent); // in [1, 2)
        glUniform1f(loc[u_scale], static_cast<float>(mantissa));
        glUniform1i(loc[u_scale_exp], exponent - 1);
        uniform(loc[u_offset], (1.0 / f.scale) * difference(f.origin, reference_->point));
        if (state.bla) {
            // The screen's extent over the whole image, plus half a pixel of jitter.
            const auto [x0, y0, x1, y1] = region.image;
            const double w = region.view_width, h = region.view_height;
            const double u = (std::max(std::abs(2.0 * x0 - w), std::abs(2.0 * x1 - w)) + 1.0) / h;
            const double v = (std::max(std::abs(2.0 * y0 - h), std::abs(2.0 * y1 - h)) + 1.0) / h;
            update_bla(max_dc(*reference_, state, u, v)); // binds textures
        }
        const bool bla = state.bla && bla_texture_ && bla_.entries() > 0;
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, bla ? bla_texture_ : orbit_texture_);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, orbit_texture_);
        glUniform1i(loc[u_orbit], 0);
        glUniform1i(loc[u_orbit_shift], orbit_shift_);
        glUniform3i(loc[u_orbit_layout], reference_->primary_length, reference_->critical_offset,
                    reference_->critical_length);
        glUniform1i(loc[u_bla], 1);
        glUniform4i(loc[u_bla_tree], bla ? bla_.steps[0] : 0, bla_.first_entry[0],
                    bla ? bla_.steps[1] : 0, bla_.first_entry[1]);
        glUniform1i(loc[u_bla_min_level], k_bla_min_level);
    }
    glBindVertexArray(empty_vao_);
    // Drivers reset the GPU when one submission runs for more than a second or two
    // (amdgpu: 2 s), which a deep 2D view with many iterations can take at 4K. So the
    // worst case is split into bands of rows, each flushed as a submission of its own.
    const double worst = state.slice_dim == 2 ? (state.max_iterations + period_iterations(state)) *
                                                    width * rows / k_band_steps
                                              : rays_per_pixel(state) * width * rows / k_band_rays;
    const int bands = std::clamp(static_cast<int>(std::ceil(worst)), 1, std::max(1, rows / 16));
    auto draw_bands = [&] {
        if (bands == 1 && rows == height) {
            glDrawArrays(GL_TRIANGLES, 0, 3);
            return;
        }
        glEnable(GL_SCISSOR_TEST);
        for (int b = 0; b < bands; ++b) {
            const int y0 = row_begin + rows * b / bands, y1 = row_begin + rows * (b + 1) / bands;
            glScissor(0, y0, width, y1 - y0);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            if (bands > 1) glFlush();
        }
        glDisable(GL_SCISSOR_TEST);
    };
    if (state.slice_dim != 3) {
        draw_bands();
        return;
    }

    // Lens samples and the colour channels of chromatic aberration are passes of their own,
    // so the shader stays as lean as without them: each channel pass writes only its
    // channel, from a sample shifted by Jan's chromatic_aberration * min(width, height)
    // pixels (red outwards, blue inwards), and several lens samples blend into a running
    // mean (the viewer's accumulator instead draws one per frame).
    const double shift =
        state.lens.chromatic_aberration * std::min(region.view_width, region.view_height);
    const bool lens_program = has_variant(index, k_variant_lens);
    const bool single = output_ == RenderOutput::values || !lens_program;
    const int passes = shift > 0.0 && !single ? 3 : 1;
    // Global illumination: one bounce per pixel and sample, taking the lens samples' passes.
    const bool gi = state.lighting.gi && has_variant(index, k_variant_lighting);
    const int gi_samples = !gi || output_ == RenderOutput::values ? 1
                           : options.lens_count > 0               ? options.lens_count
                                                                  : state.lighting.gi_samples;
    const int samples = std::max(single ? 1 : lens_samples, gi_samples);
    const int total = options.lens_total > 0 ? options.lens_total : samples;
    if (samples > 1) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
    }
    for (int i = 0; i < samples; ++i) {
        glUniform2i(loc[u_lens], options.lens_first + i, total);
        // Sample index for the bounce: -1 none, 0 ambient occlusion instead (the preview).
        glUniform2i(loc[u_gi_sample],
                    !gi ? -1 : options.lens_first + i + (options.preview_first ? 0 : 1), total);
        if (samples > 1) glBlendColor(0.0f, 0.0f, 0.0f, 1.0f / static_cast<float>(i + 1));
        for (int pass = 0; pass < passes; ++pass) {
            glUniform1f(loc[u_chromatic], static_cast<float>((1 - pass) * shift));
            if (passes > 1) glColorMask(pass == 0, pass == 1, pass == 2, GL_TRUE);
            draw_bands();
        }
    }
    if (passes > 1) glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (samples > 1) glDisable(GL_BLEND);
}

} // namespace mj
