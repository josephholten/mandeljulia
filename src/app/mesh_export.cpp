#include "app/mesh_export.hpp"

#include "core/compat.hpp"
#include "mesh/mesh_io.hpp"
#ifdef __EMSCRIPTEN__
#include "app/web.hpp"

#include <emscripten/heap.h>
#endif

#include <SDL3/SDL_log.h>

#include <chrono>
#include <new>

namespace mj {
namespace {

double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

std::string with_commas(std::size_t n) {
    std::string digits = std::to_string(n), out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return out;
}

} // namespace

SliceMeshOptions MeshExportOptions::default_options() {
    SliceMeshOptions options;
#ifdef __EMSCRIPTEN__
    // Single-threaded and with a synchronous read-back: in Chrome on a laptop's integrated
    // GPU (Radeon 780M) jan_default takes 0.5 s at 256^3; 192^3, under half the voxels,
    // leaves room for phones.
    options.resolution = 192;
#endif
    return options;
}

MeshExport::MeshExport() = default;
MeshExport::~MeshExport() = default;

void MeshExport::start(const ViewState& state, const MeshExportOptions& options,
                       std::filesystem::path file) {
    if (job_) return;
    file.replace_extension(options.format == MeshFormat::stl ? ".stl" : ".ply");
    job_ = Job{state, options, std::move(file)};
    status_ = mj::format("meshing at {}^3 ...", options.mesh.resolution);
    SDL_Log("%s", status_.c_str());
    failed_ = false;
}

void MeshExport::update(const ShaderFiles& shaders, GlslTarget target) {
    if (!job_ || ++job_->frames < 2) return; // the frame saying "meshing" first
    const Job job = std::move(*job_);
    try {
        run(job, shaders, target);
    } catch (const std::bad_alloc&) { // natively; the web build stays below its limit
        status_ =
            mj::format("mesh export failed: out of memory at {}^3", job.options.mesh.resolution);
        failed_ = true;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", status_.c_str());
    }
    job_.reset();
}

void MeshExport::run(const Job& job, const ShaderFiles& shaders, GlslTarget target) {
    const auto fail = [&](const std::string& message) {
        status_ = "mesh export failed: " + message;
        failed_ = true;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", status_.c_str());
    };
    const auto start = std::chrono::steady_clock::now();
    if (!field_) {
        auto created = VoxelField::create(shaders, target);
        if (!created) return fail(created.error().message);
        field_ = std::move(*created);
        if (!field_->float_targets())
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "mesh export: no float render targets (EXT_color_buffer_float), "
                        "the surface will be terraced");
    }
    SliceMeshStats stats;
    auto mesh = mesh_slice(job.state, job.options.mesh, *field_, stats);
    if (!mesh) return fail(mesh.error().message);
    const double meshed = seconds_since(start);

    const auto write_start = std::chrono::steady_clock::now();
    auto written = job.options.format == MeshFormat::stl ? write_stl(job.file, *mesh)
                                                         : write_ply(job.file, *mesh);
    if (!written) return fail(written.error().message);
    std::error_code ec;
    const double megabytes = static_cast<double>(std::filesystem::file_size(job.file, ec)) / 1e6;
#ifdef __EMSCRIPTEN__
    web::download(job.file,
                  job.options.format == MeshFormat::stl ? "model/stl" : "application/octet-stream");
    std::filesystem::remove(job.file, ec); // the download has its own copy
#endif
    const double write_seconds = seconds_since(write_start);

    const double cleanup = stats.close_seconds + stats.fill_seconds + stats.components_seconds;
#ifdef __EMSCRIPTEN__
    const std::string name = job.file.filename().string() + " downloaded";
#else
    const std::string name = "wrote " + job.file.string();
#endif
    status_ = mj::format("{}: {} triangles, {:.1f} MB, {:.1f} s", name,
                          with_commas(mesh->triangles.size()), megabytes, meshed + write_seconds);
    SDL_Log("mesh export %s, %d^3: %s triangles, %.1f MB; field %.2f s, cleanup %.2f s, surface "
            "%.2f s (marching cubes %.2f s), write %.2f s, total %.2f s",
            job.file.string().c_str(), job.options.mesh.resolution,
            with_commas(mesh->triangles.size()).c_str(), megabytes, stats.field_seconds, cleanup,
            stats.surface_seconds, stats.marching_cubes_seconds, write_seconds,
            meshed + write_seconds);
#ifdef __EMSCRIPTEN__
    SDL_Log("memory %.0f MB of %.0f MB", static_cast<double>(emscripten_get_heap_size()) / 1e6,
            static_cast<double>(emscripten_get_heap_max()) / 1e6);
#endif
}

} // namespace mj
