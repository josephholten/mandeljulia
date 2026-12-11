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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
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

// A chunk: length, type, data, CRC of type and data.
std::string png_chunk(std::string_view type, std::string_view data) {
    std::string type_and_data(type);
    type_and_data += data;
    std::string chunk;
    append_u32(chunk, static_cast<std::uint32_t>(data.size()));
    chunk += type_and_data;
    append_u32(chunk, crc32(type_and_data));
    return chunk;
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

// --- PngWriter ---------------------------------------------------------------------------------

namespace {

// Deflate (RFC 1951) of a stream that arrives in pieces, with the fixed Huffman codes:
// matches are found through hash chains over the last 32 KB and taken greedily, as
// stb_image_write does, so the files are about as large as write_png's. One block runs until
// finish(), which ends it and adds an empty final one.
class Deflate {
public:
    explicit Deflate(std::string& out) : out_(out) {
        head_.assign(k_hash_size, -1);
        previous_.assign(k_window, -1);
        bits(0, 1); // not the final block
        bits(1, 2); // fixed codes
    }

    // Compresses `input`, keeping the last bytes back for matches that may go on.
    void write(std::span<const std::uint8_t> input) {
        data_.insert(data_.end(), input.begin(), input.end());
        compress(false);
    }

    void finish() {
        compress(true);
        symbol(256); // end of block
        bits(1, 1);  // the final block: empty
        bits(1, 2);
        symbol(256);
        if (count_ > 0) out_ += static_cast<char>(buffer_ & 0xFF);
        buffer_ = 0;
        count_ = 0;
    }

private:
    static constexpr int k_window = 32768, k_max_match = 258, k_min_match = 3;
    static constexpr int k_hash_bits = 15, k_hash_size = 1 << k_hash_bits;
    static constexpr int k_max_chain = 16; // candidates tried per position

    void bits(std::uint32_t value, int count) {
        buffer_ |= static_cast<std::uint64_t>(value) << count_;
        count_ += count;
        while (count_ >= 8) {
            out_ += static_cast<char>(buffer_ & 0xFF);
            buffer_ >>= 8;
            count_ -= 8;
        }
    }

    // Huffman codes go most significant bit first.
    void code(std::uint32_t value, int length) {
        std::uint32_t reversed = 0;
        for (int i = 0; i < length; ++i) reversed |= ((value >> i) & 1u) << (length - 1 - i);
        bits(reversed, length);
    }

    // A literal/length symbol in the fixed code.
    void symbol(int s) {
        const auto u = static_cast<std::uint32_t>(s);
        if (s < 144)
            code(0x30 + u, 8);
        else if (s < 256)
            code(0x190 + u - 144, 9);
        else if (s < 280)
            code(u - 256, 7);
        else
            code(0xC0 + u - 280, 8);
    }

    void match(int length, int distance) {
        static constexpr int length_base[] = {3,  4,  5,  6,   7,   8,   9,   10,  11, 13,
                                              15, 17, 19, 23,  27,  31,  35,  43,  51, 59,
                                              67, 83, 99, 115, 131, 163, 195, 227, 258};
        static constexpr int length_extra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                               2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static constexpr int distance_base[] = {
            1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
            193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
        int l = 28;
        while (length_base[l] > length) --l;
        symbol(257 + l);
        bits(static_cast<std::uint32_t>(length - length_base[l]), length_extra[l]);
        int d = 29;
        while (distance_base[d] > distance) --d;
        code(static_cast<std::uint32_t>(d), 5);
        bits(static_cast<std::uint32_t>(distance - distance_base[d]), d < 4 ? 0 : d / 2 - 1);
    }

    const std::uint8_t* at(std::int64_t position) const {
        return &data_[static_cast<size_t>(position - base_)];
    }

    std::uint32_t hash(std::int64_t position) const {
        const std::uint8_t* p = at(position);
        const std::uint32_t key = (std::uint32_t{p[0]} << 16) | (std::uint32_t{p[1]} << 8) | p[2];
        return (key * 2654435761u) >> (32 - k_hash_bits);
    }

    void insert(std::int64_t position) {
        const std::uint32_t h = hash(position);
        previous_[static_cast<size_t>(position & (k_window - 1))] = head_[h];
        head_[h] = position;
    }

    void compress(bool final) {
        const std::int64_t end = base_ + static_cast<std::int64_t>(data_.size());
        while (position_ < end) {
            const std::int64_t available = end - position_;
            if (!final && available < k_max_match) break;
            int best = 0;
            std::int64_t distance = 0;
            if (available >= k_min_match) {
                const int longest =
                    static_cast<int>(std::min<std::int64_t>(available, k_max_match));
                const std::uint8_t* here = at(position_);
                std::int64_t candidate = head_[hash(position_)];
                for (int chain = 0;
                     chain < k_max_chain && candidate >= 0 && position_ - candidate <= k_window;
                     ++chain) {
                    const std::uint8_t* there = at(candidate);
                    if (there[best] == here[best]) {
                        int length = 0;
                        while (length < longest && there[length] == here[length]) ++length;
                        if (length > best) {
                            best = length;
                            distance = position_ - candidate;
                            if (best == longest) break;
                        }
                    }
                    // A slot taken over by a newer position ends the chain.
                    const std::int64_t next =
                        previous_[static_cast<size_t>(candidate & (k_window - 1))];
                    if (next >= candidate) break;
                    candidate = next;
                }
                insert(position_);
            }
            if (best >= k_min_match) {
                match(best, static_cast<int>(distance));
                for (int k = 1; k < best; ++k)
                    if (position_ + k + k_min_match <= end) insert(position_ + k);
                position_ += best;
            } else {
                symbol(*at(position_));
                ++position_;
            }
        }
        // Keep the window; drop what lies before it once that is worth the move.
        const std::int64_t keep_from = position_ - k_window;
        if (keep_from - base_ > 4 * k_window) {
            data_.erase(data_.begin(),
                        data_.begin() + static_cast<std::ptrdiff_t>(keep_from - base_));
            base_ = keep_from;
        }
    }

    std::string& out_;
    std::uint64_t buffer_ = 0;
    int count_ = 0;
    std::vector<std::uint8_t> data_; // from base_: the window, then what is not compressed yet
    std::int64_t base_ = 0, position_ = 0;
    std::vector<std::int64_t> head_, previous_; // the last position of each hash; the chains
};

int paeth(int a, int b, int c) {
    const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

} // namespace

struct PngWriter::Stream {
    std::filesystem::path path;
    std::ofstream file;
    int width = 0, height = 0, rows = 0;
    std::vector<std::uint8_t> previous;    // the last row, unfiltered
    std::vector<std::uint8_t> filtered[5]; // the row under each filter, after its type byte
    std::string compressed{"\x78\x01"};    // not yet in an IDAT chunk; zlib's header first
    Deflate deflate{compressed};
    std::uint32_t adler_a = 1, adler_b = 0; // of what goes into the deflate stream

    void add(std::span<const std::uint8_t> bytes) {
        for (const std::uint8_t byte : bytes) {
            adler_a = (adler_a + byte) % 65521u;
            adler_b = (adler_b + adler_a) % 65521u;
        }
        deflate.write(bytes);
    }

    Result<void> flush(size_t at_least) {
        if (compressed.size() < at_least) return {};
        file << png_chunk("IDAT", compressed);
        compressed.clear();
        if (!file) return mj::unexpected(Error{mj::format("{}: cannot write", path.string())});
        return {};
    }
};

PngWriter::PngWriter(std::unique_ptr<Stream> stream) : stream_(std::move(stream)) {}
PngWriter::~PngWriter() = default;

Result<std::unique_ptr<PngWriter>> PngWriter::create(const std::filesystem::path& path, int width,
                                                     int height, std::string_view state_json) {
    if (width < 1 || height < 1)
        return mj::unexpected(Error{mj::format("{}: empty image", path.string())});
    auto stream = std::make_unique<Stream>();
    stream->path = path;
    stream->width = width;
    stream->height = height;
    stream->previous.assign(4 * static_cast<size_t>(width), 0);
    for (auto& row : stream->filtered) row.resize(1 + 4 * static_cast<size_t>(width));
    stream->file.open(path, std::ios::binary | std::ios::trunc);
    std::string header;
    append_u32(header, static_cast<std::uint32_t>(width));
    append_u32(header, static_cast<std::uint32_t>(height));
    header.append("\x08\x06\x00\x00\x00", 5); // 8 bits, RGBA, deflate, filters, no interlace
    stream->file << k_png_signature << png_chunk("IHDR", header)
                 << itxt_chunk(k_state_keyword, state_json);
    if (!stream->file) return mj::unexpected(Error{mj::format("{}: cannot write", path.string())});
    return std::unique_ptr<PngWriter>(new PngWriter(std::move(stream)));
}

Result<void> PngWriter::write_rows(std::span<const std::uint8_t> rgba) {
    Stream& s = *stream_;
    const size_t stride = 4 * static_cast<size_t>(s.width);
    for (size_t first = 0; first + stride <= rgba.size() && s.rows < s.height;
         first += stride, ++s.rows) {
        const std::uint8_t* x = rgba.data() + first;
        const std::uint8_t* up = s.previous.data();
        // Every filter, and the one whose bytes, taken as signed, sum smallest (stb's choice).
        int best = 0;
        long best_sum = -1;
        for (int f = 0; f < 5; ++f) {
            std::uint8_t* out = s.filtered[f].data();
            out[0] = static_cast<std::uint8_t>(f);
            long sum = 0;
            for (size_t i = 0; i < stride; ++i) {
                const int a = i >= 4 ? x[i - 4] : 0, b = up[i], c = i >= 4 ? up[i - 4] : 0;
                const int predicted = f == 0   ? 0
                                      : f == 1 ? a
                                      : f == 2 ? b
                                      : f == 3 ? (a + b) / 2
                                               : paeth(a, b, c);
                const auto value = static_cast<std::uint8_t>(x[i] - predicted);
                out[1 + i] = value;
                sum += std::abs(static_cast<int>(static_cast<std::int8_t>(value)));
            }
            if (best_sum < 0 || sum < best_sum) {
                best_sum = sum;
                best = f;
            }
        }
        s.add(s.filtered[best]);
        std::copy(x, x + stride, s.previous.begin());
    }
    return s.flush(1 << 18);
}

Result<void> PngWriter::finish() {
    Stream& s = *stream_;
    if (s.rows != s.height)
        return mj::unexpected(
            Error{mj::format("{}: {} of {} rows written", s.path.string(), s.rows, s.height)});
    s.deflate.finish();
    append_u32(s.compressed, (s.adler_b << 16) | s.adler_a);
    if (auto flushed = s.flush(0); !flushed) return flushed;
    s.file << png_chunk("IEND", "");
    s.file.close();
    if (!s.file) return mj::unexpected(Error{mj::format("{}: cannot write", s.path.string())});
    return {};
}

int PngWriter::rows_written() const {
    return stream_->rows;
}

} // namespace mj
