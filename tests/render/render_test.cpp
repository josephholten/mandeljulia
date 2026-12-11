// GPU render tests, run on Mesa llvmpipe (software) so results are reproducible:
//   - the shader's escape values against the CPU oracle (core/formulas),
//   - views in pairs of floats against the CPU in double,
//   - deep scenes (perturbation) against the CPU twin and direct high-precision iteration,
//   - each scene in scenes/ against its golden image in goldens/.
// Actual and difference images are written to MJ_RENDER_OUT for inspection (CI uploads them).
//
// After an intended visual change, regenerate the goldens and look at them before committing:
//   MJ_UPDATE_GOLDENS=1 ctest --preset dev -R render

#include "core/expression.hpp"
#include "core/formulas.hpp"
#include "core/image.hpp"
#include "core/iterations.hpp"
#include "core/perturbation.hpp"
#include "gpu/accumulator.hpp"
#include "gpu/headless.hpp"
#include "gpu/offscreen.hpp"
#include "gpu/tiled.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <vector>

using namespace mj;

namespace {

const std::filesystem::path k_scenes = MJ_RENDER_SCENES_DIR;
const std::filesystem::path k_goldens = MJ_RENDER_GOLDENS_DIR;
const std::filesystem::path k_out = MJ_RENDER_OUT;
constexpr int k_width = 256, k_height = 160, k_supersample = 2;

HeadlessContext& context() {
    static auto created = HeadlessContext::create();
    REQUIRE_MESSAGE(created, (created ? "" : created.error().message));
    static const bool once = [] {
        MESSAGE((*created)->description());
        return true;
    }();
    (void)once;
    return **created;
}

ShaderFiles shaders() {
    return ShaderFiles::directory(MJ_SOURCE_SHADER_DIR);
}

std::vector<std::filesystem::path> scenes() {
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(k_scenes))
        if (entry.path().extension() == ".json") files.push_back(entry.path());
    std::ranges::sort(files);
    return files;
}

ViewState load(const std::filesystem::path& scene) {
    auto state = load_state_file(scene);
    REQUIRE_MESSAGE(state, (state ? "" : state.error().message));
    return *state;
}

// Scene features the CPU oracle (core/formulas) does not model: the floor hides parts of the
// fractal from the camera, the divider cuts it, soft shadows change the shadow visibility.
bool modelled_by_cpu(const ViewState& state) {
    return !state.floor.enabled && !state.divider.enabled && state.lens == Lens{} &&
           !state.lighting.soft_shadows;
}

// glReadPixels returns rows bottom to top.
void flip_rows(Image& image) {
    const size_t row = 4 * static_cast<size_t>(image.width);
    for (int y = 0; y < image.height / 2; ++y)
        std::swap_ranges(image.rgba.begin() + static_cast<std::ptrdiff_t>(y * row),
                         image.rgba.begin() + static_cast<std::ptrdiff_t>((y + 1) * row),
                         image.rgba.begin() +
                             static_cast<std::ptrdiff_t>((image.height - 1 - y) * row));
}

bool updating_goldens() {
    const char* value = std::getenv("MJ_UPDATE_GOLDENS");
    return value && *value && std::string_view(value) != "0";
}

} // namespace

