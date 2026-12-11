#include "mesh/voxel_field.hpp"

#include "core/compat.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <thread>
#include <vector>

namespace mj {
namespace {

// Pixels per draw straight through: big enough to fill the GPU, small enough to stay far
// from driver watchdogs at high iteration counts. The browser reads back RGBA into memory,
// four times the pixels' size: fewer there.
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
        return mj::unexpected(Error{mj::format("GL error 0x{:x} {}", error, what)});
    return {};
}

// What a pass changes of the GL state: saved when it starts a step and restored before it
// pauses, so the viewer draws its frames in between as if nothing had happened.
struct GlState {
    GLint draw_framebuffer = 0, read_framebuffer = 0, program = 0, vao = 0, active_texture = 0,
          texture = 0, pack_buffer = 0, pack_alignment = 4, unpack_alignment = 4;
    GLint viewport[4] = {0, 0, 0, 0}, scissor[4] = {0, 0, 0, 0};
    GLboolean scissor_test = GL_FALSE;

    static GlState save() {
        GlState s;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &s.draw_framebuffer);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &s.read_framebuffer);
        glGetIntegerv(GL_CURRENT_PROGRAM, &s.program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &s.vao);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &s.active_texture);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &s.texture);
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &s.pack_buffer);
        glGetIntegerv(GL_PACK_ALIGNMENT, &s.pack_alignment);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &s.unpack_alignment);
        glGetIntegerv(GL_VIEWPORT, s.viewport);
        glGetIntegerv(GL_SCISSOR_BOX, s.scissor);
        s.scissor_test = glIsEnabled(GL_SCISSOR_TEST);
        return s;
    }
    void restore() const {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(draw_framebuffer));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(read_framebuffer));
        glUseProgram(static_cast<GLuint>(program));
        glBindVertexArray(static_cast<GLuint>(vao));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
        glActiveTexture(static_cast<GLenum>(active_texture));
        glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(pack_buffer));
        glPixelStorei(GL_PACK_ALIGNMENT, pack_alignment);
        glPixelStorei(GL_UNPACK_ALIGNMENT, unpack_alignment);
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glScissor(scissor[0], scissor[1], scissor[2], scissor[3]);
        if (scissor_test)
            glEnable(GL_SCISSOR_TEST);
        else
            glDisable(GL_SCISSOR_TEST);
    }
};

Task<Result<void>> build(Program& program, ShaderFiles files, GlslTarget target,
                         std::vector<std::string> defines, Budget& budget) {
    auto vertex = assemble_shader(files, "fullscreen.vert", target);
    if (!vertex) co_return mj::unexpected(vertex.error());
    auto fragment = assemble_shader(files, "voxel_field.frag", target, defines);
    if (!fragment) co_return mj::unexpected(fragment.error());
    program.build(std::move(*vertex), std::move(*fragment));
    while (program.building()) {
        program.poll();
        if (program.building()) {
            if (budget.unlimited()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            co_await budget.next_frame();
        }
    }
    if (!program.id())
        co_return mj::unexpected(Error{mj::format("voxel_field.frag: {}", program.error())});
    co_return Result<void>{};
}

} // namespace

VoxelField::VoxelField() : pacing_(straight_through()) {}

VoxelField::Pacing VoxelField::straight_through() {
    return {k_pixels_per_draw, k_pixels_per_draw};
}

VoxelField::Pacing VoxelField::interactive() {
    return {1ll << 20, 1ll << 18};
}

Result<std::unique_ptr<VoxelField>> VoxelField::create(const ShaderFiles& files,
                                                       GlslTarget target) {
    Budget unlimited;
    return mj::run(create(files, target, unlimited), unlimited);
}

Task<Result<std::unique_ptr<VoxelField>>> VoxelField::create(ShaderFiles files, GlslTarget target,
                                                             Budget& budget) {
    std::unique_ptr<VoxelField> field(new VoxelField);
    field->files_ = std::move(files);
    field->target_ = target;
    auto built = co_await field->build_programs(0, budget);
    if (!built) co_return mj::unexpected(built.error());
    glGenVertexArrays(1, &field->vao_);
    // GLES and WebGL 2 render to R32F only with EXT_color_buffer_float.
    const GlState viewer = GlState::save();
    GLuint texture = 0, framebuffer = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, 1, 1, 0, GL_RED, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    field->float_targets_ = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    viewer.restore();
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &texture);
    while (glGetError() != GL_NO_ERROR) {
    }
    co_return std::move(field);
}

Task<Result<void>> VoxelField::build_programs(int a, Budget& budget) {
    if (field_[a].id() && solid_[a].id()) co_return Result<void>{};
    // Named, not braced lists in the co_await: GCC 11 crashes on those (internal compiler error
    // in build_special_member_call).
    std::vector<std::string> defines;
    if (a > 0) {
        defines.emplace_back("MJ_ORBIT4 1");
        defines.push_back(mj::format("{} 1", k_program_algebras[a - 1].define));
    }
    auto built = co_await build(field_[a], files_, target_, defines, budget);
    if (!built) co_return mj::unexpected(built.error());
    defines.push_back("MJ_OUTPUT_SOLID 1");
    built = co_await build(solid_[a], files_, target_, defines, budget);
    if (!built) co_return mj::unexpected(built.error());
    co_return Result<void>{};
}

