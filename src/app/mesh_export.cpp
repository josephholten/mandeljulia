#include "app/mesh_export.hpp"

#include "core/compat.hpp"
#include "mesh/mesh_io.hpp"
#ifdef __EMSCRIPTEN__
#include "app/web.hpp"

#include <emscripten/heap.h>
#endif

#include <SDL3/SDL_log.h>

#include <algorithm>
#include <chrono>
#include <new>
#include <optional>
#include <vector>

namespace mj {
namespace {

using Clock = std::chrono::steady_clock;

// The slice grows to this share of the view's own time per frame, up to the cap.
constexpr double k_view_share = 0.5;
constexpr double k_max_slice_ms = 100.0;

double milliseconds(Clock::duration d) {
    return std::chrono::duration<double, std::milli>(d).count();
}

double seconds_since(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

std::string with_commas(std::size_t n) {
    std::string digits = std::to_string(n), out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return out;
}

struct Written {
    std::size_t triangles = 0;
    double write_seconds = 0.0;
};

} // namespace

// One export: what it meshes, and the coroutine doing it. Declared in this order so the
// coroutine, which refers to the rest, is destroyed first.
struct MeshExport::Job {
    ViewState state;
    MeshExportOptions options;
    std::filesystem::path file;
    Budget budget;
    SliceMeshStats stats;
    bool writing = false; // the file exists, maybe half written
    Clock::time_point started = Clock::now(), last_frame = started;
    std::vector<double> frame_ms; // between the frames that resumed it
    double work_seconds = 0.0;    // spent in resumes
    double last_work_ms = 0.0;    // of the last resume
    std::optional<Task<Result<Written>>> task;

    Task<Result<Written>> run(std::unique_ptr<VoxelField>& field, ShaderFiles shaders,
                              GlslTarget target);
};

Task<Result<Written>> MeshExport::Job::run(std::unique_ptr<VoxelField>& field, ShaderFiles shaders,
                                           GlslTarget target) {
    if (!field) {
        budget.stage("shaders", 0.0, 0.0);
        auto created = co_await VoxelField::create(shaders, target, budget);
        if (!created) co_return mj::unexpected(created.error());
        field = std::move(*created);
        field->set_pacing(VoxelField::interactive());
        if (!field->float_targets())
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "mesh export: no float render targets (EXT_color_buffer_float), "
                        "the surface will be terraced");
    }
    budget.set_range(0.0, 0.95);
    auto mesh = co_await mesh_slice(state, options.mesh, *field, stats, budget);
    if (!mesh) co_return mj::unexpected(mesh.error());
    budget.set_range(0.0, 1.0);
    budget.stage("writing", 0.95, 1.0);
    writing = true;
    const auto start = Clock::now();
    Result<void> written;
    if (options.format == MeshFormat::stl)
        written = co_await write_stl(file, *mesh, budget);
    else
        written = co_await write_ply(file, *mesh, budget);
    if (!written) co_return mj::unexpected(written.error());
    co_return Written{mesh->triangles.size(), seconds_since(start)};
}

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
    if (job_) {
        cancel();
        SDL_Log("mesh export: the running one gave way to the new request");
    }
    file.replace_extension(options.format == MeshFormat::stl ? ".stl" : ".ply");
    job_ = std::make_unique<Job>();
    job_->state = state;
    job_->options = options;
    job_->file = std::move(file);
    status_.clear();
    failed_ = false;
    SDL_Log("meshing at %d^3 ...", options.mesh.resolution);
}

void MeshExport::cancel() {
    if (!job_) return;
    const bool partial = job_->writing;
    const std::filesystem::path file = job_->file;
    job_.reset(); // destroys the coroutines, and with them the grids and the mesh
    std::error_code ec;
    if (partial) std::filesystem::remove(file, ec);
    status_ = "mesh export cancelled";
    failed_ = false;
    SDL_Log("%s", status_.c_str());
}

void MeshExport::shutdown() {
    job_.reset();
    field_.reset();
}