TEST_CASE("shader escape values agree with the CPU oracle") {
    Renderer renderer(shaders(), context().target(), RenderOutput::values);
    constexpr int w = 192, h = 120;
    for (const auto& scene : scenes()) {
        CAPTURE(scene.filename());
        ViewState state = load(scene);
        if (state.slice_dim != 2 || state.formula == Formula::surface) continue;
        // Zoomed views test fp32 precision, not the formula: the GPU's sample points are off
        // by ~1e-7 absolute, which chaotic orbits near the boundary amplify into different
        // escapes (the deep-zoom problem). The golden images cover those views.
        if (state.frame.scale < 0.1) continue;
        state.max_iterations = std::min(state.max_iterations, 300);
        auto values = render_values(renderer, state, w, h);
        REQUIRE_MESSAGE(values, (values ? "" : values.error().message));

        // fp32 on the GPU against fp64 here. Near the boundary orbits are chaotic: rounding
        // grows by |2z| per step, so some pixels legitimately disagree on escaping, on the
        // step count, or (rarely) on |z| at escape. Formula bugs (a wrong axis, sign or step
        // count) break agreement on a large share of pixels, which is what this catches.
        int status_mismatch = 0, iteration_mismatch = 0;
        std::vector<double> smooth_differences;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float* gpu = &(*values)[4 * (static_cast<size_t>(y) * w + x)];
                const Vec4 p = pixel_point(state.frame, w, h, x, y);
                const Escape cpu =
                    algebra(state) == Algebra::none
                        ? escape_complex_pair(p, state.max_iterations, state.bailout)
                        : escape_4d(formula4(state), p, state.max_iterations, state.bailout);
                const bool gpu_escaped = gpu[0] >= 0.0f;
                if (gpu_escaped != cpu.escaped)
                    ++status_mismatch;
                else if (!cpu.escaped)
                    continue;
                else if (static_cast<int>(gpu[1]) != cpu.iterations)
                    ++iteration_mismatch;
                else
                    smooth_differences.push_back(std::abs(gpu[0] - cpu.smooth()));
            }
        REQUIRE(smooth_differences.size() > 100);
        std::ranges::sort(smooth_differences);
        auto percentile = [&](double q) {
            return smooth_differences[static_cast<size_t>(
                q * static_cast<double>(smooth_differences.size() - 1))];
        };
        const double pixels = w * h;
        MESSAGE(scene.filename().string()
                << ": escape status differs " << status_mismatch << ", step count differs "
                << iteration_mismatch << ", smooth difference median " << percentile(0.5) << " p95 "
                << percentile(0.95) << " max " << smooth_differences.back());
        CHECK(status_mismatch / pixels < 0.01);
        CHECK(iteration_mismatch / pixels < 0.02);
        CHECK(percentile(0.5) < 1e-3);
        CHECK(percentile(0.95) < 0.02);
    }
}

TEST_CASE("pairs of floats agree with the CPU where fp32 cannot") {
    Renderer renderer(shaders(), context().target(), RenderOutput::values);
    constexpr int w = 96, h = 60;
    int scenes_checked = 0;
    for (const auto& scene : scenes()) {
        CAPTURE(scene.filename());
        ViewState state = load(scene);
        if (slice_path(state) != SlicePath::double_float) continue;
        ++scenes_checked;
        // Pixels whose escape status or step count differs from double on the CPU. fp32 at the
        // same view, for contrast: its sample points are off by many pixels.
        auto mismatches = [&](const std::vector<float>& values, std::vector<double>* smooth) {
            int status = 0, steps = 0;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const float* gpu = &values[4 * (static_cast<size_t>(y) * w + x)];
                    const Escape cpu = escape_complex_pair(pixel_point(state.frame, w, h, x, y),
                                                           state.max_iterations, state.bailout);
                    const bool gpu_escaped = gpu[0] >= 0.0f;
                    if (gpu_escaped != cpu.escaped)
                        ++status;
                    else if (!cpu.escaped)
                        continue;
                    else if (static_cast<int>(gpu[1]) != cpu.iterations)
                        ++steps;
                    else if (smooth)
                        smooth->push_back(std::abs(gpu[0] - cpu.smooth()));
                }
            return std::pair{status, steps};
        };
        auto values = render_values(renderer, state, w, h);
        REQUIRE_MESSAGE(values, (values ? "" : values.error().message));
        REQUIRE(renderer.last_draw_mode() == DrawMode::double_float);
        std::vector<double> smooth_differences;
        const auto [status_mismatch, iteration_mismatch] = mismatches(*values, &smooth_differences);
        state.precision = Precision::float32;
        auto float_values = render_values(renderer, state, w, h);
        REQUIRE(float_values);
        const auto [float_status, float_steps] = mismatches(*float_values, nullptr);

        REQUIRE(smooth_differences.size() > 100);
        std::ranges::sort(smooth_differences);
        auto percentile = [&](double q) {
            return smooth_differences[static_cast<size_t>(
                q * static_cast<double>(smooth_differences.size() - 1))];
        };
        const double pixels = w * h;
        MESSAGE(scene.filename().string()
                << ": escape status differs " << status_mismatch << ", step count differs "
                << iteration_mismatch << ", smooth difference median " << percentile(0.5) << " p95 "
                << percentile(0.95) << "; in fp32 " << float_status << " and " << float_steps);
        // ~44 bits against double's 53: in the densest filaments, where orbits of several
        // hundred steps amplify the difference past a pixel, step counts differ (as in the
        // perturbation test's comparison with exact iteration, which allows 5%). Elsewhere
        // the smooth values agree to fp32 precision.
        CHECK(status_mismatch / pixels < 0.01);
        CHECK(iteration_mismatch / pixels < 0.05);
        CHECK(percentile(0.5) < 1e-4);
        CHECK(percentile(0.95) < 0.01);
        CHECK(float_status + float_steps > 10 * (status_mismatch + iteration_mismatch + 1));
    }
    if (k_have_double_float) CHECK(scenes_checked > 0);
}