VoxelField::~VoxelField() {
    if (vao_) glDeleteVertexArrays(1, &vao_);
}

Result<void> VoxelField::evaluate(const FieldGrid& grid, const Consume& consume,
                                  const Needed& needed) {
    Budget unlimited;
    return mj::run(evaluate(grid, consume, needed, unlimited), unlimited);
}

Task<Result<void>> VoxelField::evaluate(FieldGrid grid, Consume consume, Needed needed,
                                        Budget& budget) {
    const int nx = grid.n[0], ny = grid.n[1];
    std::vector<float> slab(static_cast<std::size_t>(nx) * ny);
    const int a = static_cast<int>(algebra(grid.formula, grid.power));
    auto built = co_await build_programs(a, budget);
    if (!built) co_return built;
    co_return co_await pass(
        field_[a], grid, false, 0.0f,
        [&](int k, const std::uint8_t* tile, std::size_t stride) {
            for (int y = 0; y < ny; ++y)
                std::memcpy(&slab[static_cast<std::size_t>(y) * nx], tile + y * stride,
                            sizeof(float) * nx);
            consume(k, slab);
        },
        std::move(needed), budget);
}

Result<void> VoxelField::classify(const FieldGrid& grid, double threshold,
                                  const ConsumeBytes& consume) {
    Budget unlimited;
    return mj::run(classify(grid, threshold, consume, unlimited), unlimited);
}

Task<Result<void>> VoxelField::classify(FieldGrid grid, double threshold, ConsumeBytes consume,
                                        Budget& budget) {
    const int nx = grid.n[0], ny = grid.n[1];
    std::vector<std::uint8_t> slab(static_cast<std::size_t>(nx) * ny);
    const int a = static_cast<int>(algebra(grid.formula, grid.power));
    auto built = co_await build_programs(a, budget);
    if (!built) co_return built;
    co_return co_await pass(
        solid_[a], grid, true, to_float(threshold),
        [&](int k, const std::uint8_t* tile, std::size_t stride) {
            for (int y = 0; y < ny; ++y)
                std::memcpy(&slab[static_cast<std::size_t>(y) * nx], tile + y * stride, nx);
            consume(k, slab);
        },
        {}, budget);
}

Task<Result<void>> VoxelField::pass(const Program& program, FieldGrid grid, bool bytes,
                                    float threshold, Deliver deliver, Needed needed,
                                    Budget& budget) {
    const int nx = grid.n[0], ny = grid.n[1], nz = grid.n[2];
    GLint max_size = 0, max_viewport[2] = {0, 0};
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_size);
    glGetIntegerv(GL_MAX_VIEWPORT_DIMS, max_viewport);
    max_size = std::min({max_size, max_viewport[0], max_viewport[1]});
    if (nx > max_size || ny > max_size)
        co_return mj::unexpected(Error{
            mj::format("slabs of {}x{} exceed the GPU's {} pixels per side", nx, ny, max_size)});

    // Tiles: as many slabs per read-back as fit the pixel budget and the texture size.
    const long long slab_pixels = static_cast<long long>(nx) * ny;
    int tiles = static_cast<int>(std::clamp(pacing_.batch_pixels / slab_pixels, 1ll, 1ll * nz));
    const int tiles_x =
        std::min(static_cast<int>(std::ceil(std::sqrt(double(tiles)))), max_size / nx);
    const int tiles_y = std::min((tiles + tiles_x - 1) / tiles_x, max_size / ny);
    tiles = tiles_x * tiles_y;
    const int width = tiles_x * nx, height = tiles_y * ny;
    // Each draw covers a band of whole rows of the target.
    const int band_rows =
        static_cast<int>(std::clamp(pacing_.draw_pixels / width, 1ll, 1ll * height));
    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    const std::size_t pixel_size = bytes ? 1 : sizeof(float);

    GlState viewer = GlState::save();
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
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, needed ? width : 1, needed ? height : 1, 0, GL_RED,
                 GL_UNSIGNED_BYTE, nullptr);

#ifndef __EMSCRIPTEN__
    glGenBuffers(2, pack);
    for (const GLuint buffer : pack) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, buffer);
        glBufferData(GL_PIXEL_PACK_BUFFER, static_cast<GLsizeiptr>(pixels * pixel_size), nullptr,
                     GL_STREAM_READ);
    }
