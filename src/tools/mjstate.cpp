// mjstate: the state a PNG from mj (F12) or mjrender carries, or a built-in example, as JSON:
// printed, or written to a file that mj, mjrender and mjmesh open like any state file.

#include "core/compat.hpp"
#include "core/embedded.hpp"
#include "core/image.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {

constexpr const char* k_usage = R"(usage: mjstate INPUT [-o OUT.json]
       mjstate --list

  INPUT       a PNG written by mj or mjrender, or a built-in example by name
  -o FILE     write the JSON to FILE instead of printing it
  --list      the built-in examples (mj's examples menu)
)";

int fail(const std::string& message) {
    std::fprintf(stderr, "mjstate: %s\n", message.c_str());
    return 1;
}

} // namespace

int main(int argc, char** argv) {
    using namespace mj;
    std::filesystem::path input, output;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--list") {
            for (const EmbeddedFile& example : embedded_states())
                std::printf("%.*s\n", static_cast<int>(example.name.size()), example.name.data());
            return 0;
        }
        if (arg == "-o" && i + 1 < argc) {
            output = argv[++i];
        } else if (!arg.starts_with("-") && input.empty()) {
            input = arg;
        } else {
            std::fputs(k_usage, stderr);
            return 2;
        }
    }
    if (input.empty()) {
        std::fputs(k_usage, stderr);
        return 2;
    }

    // The text as it was saved, not re-serialised: a PNG's state, or the example's file.
    std::string json;
    if (input.extension() == ".png") {
        auto text = read_png_state(input);
        if (!text) return fail(text.error().message);
        json = std::move(*text);
    } else if (auto example = example_json(input.generic_string())) {
        json = *example;
    } else {
        return fail(
            mj::format("{}: not a PNG, and no built-in example has that name", input.string()));
    }
    if (!json.ends_with('\n')) json += '\n';

    if (output.empty()) {
        std::fwrite(json.data(), 1, json.size(), stdout);
        return 0;
    }
    std::ofstream file(output, std::ios::binary | std::ios::trunc);
    if (!(file << json)) return fail(mj::format("{}: cannot write", output.string()));
    return 0;
}