TEST_CASE("adaptive iterations raise a count too low for the view") {
    // seahorse_valley with 300 iterations: many boundary pixels drawn as inside.
    ViewState state = load(k_scenes / "seahorse_valley.json");
    state.max_iterations = 300;
    state.iterations_mode = IterationMode::adaptive;
    Renderer values(shaders(), context().target(), RenderOutput::values);
    constexpr int w = 96, h = 60;
    int adapted = state.max_iterations;
    for (int round = 0; round < 8; ++round) {
        auto next = probe_and_adapt(values, state, w, h);
        REQUIRE(next);
        if (*next == state.max_iterations) break;
        state.max_iterations = *next;
        adapted = *next;
    }
    // Pixels inside at a count and escaping at 10x the adapted one.
    ViewState reference = state;
    reference.max_iterations = 10 * adapted;
    auto truth = render_values(values, reference, w, h);
    REQUIRE(truth);
    auto wrong = [&](int iterations) {
        ViewState s = state;
        s.max_iterations = iterations;
        auto v = render_values(values, s, w, h);
        REQUIRE(v);
        int count = 0;
        for (size_t i = 0; i < v->size(); i += 4) count += ((*v)[i] < 0.0f) != ((*truth)[i] < 0.0f);
        return count;
    };
    const int fixed = wrong(300), adaptive = wrong(adapted);
    MESSAGE("adapted 300 -> " << adapted << "; pixels inside that escape at " << 10 * adapted
                              << ": " << fixed << " -> " << adaptive << " of " << w * h);
    CHECK(adapted > 300);
    CHECK(adaptive * 4 < fixed);
    CHECK(adaptive <= static_cast<int>(2 * k_adaptive_share * w * h) + 1);
}

