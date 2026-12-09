// Assemble every shader program for each GLSL target and validate it with glslangValidator.
//   mj_shader_check <glslangValidator> <shader root> <output dir>

#include "gpu/shader_source.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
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

    int failures = 0;
    for (const mj::ProgramSpec& program : programs)
        for (const Target& target : targets)
            for (const char* file : {program.vertex, program.fragment}) {
                const std::filesystem::path path(file);
                std::vector<std::string> defines;
                if (program.define && file == program.fragment) defines.emplace_back(program.define);
                auto source = mj::assemble_shader(mj::ShaderFiles::directory(root), path,
                                                  target.target, defines);
                const std::string label = std::format("{} {} {}", program.name, target.name, file);
                if (!source) {
                    std::printf("FAIL %s: %s\n", label.c_str(), source.error().message.c_str());
                    ++failures;
                    continue;
                }
                // glslang infers the stage from the extension.
                const auto assembled = out / std::format("{}.{}.{}{}", program.name, path.stem().string(),
                                                         target.name, path.extension().string());
                std::ofstream(assembled, std::ios::binary) << source->text;
                const std::string command =
                    std::format("\"{}\" \"{}\"", validator.string(), assembled.string());
                const int status = std::system(command.c_str());
                std::printf("%s %s\n", status == 0 ? "ok  " : "FAIL", label.c_str());
                failures += status != 0;
            }
    return failures == 0 ? 0 : 1;
}
