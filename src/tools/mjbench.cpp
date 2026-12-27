// mjbench: GPU time per frame for fixed scenes, plus the work behind it (march steps per ray,
// iterations per pixel). Variants come from --set, so a behaviour flag is compared by running
// the same scenes twice. Needs a real GPU to mean anything; llvmpipe numbers are relative only.

#include "core/compat.hpp"
#include "core/iterations.hpp"
#include "core/state.hpp"
#include "gpu/headless.hpp"
#include "gpu/offscreen.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <numeric>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace mj;

constexpr const char* k_usage = R"(usage: mjbench [options] SCENE...

  SCENE             a state file (.json)

  --size WxH        frame size (default 1920x1080)
  --frames N        timed frames per scene, after 2 untimed ones (default 10)
  --set KEY=VALUE   override a state field in every scene, e.g. --set raymarch.march=distance
                    (repeatable)
  --shaders DIR     read shaders from DIR
  --preview         time the viewer's drawing of a moving view (3D: without bisection)
  --adapt           iterations_mode adaptive: before timing, adapt the iterations as the
                    viewer does at rest (2D slices of z^2 + c), and report the count
  --against F       image quality against F times the iterations: the share of pixels whose
                    class differs (2D: bounded or escaped; 3D: hit or missed), and in 2D the
                    escape counts below which all but 1%, 0.1% and 0.01% of pixels escape
  --csv             one line per scene: name,ms_median,ms_min,mpix_per_s,work,hit_fraction,
                    reference_s (deep 2D scenes: seconds for the reference orbit, else 0),
                    and with --against: class_differs,n_1%,n_0.1%,n_0.01%; with --adapt:
                    iterations (with --adapt, --against counts from the larger of the
                    state's and the adapted iterations)
)";

struct Options {
    std::vector<std::filesystem::path> scenes;
    std::vector<std::string> settings;
    std::filesystem::path shader_dir;
    int width = 1920, height = 1080, frames = 10;
    int against = 0;
    bool csv = false, preview = false, adapt = false;
};

bool parse_int(std::string_view text, int& out) {
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc{} && end == text.data() + text.size() && out > 0;
}

Result<Options> parse(int argc, char** argv) {
    Options o;
    auto fail = [](std::string message) { return mj::unexpected(Error{std::move(message)}); };
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool has_value = i + 1 < argc;
        if (arg == "-h" || arg == "--help") return fail("");
        if (arg == "--csv")
            o.csv = true;
        else if (arg == "--preview")
            o.preview = true;
        else if (arg == "--adapt")
            o.adapt = true;
        else if (arg == "--set" && has_value)
            o.settings.emplace_back(argv[++i]);
        else if (arg == "--shaders" && has_value)
            o.shader_dir = argv[++i];
        else if (arg == "--against" && has_value) {
            if (!parse_int(argv[++i], o.against) || o.against < 2)
                return fail("--against: expected an integer factor of at least 2");
        } else if (arg == "--frames" && has_value) {
            if (!parse_int(argv[++i], o.frames))
                return fail("--frames: expected a positive integer");
        } else if (arg == "--size" && has_value) {
            const std::string_view size = argv[++i];
            const auto x = size.find('x');
            if (x == std::string_view::npos || !parse_int(size.substr(0, x), o.width) ||
                !parse_int(size.substr(x + 1), o.height))
                return fail("--size: expected WxH, e.g. 1920x1080");
        } else if (arg.starts_with("-"))
            return fail(mj::format("unknown option {}", arg));
        else
            o.scenes.emplace_back(arg);
    }
    if (o.scenes.empty()) return fail("no scene");
    return o;
}

struct Work {
    double mean = 0.0; // 3D: march steps per ray; 2D: iterations per pixel
    double p95 = 0.0;
    double hit_fraction = 0.0; // 3D: rays that hit; 2D: pixels that stay bounded
    std::vector<float> pixels; // the values output
};

// Whether a values pixel counts as inside: 3D a hit, 2D bounded.
bool inside(const ViewState& state, const float* p) {
    return state.slice_dim == 3 ? p[0] >= 0.0f : p[0] < 0.0f;
}