TEST_CASE("perturbation values agree with the CPU at deep zoom") {
    Renderer renderer(shaders(), context().target(), RenderOutput::values);
    constexpr int w = 96, h = 60;
    int deep_scenes = 0;
    for (const auto& scene : scenes()) {
        CAPTURE(scene.filename());
        const ViewState state = load(scene);
        if (!use_perturbation(state)) continue;
        if (too_deep_for_build(state)) {
            MESSAGE(scene.filename().string() << ": deeper than this build supports, skipped");
            continue;
        }
        ++deep_scenes;
        auto values = render_values(renderer, state, w, h);
        REQUIRE_MESSAGE(values, (values ? "" : values.error().message));
        REQUIRE(renderer.last_draw_mode() == DrawMode::perturbation);
        const ReferenceOrbit& ref = *renderer.reference();

        // Every pixel against the double-precision twin (same reference, same rebasing), and
        // every 16th against direct iteration in high precision: fp32 with rescaled deltas
        // against double, so near the boundary a few escape counts may differ.
        const Frame& f = state.frame;
        const Vec4 offset = difference(f.origin, ref.point);
        int status_mismatch = 0, iteration_mismatch = 0, exact_checked = 0, exact_mismatch = 0;
        double cpu_iterations = 0.0;
        std::vector<double> smooth_differences;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float* gpu = &(*values)[4 * (static_cast<size_t>(y) * w + x)];
                const double u = (2.0 * (x + 0.5) - w) / h, v = (h - 2.0 * (y + 0.5)) / h;
                const Vec4 slice = (f.scale * u) * f.axes[0] + (f.scale * v) * f.axes[1];
                const Escape cpu =
                    escape_perturbed(ref, offset + slice, state.max_iterations, state.bailout);
                cpu_iterations += cpu.iterations;
                const bool gpu_escaped = gpu[0] >= 0.0f;
                if ((x + y * w) % 16 == 0) {
                    const Escape exact = escape_exact(
                        add(f.origin, slice, origin_places(f.scale) + 10),
                        reference_bits(f.scale) + 16, state.max_iterations, state.bailout);
                    ++exact_checked;
                    exact_mismatch += exact.escaped != gpu_escaped ||
                                      (exact.escaped && (exact.iterations != int(gpu[1]) ||
                                                         std::abs(exact.smooth() - gpu[0]) > 0.01));
                }
                if (gpu_escaped != cpu.escaped)
                    ++status_mismatch;
                else if (!cpu.escaped)
                    continue;
                else if (static_cast<int>(gpu[1]) != cpu.iterations)
                    ++iteration_mismatch;
                else
                    smooth_differences.push_back(std::abs(gpu[0] - cpu.smooth()));
            }
        REQUIRE(smooth_differences.size() > 100);
        std::ranges::sort(smooth_differences);
        auto percentile = [&](double q) {
            return smooth_differences[static_cast<size_t>(
                q * static_cast<double>(smooth_differences.size() - 1))];
        };
        const double pixels = w * h;
        MESSAGE(scene.filename().string()
                << " (" << ref.arithmetic << ", mean " << cpu_iterations / pixels
                << " iterations): escape status differs " << status_mismatch
                << ", step count differs " << iteration_mismatch << ", smooth difference median "
                << percentile(0.5) << " p95 " << percentile(0.95) << "; against exact iteration "
                << exact_mismatch << "/" << exact_checked << " differ");
        CHECK(status_mismatch / pixels < 0.01);
        // fp32 deltas gain ~2^-24 relative error per step, so after ~10^4 steps the pixel
        // positions are off by a few hundredths of a pixel: next to a deep minibrot, where
        // iteration bands are thinner than that, only the shape (escape status) is exact.
        if (cpu_iterations / pixels > 5000) continue;
        CHECK(iteration_mismatch / pixels < 0.02);
        CHECK(percentile(0.5) < 1e-3);
        CHECK(percentile(0.95) < 0.02);
        CHECK(exact_mismatch <= exact_checked / 20);
    }
    CHECK(deep_scenes > 0);
}

