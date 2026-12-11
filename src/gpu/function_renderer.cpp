#include "gpu/function_renderer.hpp"

#include "core/compat.hpp"
#include "core/expression.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace mj {
namespace {

// clang-format off
constexpr const char* k_uniform_names[] = {
    "u_origin",       "u_axes",     "u_scale",    "u_center",     "u_resolution",    "u_jitter",
    "u_tan_half_fov", "u_domain",   "u_grid",     "u_tolerance",  "u_fourth_weight", "u_pass",
    "u_target",       "u_clip",     "u_bands",    "u_color",      "u_band",          "u_band_range",
    "u_light_view",   "u_exposure", "u_contrast", "u_saturation", "u_tone_mapping",  "u_vignette",
    "u_tile",
};
// clang-format on
static_assert(std::size(k_uniform_names) == FunctionRenderer::uniform_count);

// Vertices per GPU submission at most. Each evaluates the expressions up to ten times, so
// even gamma stays far below the drivers' timeouts (a 512 x 512 grid is one submission).
constexpr GLint k_band_vertices = 6 * (1 << 18);

enum Pass { background = 0, depth = 1, colour = 2 };

float to_float(double x) {
    return static_cast<float>(std::clamp(x, -double(std::numeric_limits<float>::max()),
                                         double(std::numeric_limits<float>::max())));
}

void uniform(GLint location, const Vec4& v) {
    glUniform4f(location, to_float(v[0]), to_float(v[1]), to_float(v[2]), to_float(v[3]));
}

// "function.w: column 4: missing ...", then the expression with a caret under that column.
std::string describe_error(std::string_view field, std::string_view text,
                           const ExpressionError& error) {
    return mj::format("function.{}: {}\n  {}\n  {}^", field, error.what(), text,
                       std::string(std::min(error.position, text.size()), ' '));
}

} // namespace

bool needs_depth(const ViewState& state) {
    return state.formula == Formula::surface && state.slice_dim == 3;
}

FunctionRenderer::FunctionRenderer(const ShaderFiles& shader_source, GlslTarget target,
                                   RenderOutput output,
                                   std::vector<std::filesystem::path>& shader_files)
    : shader_source_(shader_source), target_(target), output_(output), shader_files_(shader_files) {
    std::ranges::fill(&locations_[0][0], &locations_[0][0] + std::size(locations_) * uniform_count,
                      -1);
    glGenVertexArrays(1, &empty_vao_);
}

FunctionRenderer::~FunctionRenderer() {
    if (empty_vao_) glDeleteVertexArrays(1, &empty_vao_);
}

void FunctionRenderer::set_expressions(const std::string& z, const std::string& w) {
    if (parsed_ && z == z_text_ && w == w_text_) return;
    parsed_ = true;
    z_text_ = z;
    w_text_ = w;
    auto zx = Expression::parse(z);
    auto wx = Expression::parse(w);
    if (!zx || !wx) {
        expression_error_ =
            !zx ? describe_error("z", z, zx.error()) : describe_error("w", w, wx.error());
        return; // the last good expressions keep drawing
    }
    expression_error_.clear();
    defines_ = {"MJ_Z(u) " + zx->glsl(), "MJ_W(u) " + wx->glsl()};
    for (int i = 0; i < k_program_count; ++i)
        if (wanted_[i]) build(i);
}

void FunctionRenderer::build(int index) {
    if (defines_.empty()) return;
    const ProgramSpec& spec = k_function_programs[index];
    std::vector<std::string> defines = defines_;
    if (output_ == RenderOutput::values) defines.push_back("MJ_OUTPUT_VALUES 1");
    auto vertex = assemble_shader(shader_source_, spec.vertex, target_, defines);
    auto fragment = assemble_shader(shader_source_, spec.fragment, target_, defines);
    if (!vertex || !fragment) {
        assemble_error_ = !vertex ? vertex.error().message : fragment.error().message;
        return;
    }
    assemble_error_.clear();
    for (const ShaderSource* source : {&*vertex, &*fragment})
        for (const auto& file : source->files)
            if (std::ranges::find(shader_files_, file) == shader_files_.end())
                shader_files_.push_back(file);
    programs_[index].build(std::move(*vertex), std::move(*fragment));
}

void FunctionRenderer::prepare(const ViewState& state) {
    set_expressions(state.function.z, state.function.w);
    const int index = state.slice_dim == 3 ? 1 : 0;
    if (wanted_[index]) return;
    wanted_[index] = true;
    build(index);
}

void FunctionRenderer::reload() {
    for (int i = 0; i < k_program_count; ++i)
        if (wanted_[i]) build(i);
}

bool FunctionRenderer::poll() {
    bool changed = false;
    for (int i = 0; i < k_program_count; ++i) {
        if (!programs_[i].poll()) continue;
        changed = true;
        for (int u = 0; u < uniform_count; ++u)
            locations_[i][u] = glGetUniformLocation(programs_[i].id(), k_uniform_names[u]);
    }
    return changed;
}

bool FunctionRenderer::building() const {
    return std::ranges::any_of(programs_, &Program::building);
}

bool FunctionRenderer::ready(const ViewState& state) const {
    const Program& program = programs_[state.slice_dim == 3 ? 1 : 0];
    return program.id() != 0 && !program.building();
}

double FunctionRenderer::last_build_seconds() const {
    double seconds = 0.0;
    for (const Program& program : programs_)
        seconds = std::max(seconds, program.last_build_seconds());
    return seconds;
}

