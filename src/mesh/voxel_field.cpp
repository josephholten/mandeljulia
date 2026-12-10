#include "mesh/voxel_field.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <string>
#include <thread>
#include <vector>

namespace mj {
namespace {

// Pixels per draw: big enough to fill the GPU, small enough to stay far from driver
// watchdogs at high iteration counts. The browser reads back RGBA into memory, four times
// the pixels' size: fewer there.
#ifdef __EMSCRIPTEN__
constexpr long long k_pixels_per_draw = 1ll << 20;
#else
constexpr long long k_pixels_per_draw = 4ll << 20;
#endif

float to_float(double x) {
    return static_cast<float>(std::clamp(x, -double(std::numeric_limits<float>::max()),
                                         double(std::numeric_limits<float>::max())));
}

void uniform(GLint location, const Vec4& v) {
    glUniform4f(location, to_float(v[0]), to_float(v[1]), to_float(v[2]), to_float(v[3]));
}

Result<void> gl_check(const char* what) {
    if (const GLenum error = glGetError(); error != GL_NO_ERROR)
        return std::unexpected(Error{std::format("GL error 0x{:x} {}", error, what)});
    return {};
}

Result<void> build(Program& program, const ShaderFiles& files, GlslTarget target,
                   std::span<const std::string> defines) {
    auto vertex = assemble_shader(files, "fullscreen.vert", target);
    if (!vertex) return std::unexpected(vertex.error());
    auto fragment = assemble_shader(files, "voxel_field.frag", target, defines);
    if (!fragment) return std::unexpected(fragment.error());
    program.build(std::move(*vertex), std::move(*fragment));
    while (program.building()) {
        program.poll();
        if (program.building()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (!program.id())
        return std::unexpected(Error{std::format("voxel_field.frag: {}", program.error())});
    return {};
}

} // namespace

Result<std::unique_ptr<VoxelField>> VoxelField::create(const ShaderFiles& files,
                                                       GlslTarget target) {
    std::unique_ptr<VoxelField> field(new VoxelField);
    if (auto ok = build(field->field_, files, target, {}); !ok) return std::unexpected(ok.error());
    const std::string solid[] = {"MJ_OUTPUT_SOLID 1"};
    if (auto ok = build(field->solid_, files, target, solid); !ok)
        return std::unexpected(ok.error());
    glGenVertexArrays(1, &field->vao_);
    // GLES and WebGL 2 render to R32F only with EXT_color_buffer_float.
    GLuint texture = 0, framebuffer = 0;
    GLint previous = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, 1, 1, 0, GL_RED, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    field->float_targets_ = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previous));
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &texture);
    while (glGetError() != GL_NO_ERROR) {
    }
    return field;
}

VoxelField::~VoxelField() {
    if (vao_) glDeleteVertexArrays(1, &vao_);
}

Result<void> VoxelField::evaluate(const FieldGrid& grid, const Consume& consume,
                                  const Needed& needed) {
    const int nx = grid.n[0], ny = grid.n[1];
    std::vector<float> slab(static_cast<std::size_t>(nx) * ny);
    return run(
        field_, grid, false, 0.0f,
        [&](int k, const std::uint8_t* tile, std::size_t stride) {
            for (int y = 0; y < ny; ++y)
                std::memcpy(&slab[static_cast<std::size_t>(y) * nx], tile + y * stride,
                            sizeof(float) * nx);
            consume(k, slab);
        },
        needed);
}

Result<void> VoxelField::classify(const FieldGrid& grid, double threshold,
                                  const ConsumeBytes& consume) {
    const int nx = grid.n[0], ny = grid.n[1];
    std::vector<std::uint8_t> slab(static_cast<std::size_t>(nx) * ny);
    return run(solid_, grid, true, to_float(threshold),
               [&](int k, const std::uint8_t* tile, std::size_t stride) {
                   for (int y = 0; y < ny; ++y)
                       std::memcpy(&slab[static_cast<std::size_t>(y) * nx], tile + y * stride, nx);
                   consume(k, slab);
               },
               {});
}

