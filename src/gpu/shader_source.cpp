#include "gpu/shader_source.hpp"

#include "core/embedded.hpp"

#include <format>
#include <fstream>
#include <regex>
#include <sstream>

namespace mj {
namespace {

constexpr int k_max_include_depth = 16;

std::string_view header(GlslTarget target) {
    switch (target) {
    case GlslTarget::gl460:
        return "#version 460 core\n#define MJ_GL 1\n";
    case GlslTarget::gl410:
        return "#version 410 core\n#define MJ_GL 1\n";
    case GlslTarget::es300:
        return "#version 300 es\nprecision highp float;\nprecision highp int;\n#define MJ_GLES 1\n";
    }
    return "";
}

struct Assembler {
    const ShaderFiles& files;
    ShaderSource out;

    Result<void> append(const std::filesystem::path& file, int depth) {
        if (depth > k_max_include_depth)
            return std::unexpected(
                Error{std::format("{}: includes nested too deeply", file.string())});
        auto text = files.read(file);
        if (!text) return std::unexpected(text.error());
        std::istringstream stream(std::move(*text));

        const int index = static_cast<int>(out.files.size());
        out.files.push_back(file);
        out.text += std::format("#line 1 {}\n", index);

        std::string line;
        int number = 0;
        while (std::getline(stream, line)) {
            ++number;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::string_view view = line;
            const auto start = view.find_first_not_of(" \t");
            if (start != std::string_view::npos && view.substr(start).starts_with("#include")) {
                const auto open = view.find('"');
                const auto close = view.rfind('"');
                if (open == std::string_view::npos || close <= open)
                    return std::unexpected(Error{
                        std::format("{}:{}: expected #include \"file\"", file.string(), number)});
                const std::filesystem::path included(view.substr(open + 1, close - open - 1));
                if (auto ok = append(included, depth + 1); !ok) return ok;
                out.text += std::format("#line {} {}\n", number + 1, index);
                continue;
            }
            out.text += line;
            out.text += '\n';
        }
        return {};
    }
};

} // namespace

Result<std::string> ShaderFiles::read(const std::filesystem::path& file) const {
    if (root_.empty()) {
        for (const EmbeddedFile& embedded : embedded_shaders())
            if (embedded.name == file.generic_string()) return std::string(embedded.data);
        return std::unexpected(Error{std::format("{}: not built in", file.generic_string())});
    }
    std::ifstream stream(root_ / file, std::ios::binary);
    if (!stream) return std::unexpected(Error{std::format("{}: cannot open", file.string())});
    std::ostringstream text;
    text << stream.rdbuf();
    return std::move(text).str();
}

ShaderFiles ShaderFiles::find(const std::filesystem::path& requested) {
    if (!requested.empty()) return directory(requested);
#ifdef MJ_SOURCE_SHADER_DIR
    std::error_code ec;
    if (std::filesystem::is_directory(MJ_SOURCE_SHADER_DIR, ec))
        return directory(MJ_SOURCE_SHADER_DIR);
#endif
    return embedded();
}

std::optional<std::filesystem::path>
ShaderFiles::disk_path(const std::filesystem::path& file) const {
    if (root_.empty()) return std::nullopt;
    return root_ / file;
}

std::string ShaderFiles::description() const {
    return root_.empty() ? "built in" : root_.string();
}

Result<ShaderSource> assemble_shader(const ShaderFiles& files, const std::filesystem::path& file,
                                     GlslTarget target, std::span<const std::string> defines) {
    Assembler assembler{files, {}};
    assembler.out.text = header(target);
    for (const std::string& define : defines)
        assembler.out.text += std::format("#define {}\n", define);
    if (auto ok = assembler.append(file, 0); !ok) return std::unexpected(ok.error());
    return std::move(assembler.out);
}

std::string map_log_to_files(const std::string& log, const ShaderSource& source) {
    // Mesa: "0:12(5): error", NVIDIA: "0(12) : error", ANGLE: "ERROR: 0:12:".
    static const std::regex reference(R"((\d+)(?::(\d+)|\((\d+)\)))");
    std::string result;
    auto last = log.cbegin();
    for (std::sregex_iterator it(log.begin(), log.end(), reference), end; it != end; ++it) {
        const std::smatch& match = *it;
        const size_t index = std::stoul(match[1].str());
        if (index >= source.files.size()) continue;
        const std::string line = match[2].matched ? match[2].str() : match[3].str();
        result.append(last, match[0].first);
        result += std::format("{}:{}", source.files[index].generic_string(), line);
        last = match[0].second;
    }
    result.append(last, log.cend());
    return result;
}

} // namespace mj