double MeshExport::progress() const {
    return job_ ? job_->budget.fraction() : 0.0;
}

std::string_view MeshExport::stage() const {
    return job_ ? job_->budget.stage_name() : std::string_view();
}

void MeshExport::update(const ShaderFiles& shaders, GlslTarget target) {
    if (!job_) return;
    Job& job = *job_;
    const auto now = Clock::now();
    double slice_ms = job.options.slice_ms;
    if (job.task) {
        const double frame_ms = milliseconds(now - job.last_frame);
        job.frame_ms.push_back(frame_ms);
        const double view_ms = frame_ms - job.last_work_ms;
        slice_ms = std::clamp(k_view_share * view_ms, slice_ms, std::max(slice_ms, k_max_slice_ms));
    }
    job.last_frame = now;
    if (!job.task) job.task.emplace(job.run(field_, shaders, target));
    job.budget.start_slice(std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double, std::milli>(slice_ms)));
#ifdef __cpp_exceptions
    try {
#endif
        const bool done = job.task->resume(job.budget);
        job.last_work_ms = milliseconds(Clock::now() - now);
        job.work_seconds += job.last_work_ms / 1000.0;
        if (!done) return;
        finish(job);
#ifdef __cpp_exceptions
    } catch (const std::bad_alloc&) { // natively; the web build stays below its limit
        fail(mj::format("out of memory at {}^3", job.options.mesh.resolution));
    }
#endif
    if (!failed_ || !job.writing) {
        job_.reset();
        return;
    }
    const std::filesystem::path file = job.file;
    job_.reset();
    std::error_code ec;
    std::filesystem::remove(file, ec); // half written
}

void MeshExport::fail(const std::string& message) {
    status_ = "mesh export failed: " + message;
    failed_ = true;
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", status_.c_str());
}

void MeshExport::finish(Job& job) {
    Result<Written>& result = job.task->result();
    if (!result) return fail(result.error().message);
    std::error_code ec;
    const double megabytes = static_cast<double>(std::filesystem::file_size(job.file, ec)) / 1e6;
#ifdef __EMSCRIPTEN__
    web::download(job.file,
                  job.options.format == MeshFormat::stl ? "model/stl" : "application/octet-stream");
    std::filesystem::remove(job.file, ec); // the download has its own copy
    const std::string name = job.file.filename().string() + " downloaded";
#else
    const std::string name = "wrote " + job.file.string();
#endif
    const double total = seconds_since(job.started);
    std::vector<double> frames = job.frame_ms;
    std::ranges::sort(frames);
    const double median = frames.empty() ? 0.0 : frames[frames.size() / 2];
    const double longest = frames.empty() ? 0.0 : frames.back();
    const SliceMeshStats& s = job.stats;
    status_ = mj::format("{}: {} triangles, {:.1f} MB, {:.1f} s", name,
                         with_commas(result->triangles), megabytes, total);
    const std::string report = mj::format(
        "mesh export {}, {}^3: {} triangles, {:.1f} MB; field {:.2f} s, cleanup {:.2f} s, "
        "surface {:.2f} s (marching cubes {:.2f} s), write {:.2f} s, total {:.2f} s (working "
        "{:.2f} s); {} frames meanwhile, median {:.1f} ms, longest {:.1f} ms",
        job.file.string(), job.options.mesh.resolution, with_commas(result->triangles), megabytes,
        s.field_seconds, s.close_seconds + s.fill_seconds + s.components_seconds, s.surface_seconds,
        s.marching_cubes_seconds, result->write_seconds, total, job.work_seconds, frames.size(),
        median, longest);
    SDL_Log("%s", report.c_str());
#ifdef __EMSCRIPTEN__
    SDL_Log("memory %.0f MB of %.0f MB", static_cast<double>(emscripten_get_heap_size()) / 1e6,
            static_cast<double>(emscripten_get_heap_max()) / 1e6);
#endif
}

} // namespace mj