TEST_CASE("raymarch values agree with the CPU oracle") {
    Renderer renderer(shaders(), context().target(), RenderOutput::values);
    constexpr int w = 96, h = 60;
    for (const auto& scene : scenes()) {
        CAPTURE(scene.filename());
        const ViewState state = load(scene);
        if (state.slice_dim != 3 || state.formula == Formula::surface) continue;
        if (!modelled_by_cpu(state)) {
            MESSAGE(scene.filename().string() << ": not modelled by the CPU oracle, skipped");
            continue;
        }
        auto values = render_values(renderer, state, w, h);
        REQUIRE_MESSAGE(values, (values ? "" : values.error().message));

        // As in 2D, fp32 decides some samples near the boundary differently. A different
        // escape count changes the next step length, so the march then usually hits one step
        // (~0.01) earlier or later, with a different normal there; rays grazing thin
        // filaments can end up far apart. Formula bugs break agreement on most rays.
        int hit_mismatch = 0, hits = 0, t_off = 0, t_far_off = 0, diffuse_off = 0,
            visibility_off = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float* gpu = &(*values)[4 * (static_cast<size_t>(y) * w + x)];
                const Ray ray = camera_ray(state, w, h, x, y);
                const RayHit cpu = march(state, ray);
                if ((gpu[0] >= 0.0f) != cpu.hit) {
                    ++hit_mismatch;
                    continue;
                }
                if (!cpu.hit) continue;
                ++hits;
                if (std::abs(gpu[0] - cpu.t) > 1e-3) {
                    ++t_off;
                    t_far_off += std::abs(gpu[0] - cpu.t) > 0.05;
                    continue;
                }
                const Vec4 to_light = state.light.position - cpu.point;
                const double diffuse = std::max(
                    dot(cpu.normal, (1.0 / std::sqrt(dot(to_light, to_light))) * to_light), 0.0);
                const double visibility = state.raymarch.shadows && diffuse > 0.0
                                              ? shadow_visibility(state, cpu.point, cpu.normal)
                                              : 1.0;
                diffuse_off += std::abs(gpu[1] - diffuse) > 0.05;
                visibility_off += std::abs(gpu[2] - visibility) > 0.01;
            }
        const double pixels = w * h;
        MESSAGE(scene.filename().string()
                << ": " << hits << " hits; hit differs " << hit_mismatch << ", t differs " << t_off
                << " (by more than 0.05: " << t_far_off << ")"
                << ", diffuse differs " << diffuse_off << ", shadow differs " << visibility_off);
        REQUIRE(hits > pixels / 10);
        CHECK(hit_mismatch / pixels < 0.02);
        CHECK(t_off / double(hits) < 0.25);
        CHECK(t_far_off / double(hits) < 0.04);
        CHECK(diffuse_off / double(hits) < 0.05);
        CHECK(visibility_off / double(hits) < 0.05);
    }
}

// The phase portrait's w(u) per pixel (fp32, shaders/complex.glsl) against the CPU's
// evaluation of the same expression (double, core/expression) at the same u: every function
// of the library, and the 2D scenes of the complex function view.
TEST_CASE("complex function values agree with the CPU") {
    Renderer renderer(shaders(), context().target(), RenderOutput::values);
    constexpr int w = 64, h = 40;
    std::vector<ViewState> states;
    for (const char* expression :
         {"exp(u)", "log(u)", "sqrt(u)", "sin(u)", "cos(u)", "tan(u)", "sinh(u)", "cosh(u)",
          "tanh(u)", "conj(u)", "abs(u)", "arg(u)", "re(u) + im(u) i", "gamma(u)", "u^2.5 - u^-3",
          "u^(1+i)", "1/(u^2+1)", "2xy + 3i - pi e"}) {
        ViewState state;
        state.formula = Formula::surface;
        state.function.w = expression;
        state.frame.origin = {0.0, 0.0, 0.0, 0.0};
        state.frame.axes = identity4(); // u = (x, y) of the pixel's point
        state.frame.scale = 2.2;
        states.push_back(state);
    }
    for (const auto& scene : scenes()) {
        const ViewState state = load(scene);
        if (state.formula == Formula::surface && state.slice_dim == 2) states.push_back(state);
    }
    for (const ViewState& state : states) {
        CAPTURE(state.function.w);
        auto values = render_values(renderer, state, w, h);
        REQUIRE_MESSAGE(values, (values ? "" : values.error().message));
        auto expression = Expression::parse(state.function.w);
        REQUIRE(expression);
        const Vec4 origin = to_vec4(state.frame.origin);
        const double center_x = dot(origin, state.frame.axes[0]);
        const double center_y = dot(origin, state.frame.axes[1]);
        std::vector<double> errors;
        int u_off = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float* gpu = &(*values)[4 * (static_cast<size_t>(y) * w + x)];
                const std::complex<double> u(gpu[2], gpu[3]);
                // u is where the frame puts the pixel's centre (core/function_view.hpp).
                const double su = (2.0 * (x + 0.5) - w) / h, sv = (h - 2.0 * (y + 0.5)) / h;
                u_off += std::abs(u - std::complex<double>(center_x + state.frame.scale * su,
                                                           center_y + state.frame.scale * sv)) >
                         1e-5 * state.frame.scale;
                const std::complex<double> cpu = expression->evaluate(u);
                if (!std::isfinite(std::abs(cpu))) continue;
                errors.push_back(std::abs(std::complex<double>(gpu[0], gpu[1]) - cpu) /
                                 std::max(1.0, std::abs(cpu)));
            }
        REQUIRE(errors.size() > w * h / 2);
        std::ranges::sort(errors);
        const double median = errors[errors.size() / 2];
        const double p99 = errors[errors.size() * 99 / 100];
        MESSAGE(state.function.w << ": relative error median " << median << " p99 " << p99
                                 << " max " << errors.back());
        CHECK(u_off == 0);
        CHECK(median < 1e-5);
        CHECK(p99 < 1e-4); // a pixel on a branch cut may land on its other side in fp32
    }
}