Result<void> VoxelField::run(const Program& program, const FieldGrid& grid, bool bytes,
                             float threshold, const Deliver& deliver, const Needed& needed) {
    const int nx = grid.n[0], ny = grid.n[1], nz = grid.n[2];
    GLint max_size = 0, max_viewport[2] = {0, 0};
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_size);
    glGetIntegerv(GL_MAX_VIEWPORT_DIMS, max_viewport);
    max_size = std::min({max_size, max_viewport[0], max_viewport[1]});
    if (nx > max_size || ny > max_size)
        return std::unexpected(Error{
            std::format("slabs of {}x{} exceed the GPU's {} pixels per side", nx, ny, max_size)});

    // Tiles: as many slabs per draw as fit the pixel budget and the texture size.
    const long long slab_pixels = static_cast<long long>(nx) * ny;
    int tiles = static_cast<int>(std::clamp(k_pixels_per_draw / slab_pixels, 1ll, 1ll * nz));
    const int tiles_x =
        std::min(static_cast<int>(std::ceil(std::sqrt(double(tiles)))), max_size / nx);
    const int tiles_y = std::min((tiles + tiles_x - 1) / tiles_x, max_size / ny);
    tiles = tiles_x * tiles_y;
    const int width = tiles_x * nx, height = tiles_y * ny;
    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    const std::size_t pixel_size = bytes ? 1 : sizeof(float);

    GLuint target = 0, framebuffer = 0, mask = 0, pack[2] = {0, 0};
    glGenTextures(1, &target);
    glBindTexture(GL_TEXTURE_2D, target);
    glTexImage2D(GL_TEXTURE_2D, 0, bytes ? GL_R8 : GL_R32F, width, height, 0, GL_RED,
                 bytes ? GL_UNSIGNED_BYTE : GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

    glGenTextures(1, &mask);
    glBindTexture(GL_TEXTURE_2D, mask);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, needed ? width : 1, needed ? height : 1, 0, GL_RED,
                 GL_UNSIGNED_BYTE, nullptr);

    glGenBuffers(2, pack);
    for (const GLuint buffer : pack) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, buffer);
        glBufferData(GL_PIXEL_PACK_BUFFER, static_cast<GLsizeiptr>(pixels * pixel_size), nullptr,
                     GL_STREAM_READ);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);

    struct Cleanup {
        GLuint& target;
        GLuint& framebuffer;
        GLuint& mask;
        GLuint* pack;
        ~Cleanup() {
            glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDeleteBuffers(2, pack);
            glDeleteFramebuffers(1, &framebuffer);
            glDeleteTextures(1, &target);
            glDeleteTextures(1, &mask);
        }
    } cleanup{target, framebuffer, mask, pack};
    if (!complete) return std::unexpected(Error{"voxel field framebuffer incomplete"});
    if (auto ok = gl_check("setting up the voxel field"); !ok) return ok;

    const GLuint id = program.id();
    glUseProgram(id);
    uniform(glGetUniformLocation(id, "u_corner"), grid.corner);
    uniform(glGetUniformLocation(id, "u_step_x"), grid.step[0]);
    uniform(glGetUniformLocation(id, "u_step_y"), grid.step[1]);
    uniform(glGetUniformLocation(id, "u_step_z"), grid.step[2]);
    glUniform2i(glGetUniformLocation(id, "u_slab_size"), nx, ny);
    glUniform1i(glGetUniformLocation(id, "u_tiles_x"), tiles_x);
    glUniform1i(glGetUniformLocation(id, "u_max_iterations"), grid.max_iterations);
    glUniform1f(glGetUniformLocation(id, "u_bailout2"), to_float(grid.bailout * grid.bailout));
    glUniform1f(glGetUniformLocation(id, "u_threshold"), threshold);
    glUniform1i(glGetUniformLocation(id, "u_use_mask"), needed ? 1 : 0);
    glUniform1i(glGetUniformLocation(id, "u_mask"), 0);
    const GLint first_slab = glGetUniformLocation(id, "u_first_slab");
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, mask);
    glBindVertexArray(vao_);
    glViewport(0, 0, width, height);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    std::vector<std::uint8_t> mask_pixels(needed ? pixels : 0), slab_mask;
    const int batches = (nz + tiles - 1) / tiles;
    const std::size_t stride = static_cast<std::size_t>(width) * pixel_size;

    // Tile t of a batch holds slab first + t at pixel (tx * nx, ty * ny), rows bottom to top.
    auto deliver_tiles = [&](int batch, const std::uint8_t* data) {
        for (int t = 0; t < tiles && batch * tiles + t < nz; ++t) {
            const int tx = t % tiles_x, ty = t / tiles_x;
            deliver(batch * tiles + t,
                    data + static_cast<std::size_t>(ty * ny) * stride + tx * nx * pixel_size,
                    stride);
        }
    };
