#include "core/image.hpp"

#include "core/compat.hpp"
#include "core/embedded.hpp"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <stb_image.h>
#include <stb_image_write.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <array>
#include <cmath>
#include <fstream>
#include <memory>
#include <sstream>

namespace mj {
namespace {

constexpr std::string_view k_png_signature = "\x89PNG\r\n\x1a\n";
constexpr std::string_view k_state_keyword = "mj-state";

std::uint32_t crc32(std::string_view data) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t n = 0; n < 256; ++n) {
            std::uint32_t c = n;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[n] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xFFFFFFFFu;
    for (unsigned char byte : data) c = table[(c ^ byte) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

void append_u32(std::string& out, std::uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) out += static_cast<char>((value >> shift) & 0xFF);
}

std::uint32_t read_u32(std::string_view bytes) {
    std::uint32_t value = 0;
    for (int i = 0; i < 4; ++i) value = (value << 8) | static_cast<unsigned char>(bytes[i]);
    return value;
}

// iTXt: keyword, 0, compression flag 0, method 0, empty language, 0, empty translation, 0, text.
std::string itxt_chunk(std::string_view keyword, std::string_view text) {
    std::string type_and_data = "iTXt";
    type_and_data += keyword;
    type_and_data.append("\0\0\0\0\0", 5);
    type_and_data += text;
    std::string chunk;
    append_u32(chunk, static_cast<std::uint32_t>(type_and_data.size() - 4));
    chunk += type_and_data;
    append_u32(chunk, crc32(type_and_data));
    return chunk;
}

Result<std::string> read_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return mj::unexpected(Error{mj::format("{}: cannot open", path.string())});
    std::ostringstream bytes;
    bytes << file.rdbuf();
    return std::move(bytes).str();
}

double srgb_to_linear(double s) {
    return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
}

double linear_to_srgb(double l) {
    return l <= 0.0031308 ? 12.92 * l : 1.055 * std::pow(l, 1.0 / 2.4) - 0.055;
}

} // namespace

Image downsample(const Image& image, int factor) {
    if (factor <= 1) return image;
    static const auto to_linear = [] {
        std::array<double, 256> t{};
        for (int i = 0; i < 256; ++i) t[i] = srgb_to_linear(i / 255.0);
        return t;
    }();
    Image out{image.width / factor, image.height / factor, {}};
    out.rgba.resize(4 * static_cast<size_t>(out.width) * out.height);
    const double weight = 1.0 / (factor * factor);
    for (int y = 0; y < out.height; ++y)
        for (int x = 0; x < out.width; ++x) {
            double sum[4] = {};
            for (int dy = 0; dy < factor; ++dy)
                for (int dx = 0; dx < factor; ++dx) {
                    const size_t i =
                        4 * (static_cast<size_t>(y * factor + dy) * image.width + x * factor + dx);
                    for (int c = 0; c < 3; ++c) sum[c] += to_linear[image.rgba[i + c]];
                    sum[3] += image.rgba[i + 3];
                }
            const size_t o = 4 * (static_cast<size_t>(y) * out.width + x);
            for (int c = 0; c < 3; ++c)
                out.rgba[o + c] =
                    static_cast<std::uint8_t>(std::lround(255.0 * linear_to_srgb(sum[c] * weight)));
            out.rgba[o + 3] = static_cast<std::uint8_t>(std::lround(sum[3] * weight));
        }
    return out;
}

Image average(std::span<const Image> images) {
    if (images.size() <= 1) return images.empty() ? Image{} : images.front();
    std::array<double, 256> to_linear{};
    for (int i = 0; i < 256; ++i) to_linear[i] = srgb_to_linear(i / 255.0);
    Image out{images.front().width, images.front().height, {}};
    out.rgba.resize(images.front().rgba.size());
    const double weight = 1.0 / static_cast<double>(images.size());
    for (size_t i = 0; i < out.rgba.size(); i += 4) {
        double sum[4] = {};
        for (const Image& image : images) {
            for (int c = 0; c < 3; ++c) sum[c] += to_linear[image.rgba[i + c]];
            sum[3] += image.rgba[i + 3];
        }
        for (int c = 0; c < 3; ++c)
            out.rgba[i + c] =
                static_cast<std::uint8_t>(std::lround(255.0 * linear_to_srgb(sum[c] * weight)));
        out.rgba[i + 3] = static_cast<std::uint8_t>(std::lround(sum[3] * weight));
    }
    return out;
}