std::string FunctionRenderer::error() const {
    if (!expression_error_.empty()) return expression_error_;
    if (!assemble_error_.empty()) return assemble_error_;
    std::string errors;
    for (const Program& program : programs_)
        if (!program.error().empty()) errors += (errors.empty() ? "" : "\n") + program.error();
    return errors;
}

void FunctionRenderer::draw_mesh(GLint vertices) {
    for (GLint first = 0; first < vertices; first += k_band_vertices) {
        glDrawArrays(GL_TRIANGLES, first, std::min(k_band_vertices, vertices - first));
        if (vertices > k_band_vertices) glFlush();
    }
}

void FunctionRenderer::draw(const ViewState& state, int width, int height,
                            const Renderer::DrawOptions::Region& region,
                            const Renderer::DrawOptions& options) {
    prepare(state);
    const int index = state.slice_dim == 3 ? 1 : 0;
    const Program& program = programs_[index];
    if (!program.id()) return;
    const GLint* loc = locations_[index];
    const Frame& f = state.frame;
    const ComplexFunction& fn = state.function;
    const Vec4 origin = to_vec4(f.origin);

    glUseProgram(program.id());
    glUniform2f(loc[u_resolution], static_cast<float>(region.view_width),
                static_cast<float>(region.view_height));
    glUniform2f(loc[u_jitter], options.jitter_x, options.jitter_y);
    glUniform4f(loc[u_tile], static_cast<float>(region.x), static_cast<float>(region.y),
                static_cast<float>(width), static_cast<float>(height));
    glUniform1f(loc[u_scale], to_float(f.scale));
    glUniform1i(loc[u_target], static_cast<int>(fn.target));
    glUniform1f(loc[u_clip], to_float(fn.clip));
    glUniform2f(loc[u_bands], fn.modulus_bands ? 1.0f : 0.0f, static_cast<float>(fn.phase_bands));
    const Camera& c = state.camera;
    glUniform1f(loc[u_exposure], to_float(std::exp2(c.exposure)));
    glUniform1f(loc[u_contrast], to_float(c.contrast));
    glUniform1f(loc[u_saturation], to_float(c.saturation));
    glUniform1i(loc[u_tone_mapping], static_cast<int>(c.tone_mapping));
    glUniform1f(loc[u_vignette], to_float(c.vignette));
    glBindVertexArray(empty_vao_);

    if (index == 0) {
        // The u-plane is the frame's plane in its own coordinates (core/function_view.hpp).
        glUniform2f(loc[u_center], to_float(dot(origin, f.axes[0])),
                    to_float(dot(origin, f.axes[1])));
        glDrawArrays(GL_TRIANGLES, 0, 3);
        return;
    }

    float axes[16];
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row)
            axes[4 * col + row] = static_cast<float>(f.axes[col][row]);
    uniform(loc[u_origin], origin);
    glUniformMatrix4fv(loc[u_axes], 1, GL_FALSE, axes);
    const double tan_half_fov = std::tan(0.5 * state.raymarch.fov * std::numbers::pi / 180.0);
    glUniform1f(loc[u_tan_half_fov], to_float(tan_half_fov));
    uniform(loc[u_domain], fn.domain);
    // `resolution` cells along the longer side, square cells as far as possible.
    const double re = fn.domain[1] - fn.domain[0], im = fn.domain[3] - fn.domain[2];
    const auto cells = [&](double side) {
        return std::max(1, static_cast<int>(std::lround(fn.resolution * side / std::max(re, im))));
    };
    const int nx = cells(re), ny = cells(im);
    glUniform2i(loc[u_grid], nx, ny);
    glUniform1f(loc[u_tolerance], to_float(1e-4 * f.scale));
    const bool fourth_shown = fn.color == FunctionColor::fourth || fn.band != SliceBand::off;
    glUniform1f(loc[u_fourth_weight], fourth_shown ? 1.0f : 0.0f);
    glUniform1i(loc[u_color], static_cast<int>(fn.color));
    glUniform1i(loc[u_band], static_cast<int>(fn.band));
    glUniform2f(loc[u_band_range], to_float(fn.band_center), to_float(0.5 * fn.band_width));
    const Vec4 light = state.light.position - origin;
    glUniform3f(loc[u_light_view], to_float(dot(light, f.axes[0])), to_float(dot(light, f.axes[1])),
                to_float(dot(light, f.axes[2])));

    // Depth first, then the colour of what is in front (and the background where nothing
    // is): each pixel gets one colour, so blending into the viewer's running mean stays
    // exact. Both passes compute the same positions (invariant gl_Position).
    const GLint vertices = 6 * nx * ny;
    GLboolean color_mask[4];
    glGetBooleanv(GL_COLOR_WRITEMASK, color_mask);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
    glDepthFunc(GL_LESS);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glUniform1i(loc[u_pass], depth);
    draw_mesh(vertices);
    glColorMask(color_mask[0], color_mask[1], color_mask[2], color_mask[3]);
    glDepthMask(GL_FALSE);
    glDepthFunc(GL_LEQUAL);
    glUniform1i(loc[u_pass], background);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDepthFunc(GL_EQUAL);
    glUniform1i(loc[u_pass], colour);
    draw_mesh(vertices);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    glDisable(GL_DEPTH_TEST);
}

} // namespace mj