// The values output at a quarter of the linear size is enough for the averages.
Result<Work> measure_work(Renderer& values, const ViewState& state, int width, int height) {
    const int w = std::max(1, width / 4), h = std::max(1, height / 4);
    auto pixels = render_values(values, state, w, h);
    if (!pixels) return mj::unexpected(pixels.error());
    std::vector<double> work;
    size_t hits = 0;
    for (size_t i = 0; i < pixels->size(); i += 4) {
        const float* p = &(*pixels)[i];
        if (state.slice_dim == 3) {
            work.push_back(p[3]);
            hits += p[0] >= 0.0f;
        } else {
            work.push_back(p[1]);
            hits += p[0] < 0.0f;
        }
    }
    Work result;
    result.mean = std::accumulate(work.begin(), work.end(), 0.0) / static_cast<double>(work.size());
    std::ranges::sort(work);
    result.p95 = work[static_cast<size_t>(0.95 * static_cast<double>(work.size() - 1))];
    result.hit_fraction = static_cast<double>(hits) / static_cast<double>(work.size());
    result.pixels = std::move(*pixels);
    return result;
}

// --against: the same view with `factor` times the iterations as the reference.
struct Quality {
    double class_differs = 0.0; // share of pixels inside at one count and not the other
    int needed[3] = {0, 0, 0};  // 2D: all but 1%, 0.1%, 0.01% of the pixels escape below
};

Result<Quality> measure_quality(Renderer& values, const ViewState& state, const Work& work,
                                int factor, int base, int width, int height) {
    ViewState more = state;
    more.max_iterations =
        static_cast<int>(std::min<long long>(100'000'000, static_cast<long long>(factor) * base));
    if (use_perturbation(more)) {
        // Its own reference, long enough for the higher count; the next scene sets its own.
        values.set_reference(nullptr);
        prepare_reference(values, more);
    }
    const int w = std::max(1, width / 4), h = std::max(1, height / 4);
    auto pixels = render_values(values, more, w, h);
    if (!pixels) return mj::unexpected(pixels.error());
    Quality q;
    size_t differs = 0;
    std::vector<float> escapes; // 2D: the escape counts at the higher limit
    for (size_t i = 0; i < pixels->size(); i += 4) {
        differs += inside(state, &work.pixels[i]) != inside(state, &(*pixels)[i]);
        if (state.slice_dim == 2 && (*pixels)[i] >= 0.0f) escapes.push_back((*pixels)[i + 1]);
    }
    const size_t total = pixels->size() / 4;
    q.class_differs = static_cast<double>(differs) / static_cast<double>(total);
    std::ranges::sort(escapes);
    const double shares[] = {0.01, 0.001, 0.0001};
    for (int k = 0; k < 3; ++k) {
        const auto later = static_cast<size_t>(shares[k] * static_cast<double>(total));
        q.needed[k] =
            escapes.size() > later ? static_cast<int>(escapes[escapes.size() - 1 - later]) + 1 : 0;
    }
    return q;
}

} // namespace