#ifdef __EMSCRIPTEN__
    // WebGL 2 cannot map buffers for reading, and only RGBA is sure to be readable: RGBA into
    // memory, synchronously, then the red channel.
    std::vector<std::uint8_t> rgba(4 * pixels * pixel_size), red(pixels * pixel_size);
    auto read_back = [&](int batch) -> Result<void> {
        glReadPixels(0, 0, width, height, GL_RGBA, bytes ? GL_UNSIGNED_BYTE : GL_FLOAT,
                     rgba.data());
        if (auto ok = gl_check("reading back the voxel field"); !ok) return ok;
        for (std::size_t i = 0; i < pixels; ++i)
            std::memcpy(&red[i * pixel_size], &rgba[4 * i * pixel_size], pixel_size);
        deliver_tiles(batch, red.data());
        return {};
    };
#else
    auto read_back = [&](int batch) -> Result<void> {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pack[batch % 2]);
        const auto* data = static_cast<const std::uint8_t*>(
            glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, static_cast<GLsizeiptr>(pixels * pixel_size),
                             GL_MAP_READ_BIT));
        if (!data) return std::unexpected(Error{"cannot map the read-back buffer"});
        deliver_tiles(batch, data);
        glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        return gl_check("reading back the voxel field");
    };
#endif

    for (int batch = 0; batch < batches; ++batch) {
        if (needed) {
            slab_mask.resize(static_cast<std::size_t>(slab_pixels));
            for (int t = 0; t < tiles; ++t) {
                const int k = batch * tiles + t;
                if (k < nz)
                    needed(k, slab_mask);
                else
                    std::ranges::fill(slab_mask, std::uint8_t{0});
                // R8 is normalised: a needed voxel must read as 1.0, i.e. 255.
                const int tx = t % tiles_x, ty = t / tiles_x;
                for (int y = 0; y < ny; ++y) {
                    std::uint8_t* row =
                        &mask_pixels[static_cast<std::size_t>(ty * ny + y) * width + tx * nx];
                    const std::uint8_t* from = &slab_mask[static_cast<std::size_t>(y) * nx];
                    for (int x = 0; x < nx; ++x) row[x] = from[x] ? 255 : 0;
                }
            }
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RED, GL_UNSIGNED_BYTE,
                            mask_pixels.data());
        }
        glUniform1i(first_slab, batch * tiles);
        glDrawArrays(GL_TRIANGLES, 0, 3);
#ifdef __EMSCRIPTEN__
        if (auto ok = read_back(batch); !ok) return ok;
        continue;
#endif
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pack[batch % 2]);
        glReadPixels(0, 0, width, height, GL_RED, bytes ? GL_UNSIGNED_BYTE : GL_FLOAT, nullptr);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        if (auto ok = gl_check("drawing the voxel field"); !ok) return ok;
        // The previous batch is read while this one is computed.
        if (batch > 0)
            if (auto ok = read_back(batch - 1); !ok) return ok;
    }
#ifdef __EMSCRIPTEN__
    return {};
#else
    return read_back(batches - 1);
#endif
}

} // namespace mj