Result<void> write_png(const std::filesystem::path& path, const Image& image,
                       std::string_view state_json) {
    int length = 0;
    std::unique_ptr<unsigned char, decltype(&std::free)> encoded(
        stbi_write_png_to_mem(image.rgba.data(), 4 * image.width, image.width, image.height, 4,
                              &length),
        std::free);
    if (!encoded)
        return mj::unexpected(Error{mj::format("{}: PNG encoding failed", path.string())});
    const std::string_view png(reinterpret_cast<const char*>(encoded.get()),
                               static_cast<size_t>(length));
    // The signature and IHDR (8 + 25 bytes) come first; metadata goes right after.
    constexpr size_t after_ihdr = 8 + 25;
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << png.substr(0, after_ihdr) << itxt_chunk(k_state_keyword, state_json)
         << png.substr(after_ihdr);
    if (!file) return mj::unexpected(Error{mj::format("{}: cannot write", path.string())});
    return {};
}

Result<Image> read_png(const std::filesystem::path& path) {
    auto bytes = read_file(path);
    if (!bytes) return mj::unexpected(bytes.error());
    int width = 0, height = 0, channels = 0;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes->data()),
                              static_cast<int>(bytes->size()), &width, &height, &channels, 4),
        stbi_image_free);
    if (!pixels)
        return mj::unexpected(Error{mj::format("{}: {}", path.string(), stbi_failure_reason())});
    Image image{width, height, {}};
    image.rgba.assign(pixels.get(), pixels.get() + 4 * static_cast<size_t>(width) * height);
    return image;
}

Result<std::string> read_png_state(const std::filesystem::path& path) {
    auto bytes = read_file(path);
    if (!bytes) return mj::unexpected(bytes.error());
    std::string_view png = *bytes;
    if (!png.starts_with(k_png_signature))
        return mj::unexpected(Error{mj::format("{}: not a PNG file", path.string())});
    for (size_t at = k_png_signature.size(); at + 12 <= png.size();) {
        const size_t length = read_u32(png.substr(at));
        if (at + 12 + length > png.size()) break;
        const std::string_view type = png.substr(at + 4, 4);
        const std::string_view data = png.substr(at + 8, length);
        if (type == "iTXt" && data.starts_with(k_state_keyword) &&
            data.size() > k_state_keyword.size() && data[k_state_keyword.size()] == '\0') {
            std::string_view rest = data.substr(k_state_keyword.size() + 1);
            if (rest.size() < 2 || rest[0] != '\0')
                return mj::unexpected(Error{mj::format("{}: compressed mj-state", path.string())});
            rest.remove_prefix(2);
            for (int skip = 0; skip < 2; ++skip) { // language tag, translated keyword
                const size_t end = rest.find('\0');
                if (end == std::string_view::npos) break;
                rest.remove_prefix(end + 1);
            }
            return std::string(rest);
        }
        if (type == "IEND") break;
        at += 12 + length;
    }
    return mj::unexpected(Error{mj::format("{}: no mj state in this PNG", path.string())});
}

std::optional<std::string_view> example_json(std::string_view name) {
    if (name.ends_with(".json")) name.remove_suffix(5);
    if (name.starts_with("states/")) name.remove_prefix(7);
    if (name.starts_with("docs/")) name.remove_prefix(5);
    for (const EmbeddedFile& example : embedded_states())
        if (example.name == name) return example.data;
    return std::nullopt;
}

Result<ViewState> load_example(std::string_view name) {
    const auto json = example_json(name);
    if (!json)
        return mj::unexpected(Error{mj::format("{}: no such file or built-in example", name)});
    ViewState state;
    if (auto applied = apply_json(state, *json); !applied)
        return mj::unexpected(Error{mj::format("{}: {}", name, applied.error().message)});
    return state;
}

Result<ViewState> load_view(const std::filesystem::path& input) {
    if (input.extension() == ".png") {
        auto json = read_png_state(input);
        if (!json) return mj::unexpected(json.error());
        ViewState state;
        if (auto applied = apply_json(state, *json); !applied)
            return mj::unexpected(
                Error{mj::format("{}: {}", input.string(), applied.error().message)});
        return state;
    }
    std::error_code error;
    if (!std::filesystem::exists(input, error)) return load_example(input.generic_string());
    return load_state_file(input);
}

} // namespace mj
