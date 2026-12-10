// Assemble every shader program for each GLSL target and validate it with glslangValidator.
//   mj_shader_check <glslangValidator> <shader root> <output dir>
// The complex function programs are built with expressions that use every function of
// complex.glsl, translated by core/expression.

#include "core/compat.hpp"
#include "core/expression.hpp"
#include "gpu/shader_source.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 4) {
        std::fprintf(stderr,
                     "usage: mj_shader_check <glslangValidator> <shader root> <output dir>\n");
        return 2;
    }
    const std::filesystem::path validator = argv[1], root = argv[2], out = argv[3];
    std::filesystem::create_directories(out);

    struct Target {
        mj::GlslTarget target;
        const char* name;
    };
    const Target targets[] = {{mj::GlslTarget::gl460, "gl460"},
                              {mj::GlslTarget::gl410, "gl410"},
                              {mj::GlslTarget::es300, "es300"}};

    std::vector<mj::ProgramSpec> programs(std::begin(mj::k_programs), std::end(mj::k_programs));
    programs.insert(programs.end(), std::begin(mj::k_tool_programs), std::end(mj::k_tool_programs));
    programs.insert(programs.end(), std::begin(mj::k_function_programs),
                    std::end(mj::k_function_programs));
    auto z = mj::Expression::parse("exp(u) + log(u) - sqrt(u) * sin(u) / cos(u) + tan(u)^2 + "
                                   "sinh(u)^-1 + cosh(u)^u - tanh(u)^0.5");
    auto w = mj::Expression::parse("conj(u) + abs(u) + arg(u) + re(u) + im(u) + gamma(u) + "
                                   "2xy + 3i - pi e");
    if (!z || !w) {
        std::printf("FAIL sample expressions: %s\n", (!z ? z : w).error().what().c_str());
        return 1;
    }
    const std::vector<std::string> function_defines = {"MJ_Z(u) " + z->glsl(),
                                                       "MJ_W(u) " + w->glsl()};
    auto is_function_program = [](const mj::ProgramSpec& program) {
        return std::ranges::any_of(mj::k_function_programs, [&](const mj::ProgramSpec& p) {
            return std::string_view(p.name) == program.name;
        });
    };

    int failures = 0;
    for (const mj::ProgramSpec& program : programs)
        for (const Target& target : targets)
            for (const char* file : {program.vertex, program.fragment}) {
                const std::filesystem::path path(file);
                std::vector<std::string> defines;
                if (program.define && file == program.fragment)
                    defines.emplace_back(program.define);
                if (is_function_program(program)) defines = function_defines; // both stages
                auto source = mj::assemble_shader(mj::ShaderFiles::directory(root), path,
                                                  target.target, defines);
                const std::string label = mj::format("{} {} {}", program.name, target.name, file);
                if (!source) {
                    std::printf("FAIL %s: %s\n", label.c_str(), source.error().message.c_str());
                    ++failures;
                    continue;
                }
                // glslang infers the stage from the extension.
                const auto assembled = out / mj::format("{}.{}.{}{}", program.name, path.stem().string(),
                                                         target.name, path.extension().string());
                std::ofstream(assembled, std::ios::binary) << source->text;
                const std::string command =
                    mj::format("\"{}\" \"{}\"", validator.string(), assembled.string());
                const int status = std::system(command.c_str());
                std::printf("%s %s\n", status == 0 ? "ok  " : "FAIL", label.c_str());
                failures += status != 0;
            }
    return failures == 0 ? 0 : 1;
}