// The viewer draws the surface mesh into its running mean (gpu/accumulator) with a depth
// buffer of its own, depth first and then one colour per pixel; drawing every layer would
// blend hidden ones into the mean. The complete mean must look like the supersampled
// offscreen render, also after a change of resolution (adaptive resolution).
TEST_CASE("the viewer's accumulated surface matches the offscreen render") {
    Renderer renderer(shaders(), context().target());
    const ViewState state = load(k_scenes / "function_gamma_3d.json");
    constexpr int w = 128, h = 80;
    auto reference = render_image(renderer, state, w, h, 4);
    REQUIRE_MESSAGE(reference, (reference ? "" : reference.error().message));

    GLuint texture = 0, framebuffer = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    REQUIRE(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    Image image{w, h, std::vector<std::uint8_t>(4 * static_cast<size_t>(w) * h)};
    {
        Accumulator accumulator;
        renderer.prepare(state);
        REQUIRE(renderer.wait_for_shaders().empty());
        accumulator.draw(renderer, state, w, h, 0.5);
        for (int i = 0; i <= Accumulator::k_max_samples; ++i)
            accumulator.draw(renderer, state, w, h);
        CHECK(accumulator.samples() == Accumulator::k_max_samples);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, image.rgba.data());
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &texture);
    CHECK(glGetError() == GL_NO_ERROR);

    flip_rows(image);
    std::filesystem::create_directories(k_out);
    REQUIRE(write_png(k_out / "accumulated_surface.png", image, to_json(state)));
    REQUIRE(write_png(k_out / "accumulated_surface.reference.png", *reference, to_json(state)));
    // The mean is of display values, the reference of linear light, so edges differ a little.
    double total = 0.0;
    int far_off = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                const int a = image.rgba[4 * (static_cast<size_t>(y) * w + x) + c];
                const int b = reference->rgba[4 * (static_cast<size_t>(y) * w + x) + c];
                total += std::abs(a - b);
                far_off += std::abs(a - b) > 40;
            }
    const double mean = total / (3.0 * w * h);
    MESSAGE("accumulated surface: mean channel difference " << mean << ", " << far_off
                                                            << " channels off by more than 40");
    CHECK(mean < 3.0);
    CHECK(far_off < w * h * 3 / 100);
}