int main(int argc, char** argv) {
    auto options = parse(argc, argv);
    if (!options) {
        if (!options.error().message.empty())
            std::fprintf(stderr, "mjbench: %s\n", options.error().message.c_str());
        std::fputs(k_usage, stderr);
        return 2;
    }
    const Options& o = *options;

    auto context = HeadlessContext::create();
    if (!context) {
        std::fprintf(stderr, "mjbench: %s\n", context.error().message.c_str());
        return 1;
    }
    const ShaderFiles shaders = ShaderFiles::find(o.shader_dir);
    Renderer renderer(shaders, (*context)->target());
    Renderer values(shaders, (*context)->target(), RenderOutput::values);
    if (!o.csv) {
        std::printf("%s, %dx%d, %d frames\n", (*context)->description().c_str(), o.width, o.height,
                    o.frames);
        for (const auto& setting : o.settings) std::printf("--set %s\n", setting.c_str());
        std::printf("%-24s %9s %9s %9s %16s %6s  %s\n", "scene", "median ms", "min ms", "Mpix/s",
                    "work mean/p95", "hit", "reference orbit");
    }

    int failures = 0;
    for (const auto& scene : o.scenes) {
        auto state = load_state_file(scene);
        for (const auto& setting : o.settings)
            if (state)
                if (auto applied = apply_setting(*state, setting); !applied)
                    state = mj::unexpected(applied.error());
        double reference_seconds = 0.0;
        const int state_iterations = state ? state->max_iterations : 0;
        int rounds = 0;
        if (state && o.adapt) state->iterations_mode = IterationMode::adaptive;
        if (state && o.adapt && adapts_iterations(*state)) {
            // As the viewer at rest: probe until the count stays.
            for (; rounds < 12; ++rounds) {
                auto adapted = probe_and_adapt(values, *state, std::max(1, o.width / 8),
                                               std::max(1, o.height / 8));
                if (!adapted) {
                    state = mj::unexpected(adapted.error());
                    break;
                }
                if (*adapted == state->max_iterations) break;
                state->max_iterations = *adapted;
            }
            values.set_reference(nullptr);
        }
        if (state) {
            if (too_deep_for_build(*state))
                std::fprintf(stderr, "mjbench: %s: deeper than this build supports (no MPFR)\n",
                             scene.string().c_str());
            renderer.set_reference(nullptr); // each scene times its own, fresh reference
            reference_seconds = prepare_reference(renderer, *state);
            values.set_reference(renderer.reference());
        }
        auto times = state
                         ? time_frames(renderer, *state, o.width, o.height, o.frames, 2, o.preview)
                         : mj::unexpected(state.error());
        auto work = times ? measure_work(values, *state, o.width, o.height)
                          : mj::unexpected(times.error());
        if (!work) {
            std::fprintf(stderr, "mjbench: %s: %s\n", scene.string().c_str(),
                         work.error().message.c_str());
            ++failures;
            continue;
        }
        Quality quality;
        if (o.against > 0) {
            auto measured = measure_quality(values, *state, *work, o.against,
                                            std::max(state_iterations, state->max_iterations),
                                            o.width, o.height);
            if (!measured) {
                std::fprintf(stderr, "mjbench: %s: %s\n", scene.string().c_str(),
                             measured.error().message.c_str());
                ++failures;
                continue;
            }
            quality = *measured;
        }
        std::vector<double> sorted = *times;
        std::ranges::sort(sorted);
        const double median = sorted[sorted.size() / 2], fastest = sorted.front();
        const double mpix = o.width * double(o.height) / (median * 1e3);
        const std::string name = scene.stem().string();
        const bool deep = use_perturbation(*state) && renderer.reference();
        const std::string reference =
            deep ? mj::format("{:.3f} s, {} points, {}", reference_seconds,
                               renderer.reference()->length(), renderer.reference()->arithmetic)
                 : "";
        if (o.csv) {
            std::printf("%s,%.3f,%.3f,%.2f,%.2f,%.4f,%.4f", name.c_str(), median, fastest, mpix,
                        work->mean, work->hit_fraction, reference_seconds);
            if (o.against > 0)
                std::printf(",%.5f,%d,%d,%d", quality.class_differs, quality.needed[0],
                            quality.needed[1], quality.needed[2]);
            if (o.adapt) std::printf(",%d", state->max_iterations);
            std::printf("\n");
        } else {
            std::printf("%-24s %9.2f %9.2f %9.1f %7.1f/%-8.0f %5.1f%%  %s\n", name.c_str(), median,
                        fastest, mpix, work->mean, work->p95, 100.0 * work->hit_fraction,
                        reference.c_str());
            if (o.adapt && adapts_iterations(*state))
                std::printf("%-24s adapted: %d iterations (state: %d) after %d probes\n", "",
                            state->max_iterations, state_iterations, rounds + 1);
            if (o.against > 0)
                std::printf(
                    "%-24s against %dx iterations: %.3f%% of pixels change class%s\n", "",
                    o.against, 100.0 * quality.class_differs,
                    state->slice_dim == 2
                        ? mj::format("; all but 1% / 0.1% / 0.01% escape below {} / {} / {}",
                                     quality.needed[0], quality.needed[1], quality.needed[2])
                              .c_str()
                        : "");
        }
    }
    return failures == 0 ? 0 : 1;
}
