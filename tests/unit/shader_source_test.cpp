#include "gpu/shader_source.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>

using namespace mj;

namespace {

std::filesystem::path
write_files(std::initializer_list<std::pair<const char*, const char*>> files) {
    const auto root = std::filesystem::temp_directory_path() / "mj_shader_source_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    for (const auto& [name, text] : files) std::ofstream(root / name) << text;
    return root;
}

} // namespace

TEST_CASE("includes are inlined with #line directives per file") {
    const auto root =
        write_files({{"main.frag", "// main\n#include \"lib.glsl\"\nvoid main() {}\n"},
                     {"lib.glsl", "float f() { return 1.0; }\n"}});
    const std::string defines[] = {"MJ_TEST 1"};
    auto source = assemble_shader(root, "main.frag", GlslTarget::gl460, defines);
    REQUIRE(source);
    CHECK(source->files.size() == 2);
    CHECK(source->text == "#version 460 core\n#define MJ_GL 1\n#define MJ_TEST 1\n"
                          "#line 1 0\n// main\n"
                          "#line 1 1\nfloat f() { return 1.0; }\n"
                          "#line 3 0\nvoid main() {}\n");
}

TEST_CASE("missing and recursive includes are errors") {
    auto root = write_files({{"a.frag", "#include \"missing.glsl\"\n"}});
    CHECK_FALSE(assemble_shader(root, "a.frag", GlslTarget::es300));
    root = write_files({{"a.frag", "#include \"a.frag\"\n"}});
    CHECK_FALSE(assemble_shader(root, "a.frag", GlslTarget::es300));
}

TEST_CASE("driver logs are mapped to file:line") {
    ShaderSource source{"", {"main.frag", "lib.glsl"}};
    CHECK(map_log_to_files("1:7(12): error: x undeclared", source) ==
          "lib.glsl:7(12): error: x undeclared");                                         // Mesa
    CHECK(map_log_to_files("0(3) : error C1008", source) == "main.frag:3 : error C1008"); // NVIDIA
    CHECK(map_log_to_files("ERROR: 1:2: syntax", source) == "ERROR: lib.glsl:2: syntax"); // ANGLE
}