TEST_CASE("scenes match their golden images") {
    Renderer renderer(shaders(), context().target());
    std::filesystem::create_directories(k_out);
    for (const auto& scene : scenes()) {
        CAPTURE(scene.filename());
        const ViewState state = load(scene);
        if (too_deep_for_build(state)) {
            MESSAGE(scene.filename().string() << ": deeper than this build supports, skipped");
            continue;
        }
        auto image = render_image(renderer, state, k_width, k_height, k_supersample);
        REQUIRE_MESSAGE(image, (image ? "" : image.error().message));
        const std::string name = scene.stem().string() + ".png";
        REQUIRE(write_png(k_out / name, *image, to_json(state)));

        if (updating_goldens()) {
            REQUIRE(write_png(k_goldens / name, *image, to_json(state)));
            MESSAGE("updated golden " << name);
            continue;
        }
        auto golden = read_png(k_goldens / name);
        REQUIRE_MESSAGE(golden, (golden ? "" : golden.error().message + " (MJ_UPDATE_GOLDENS=1?)"));
        REQUIRE(golden->width == image->width);
        REQUIRE(golden->height == image->height);

        // A pixel differs if any channel is off by more than a few levels; a small budget of
        // differing pixels absorbs rounding differences between Mesa versions.
        Image diff{image->width, image->height, std::vector<std::uint8_t>(image->rgba.size(), 255)};
        int differing = 0, worst = 0;
        for (size_t i = 0; i < image->rgba.size(); i += 4) {
            int delta = 0;
            for (size_t c = 0; c < 3; ++c)
                delta = std::max(delta, std::abs(image->rgba[i + c] - golden->rgba[i + c]));
            worst = std::max(worst, delta);
            differing += delta > 6;
            for (size_t c = 0; c < 3; ++c)
                diff.rgba[i + c] = static_cast<std::uint8_t>(std::min(255, 8 * delta));
        }
        const double fraction = differing / double(image->width * image->height);
        if (differing > 0)
            REQUIRE(write_png(k_out / (scene.stem().string() + ".diff.png"), diff, ""));
        MESSAGE(name << ": " << differing << " pixels differ, worst channel difference " << worst);
        CHECK(fraction < 0.002);
    }
}

// The viewer shows bloom on its accumulated image at a fraction of the window's resolution
// (gpu/accumulator, gpu/bloom); it must add as much light as an offscreen render does.
TEST_CASE("bloom in the viewer matches bloom offscreen") {
    Renderer renderer(shaders(), context().target());
    const ViewState state = load(k_scenes / "atmosphere_bloom_3d.json");
    REQUIRE(state.atmosphere.bloom);
    ViewState plain = state;
    plain.atmosphere.bloom = false;
    constexpr int w = 160, h = 100;
    auto mean = [](const std::vector<std::uint8_t>& rgba) {
        double sum = 0.0;
        for (size_t i = 0; i < rgba.size(); i += 4) sum += rgba[i] + rgba[i + 1] + rgba[i + 2];
        return sum / (3.0 * static_cast<double>(rgba.size() / 4));
    };
    auto offscreen = [&](const ViewState& s) {
        auto image = render_image(renderer, s, w, h, 1);
        REQUIRE_MESSAGE(image, (image ? "" : image.error().message));
        return mean(image->rgba);
    };
    auto viewer = [&](const ViewState& s) {
        GLuint texture = 0, framebuffer = 0;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        {
            Accumulator accumulator;
            // The first draw allocates the mean, which leaves framebuffer 0 bound, and shows
            // it there: a headless context has none.
            accumulator.draw(renderer, s, w, h, 0.5);
            while (glGetError() != GL_NO_ERROR) {
            }
            glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
            for (int i = 0; i < 4; ++i) accumulator.draw(renderer, s, w, h, 0.5);
        }
        std::vector<std::uint8_t> rgba(4 * static_cast<size_t>(w) * h);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &framebuffer);
        glDeleteTextures(1, &texture);
        REQUIRE(glGetError() == GL_NO_ERROR);
        return mean(rgba);
    };
    const double offscreen_gain = offscreen(state) - offscreen(plain);
    const double viewer_gain = viewer(state) - viewer(plain);
    MESSAGE("bloom adds " << offscreen_gain << " levels offscreen, " << viewer_gain
                          << " in the viewer at half resolution");
    CHECK(offscreen_gain > 1.0);
    CHECK(std::abs(viewer_gain - offscreen_gain) < 0.25 * offscreen_gain);
}

