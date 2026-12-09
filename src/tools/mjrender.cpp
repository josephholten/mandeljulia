// mjrender: render state files to PNG without a window (EGL on Linux: no display server).
// Each PNG carries its state, so it can be dropped onto mj or rendered again here.

#include "core/image.hpp"
#include "gpu/headless.hpp"
#include "gpu/offscreen.hpp"

#include <charconv>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace mj;

constexpr const char* k_usage = R"(usage: mjrender [options] INPUT...

  INPUT           a state file (.json), or a PNG written by mj or mjrender (its state is used)

  -o FILE         output file; only with a single INPUT
  --out-dir DIR   where outputs go, named after the inputs (default: current directory)
  --size WxH      image size in pixels (default 1920x1080)
  --ss N          N x N samples per pixel (default 2)
  --set KEY=VALUE override a state field, e.g. --set raymarch.normal=escape (repeatable)
  --shaders DIR   read shaders from DIR (default: source tree in development builds, else built in)
  -q              only report errors
)";

struct Options {
    std::vector<std::filesystem::path> inputs;
    std::vector<std::string> settings;
    std::filesystem::path output, out_dir = ".", shader_dir;
    int width = 1920, height = 1080, supersample = 2;
    bool quiet = false;
};

bool parse_int(std::string_view text, int& out) {
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc{} && end == text.data() + text.size() && out > 0;
}

Result<Options> parse(int argc, char** argv) {
    Options o;
    auto fail = [](std::string message) { return std::unexpected(Error{std::move(message)}); };
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool has_value = i + 1 < argc;
        if (arg == "-h" || arg == "--help") return fail("");
        if (arg == "-q")
            o.quiet = true;
        else if (arg == "-o" && has_value)
            o.output = argv[++i];
        else if (arg == "--out-dir" && has_value)
            o.out_dir = argv[++i];
        else if (arg == "--shaders" && has_value)
            o.shader_dir = argv[++i];
        else if (arg == "--set" && has_value)
            o.settings.emplace_back(argv[++i]);
        else if (arg == "--ss" && has_value) {
            if (!parse_int(argv[++i], o.supersample))
                return fail("--ss: expected a positive integer");
        } else if (arg == "--size" && has_value) {
            const std::string_view size = argv[++i];
            const auto x = size.find('x');
            if (x == std::string_view::npos || !parse_int(size.substr(0, x), o.width) ||
                !parse_int(size.substr(x + 1), o.height))
                return fail("--size: expected WxH, e.g. 1920x1080");
        } else if (arg.starts_with("-"))
            return fail(std::format("unknown option {}", arg));
        else
            o.inputs.emplace_back(arg);
    }
    if (o.inputs.empty()) return fail("no input");
    if (!o.output.empty() && o.inputs.size() > 1) return fail("-o needs exactly one input");
    return o;
}

Result<ViewState> load_input(const std::filesystem::path& input) {
    if (input.extension() != ".png") return load_state_file(input);
    auto json = read_png_state(input);
    if (!json) return std::unexpected(json.error());
    ViewState state;
    if (auto applied = apply_json(state, *json); !applied)
        return std::unexpected(
            Error{std::format("{}: {}", input.string(), applied.error().message)});
    return state;
}

std::filesystem::path output_path(const Options& o, const std::filesystem::path& input) {
    if (!o.output.empty()) return o.output;
    std::filesystem::path name = input.filename();
    // Re-rendering a PNG must not overwrite it.
    name.replace_extension(input.extension() == ".png" ? ".render.png" : ".png");
    return o.out_dir / name;
}

} // namespace

int main(int argc, char** argv) {
    auto options = parse(argc, argv);
    if (!options) {
        if (!options.error().message.empty())
            std::fprintf(stderr, "mjrender: %s\n", options.error().message.c_str());
        std::fputs(k_usage, stderr);
        return 2;
    }
    const Options& o = *options;

    auto context = HeadlessContext::create();
    if (!context) {
        std::fprintf(stderr, "mjrender: %s\n", context.error().message.c_str());
        return 1;
    }
    Renderer renderer(ShaderFiles::find(o.shader_dir), (*context)->target());
    if (!o.quiet)
        std::printf("%s; shaders %s\n", (*context)->description().c_str(),
                    renderer.shader_source().description().c_str());

    std::error_code ec;
    if (o.output.empty()) std::filesystem::create_directories(o.out_dir, ec);
    int failures = 0;
    for (const auto& input : o.inputs) {
        const auto start = std::chrono::steady_clock::now();
        auto state = load_input(input);
        for (const auto& setting : o.settings)
            if (state)
                if (auto applied = apply_setting(*state, setting); !applied)
                    state = std::unexpected(applied.error());
        auto image = state ? render_image(renderer, *state, o.width, o.height, o.supersample)
                           : std::unexpected(state.error());
        const auto output = output_path(o, input);
        auto written = image ? write_png(output, *image, to_json(*state))
                             : Result<void>(std::unexpected(image.error()));
        if (!written) {
            std::fprintf(stderr, "mjrender: %s: %s\n", input.string().c_str(),
                         written.error().message.c_str());
            ++failures;
            continue;
        }
        if (!o.quiet)
            std::printf(
                "%s -> %s (%.0f ms)\n", input.string().c_str(), output.string().c_str(),
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                    .count());
    }
    return failures == 0 ? 0 : 1;
}