#endif
    viewer.restore();

    // Our state is bound during a step, the viewer's while paused and at the end. Destroyed
    // while paused (cancelled), the pass leaves the viewer's state alone.
    bool ours = false;
    const GLuint id = program.id();
    const auto bind = [&] {
        viewer = GlState::save();
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glUseProgram(id);
        glBindVertexArray(vao_);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, mask);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glViewport(0, 0, width, height);
        glEnable(GL_SCISSOR_TEST);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        ours = true;
    };
    const auto unbind = [&] {
        viewer.restore();
        ours = false;
    };
    struct Cleanup {
        GLuint& target;
        GLuint& framebuffer;
        GLuint& mask;
        GLuint* pack;
        bool& ours;
        const std::function<void()> unbind;
        ~Cleanup() {
            if (ours) unbind();
            glDeleteBuffers(2, pack);
            glDeleteFramebuffers(1, &framebuffer);
            glDeleteTextures(1, &target);
            glDeleteTextures(1, &mask);
        }
    } cleanup{target, framebuffer, mask, pack, ours, unbind};
    if (!complete) co_return mj::unexpected(Error{"voxel field framebuffer incomplete"});
    bind();
    if (auto ok = gl_check("setting up the voxel field"); !ok) co_return ok;

    uniform(glGetUniformLocation(id, "u_corner"), grid.corner);
    uniform(glGetUniformLocation(id, "u_step_x"), grid.step[0]);
    uniform(glGetUniformLocation(id, "u_step_y"), grid.step[1]);
    uniform(glGetUniformLocation(id, "u_step_z"), grid.step[2]);
    glUniform2i(glGetUniformLocation(id, "u_slab_size"), nx, ny);
    glUniform1i(glGetUniformLocation(id, "u_tiles_x"), tiles_x);
    glUniform1i(glGetUniformLocation(id, "u_max_iterations"), grid.max_iterations);
    glUniform1f(glGetUniformLocation(id, "u_bailout2"), to_float(grid.bailout * grid.bailout));
    glUniform1f(glGetUniformLocation(id, "u_threshold"), threshold);
    uniform(glGetUniformLocation(id, "u_fixed"),
            is_julia(grid.formula) ? grid.fixed.c : grid.fixed.z0);
    glUniform1i(glGetUniformLocation(id, "u_julia"), is_julia(grid.formula) ? 1 : 0);
    glUniform1i(glGetUniformLocation(id, "u_power"), grid.power);
    glUniform1i(glGetUniformLocation(id, "u_use_mask"), needed ? 1 : 0);
    glUniform1i(glGetUniformLocation(id, "u_mask"), 0);
    const GLint first_slab = glGetUniformLocation(id, "u_first_slab");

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
    // WebGL 2 cannot map buffers for reading, and only RGBA is sure to be readable: each band
    // into memory as RGBA, synchronously, right after its draw; then the red channel.
    std::vector<std::uint8_t> rgba(4 * static_cast<std::size_t>(width) * band_rows * pixel_size),
        red(pixels * pixel_size);
#else
    auto read_back = [&](int batch) -> Result<void> {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pack[batch % 2]);
        const auto* data = static_cast<const std::uint8_t*>(
            glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, static_cast<GLsizeiptr>(pixels * pixel_size),
                             GL_MAP_READ_BIT));
        if (!data) return mj::unexpected(Error{"cannot map the read-back buffer"});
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
        for (int y0 = 0; y0 < height; y0 += band_rows) {
            const int rows = std::min(band_rows, height - y0);
            glScissor(0, y0, width, rows);
            glDrawArrays(GL_TRIANGLES, 0, 3);
#ifdef __EMSCRIPTEN__
            glReadPixels(0, y0, width, rows, GL_RGBA, bytes ? GL_UNSIGNED_BYTE : GL_FLOAT,
                         rgba.data());
            if (auto ok = gl_check("reading back the voxel field"); !ok) co_return ok;
            const std::size_t band_pixels = static_cast<std::size_t>(width) * rows;
            std::uint8_t* to = &red[static_cast<std::size_t>(y0) * width * pixel_size];
            for (std::size_t i = 0; i < band_pixels; ++i)
                std::memcpy(&to[i * pixel_size], &rgba[4 * i * pixel_size], pixel_size);
#else
            if (budget.expired()) glFlush(); // the GPU works on it while the viewer draws
#endif
            budget.progress((batch + double(y0 + rows) / height) / batches);
            if (budget.expired()) {
                unbind();
                co_await budget;
                bind();
            }
        }
#ifdef __EMSCRIPTEN__
        deliver_tiles(batch, red.data());
#else
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pack[batch % 2]);
        glReadPixels(0, 0, width, height, GL_RED, bytes ? GL_UNSIGNED_BYTE : GL_FLOAT, nullptr);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        if (auto ok = gl_check("drawing the voxel field"); !ok) co_return ok;
        // The previous batch is read while this one is computed.
        if (batch > 0)
            if (auto ok = read_back(batch - 1); !ok) co_return ok;
#endif
    }
#ifndef __EMSCRIPTEN__
    if (auto ok = read_back(batches - 1); !ok) co_return ok;
#endif
    co_return Result<void>{};
}

} // namespace mj