namespace {

// The largest channel difference between two images and how many pixels differ at all;
// writes `b` and the difference to MJ_RENDER_OUT.
std::pair<int, int> compare(const Image& a, const Image& b, const std::string& name) {
    REQUIRE(a.width == b.width);
    REQUIRE(a.height == b.height);
    int worst = 0, differing = 0;
    Image diff{a.width, a.height, std::vector<std::uint8_t>(a.rgba.size(), 255)};
    for (size_t i = 0; i < a.rgba.size(); i += 4) {
        int delta = 0;
        for (size_t c = 0; c < 4; ++c)
            delta = std::max(delta, std::abs(a.rgba[i + c] - b.rgba[i + c]));
        worst = std::max(worst, delta);
        differing += delta > 0;
        for (size_t c = 0; c < 3; ++c)
            diff.rgba[i + c] = static_cast<std::uint8_t>(std::min(255, 8 * delta));
    }
    std::filesystem::create_directories(k_out);
    REQUIRE(write_png(k_out / (name + ".tiled.png"), b, ""));
    if (differing > 0) REQUIRE(write_png(k_out / (name + ".tiled.diff.png"), diff, ""));
    MESSAGE(name << ": " << differing << " pixels differ from the whole image, worst " << worst);
    return {worst, differing};
}

TiledOptions small_parts(int width, int height, int supersample) {
    TiledOptions options;
    options.width = width;
    options.height = height;
    options.supersample = supersample;
    options.max_part = 90; // seams inside the image
    options.part_seconds = 1e-4;
    return options;
}

} // namespace

// Exports draw large images in parts (gpu/tiled.hpp): every part must show its pixels as a
// whole draw does, including the per-pixel lens and bounce samples, the deep view's
// approximation table, the pairs of floats, and bloom (drawn whole, in bands of rows).
TEST_CASE("tiled images match whole ones") {
    Renderer renderer(shaders(), context().target());
    for (const char* name :
         {"mandelbrot", "float_pairs_tilted", "lens_3d", "deep_minibrot", "lighting_3d",
          "atmosphere_bloom_3d", "ghost_rays_3d", "function_gamma_3d"}) {
        CAPTURE(name);
        ViewState state = load(k_scenes / (std::string(name) + ".json"));
        if (too_deep_for_build(state)) continue;
        place_section(state);
        auto whole = render_image(renderer, state, k_width, k_height, k_supersample);
        REQUIRE_MESSAGE(whole, (whole ? "" : whole.error().message));
        auto tiled = render_tiled(renderer, state, small_parts(k_width, k_height, k_supersample));
        REQUIRE_MESSAGE(tiled, (tiled ? "" : tiled.error().message));
        const auto [worst, differing] = compare(*whole, *tiled, name);
        if (state.formula == Formula::surface) // a mesh: its edges may round differently
            CHECK(differing < k_width * k_height / 200);
        else
            CHECK(worst == 0);
    }
}

// Framing (core/export_settings.hpp): an image wider than the window, fitted, shows the
// window's view in its middle and continues it to the sides; a narrower one, filled, crops it.
TEST_CASE("fitted and filled exports frame the view") {
    Renderer renderer(shaders(), context().target());
    for (const char* name : {"seahorse_valley", "lens_3d"}) {
        CAPTURE(name);
        const ViewState state = load(k_scenes / (std::string(name) + ".json"));
        constexpr int w = 120, h = 80;
        auto view = render_image(renderer, state, w, h, 1);
        REQUIRE(view);
        TiledOptions options = small_parts(2 * w, h, 1);
        options.frame = frame_image(w, h, options.width, options.height, Framing::fit);
        auto wide = render_tiled(renderer, state, options);
        REQUIRE(wide);
        Image middle{w, h, {}};
        for (int y = 0; y < h; ++y) {
            const auto row =
                wide->rgba.begin() + 4 * (static_cast<std::ptrdiff_t>(y) * 2 * w + w / 2);
            middle.rgba.insert(middle.rgba.end(), row, row + 4 * w);
        }
        CHECK(compare(*view, middle, std::string(name) + ".fit").first == 0);

        options = small_parts(w / 2, h, 1);
        options.frame = frame_image(w, h, options.width, options.height, Framing::fill);
        auto narrow = render_tiled(renderer, state, options);
        REQUIRE(narrow);
        Image cropped{w / 2, h, {}};
        for (int y = 0; y < h; ++y) {
            const auto row = view->rgba.begin() + 4 * (static_cast<std::ptrdiff_t>(y) * w + w / 4);
            cropped.rgba.insert(cropped.rgba.end(), row, row + 2 * w);
        }
        CHECK(compare(cropped, *narrow, std::string(name) + ".fill").first == 0);
    }
}
