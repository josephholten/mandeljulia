#include "app/image_export.hpp"

#include "core/compat.hpp"
#include "core/image.hpp"
#include "core/perturbation.hpp"
#include "gpu/tiled.hpp"
#ifdef __EMSCRIPTEN__
#include "app/web.hpp"
#endif

#include <SDL3/SDL_log.h>

#include <algorithm>
#include <new>
#include <vector>

namespace mj {
namespace {

using Clock = std::chrono::steady_clock;

// Work per frame: at least this, more while the view itself takes long to draw, up to half
// its time and k_max_slice_ms (as the mesh export, app/mesh_export.hpp).
#ifdef __EMSCRIPTEN__
constexpr double k_slice_ms = 8.0;
#else
constexpr double k_slice_ms = 12.0;
#endif
constexpr double k_view_share = 0.5;
constexpr double k_max_slice_ms = 100.0;

double milliseconds(Clock::duration d) {
    return std::chrono::duration<double, std::milli>(d).count();
}

} // namespace

std::string export_limits(const ImageExportOptions& o) {
    if (o.width < 1 || o.height < 1) return "the size is empty";
    if (o.width > k_max_export_side || o.height > k_max_export_side ||
        static_cast<double>(o.width) * o.height > k_max_export_pixels)
        return mj::format("at most {} pixels per side and {:.0f} megapixels", k_max_export_side,
                          k_max_export_pixels / 1e6);
    if (o.supersample < 1 || o.supersample > k_max_export_supersample)
        return mj::format("supersampling 1 to {}", k_max_export_supersample);
    return {};
}

struct ImageExport::Job {
    ViewState state;        // the view with the quality overrides
    std::string state_json; // the view's, for the PNG
    TiledOptions options;
    std::filesystem::path file;
    std::shared_ptr<const ReferenceOrbit> reference; // deep views: once one fits exactly
    std::unique_ptr<TiledRender> tiled;
    std::unique_ptr<PngWriter> writer;
    std::string stage = "shaders";
    Clock::time_point started = Clock::now(), last_frame = started;
    std::vector<double> frame_ms; // between the frames that worked on it
    double last_work_ms = 0.0;
    double work_seconds = 0.0;
    double seconds_per_row = 0.0; // compressing, measured

    // Draws and compresses until `deadline`; returns whether the file is complete.
    Result<bool> work(Renderer& renderer, Clock::time_point deadline);
};

ImageExport::ImageExport() = default;
ImageExport::~ImageExport() {
    shutdown();
}

void ImageExport::start(const ViewState& view, int window_width, int window_height,
                        const ImageExportOptions& options, std::filesystem::path file) {
    if (job_) {
        cancel();
        SDL_Log("image export: the running one gave way to the new request");
    }
    failed_ = false;
    if (std::string limits = export_limits(options); !limits.empty()) return fail(limits);
    job_ = std::make_unique<Job>();
    job_->state = with_quality(view, options.quality);
    job_->state_json = to_json(view);
    job_->options.width = options.width;
    job_->options.height = options.height;
    job_->options.supersample = options.supersample;
    job_->options.frame =
        frame_image(window_width, window_height, options.width, options.height, options.framing);
    job_->options.part_seconds = 0.5e-3 * k_slice_ms;
    job_->file = std::move(file);
    status_.clear();
    SDL_Log("exporting %dx%d (%dx%d samples per pixel) ...", options.width, options.height,
            options.supersample, options.supersample);
}

void ImageExport::cancel() {
    if (!job_) return;
    const bool partial = job_->writer != nullptr;
    const std::filesystem::path file = job_->file;
    job_.reset(); // frees the GL targets and the rows
    std::error_code ec;
    if (partial) std::filesystem::remove(file, ec);
    status_ = "image export cancelled";
    failed_ = false;
    SDL_Log("%s", status_.c_str());
}

void ImageExport::shutdown() {
    if (job_) cancel();
}

double ImageExport::progress() const {
    return job_ && job_->tiled ? job_->tiled->progress() : 0.0;
}

std::string_view ImageExport::stage() const {
    return job_ ? std::string_view(job_->stage) : std::string_view();
}

const ViewState* ImageExport::wants_reference() const {
    return job_ && use_perturbation(job_->state) && !job_->reference ? &job_->state : nullptr;
}

Result<bool> ImageExport::Job::work(Renderer& renderer, Clock::time_point deadline) {
    if (!tiled) {
        auto created = TiledRender::create(state, options);
        if (!created) return mj::unexpected(created.error());
        tiled = std::move(*created);
        if (!tiled->note().empty())
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "image export: %s", tiled->note().c_str());
    }
    renderer.prepare(tiled->state()); // without bloom, if it is left out
    if (!renderer.ready(tiled->state())) {
        stage = "shaders";
        if (!renderer.building() && !renderer.error().empty())
            return mj::unexpected(Error{renderer.error()});
        return false;
    }
    if (use_perturbation(state) && !reference) {
        const auto& current = renderer.reference();
        if (!current || reference_fit(*current, state) != ReferenceFit::exact) {
            stage = "reference orbit";
            return false;
        }
        reference = current;
    }
    if (!writer) {
        auto opened = PngWriter::create(file, options.width, options.height, state_json);
        if (!opened) return mj::unexpected(opened.error());
        writer = std::move(*opened);
        stage = "drawing";
    }
    // The view may have moved on to another reference: this export's is lent to the renderer
    // while it draws.
    const std::shared_ptr<const ReferenceOrbit> viewer_reference = renderer.reference();
    const bool lend = reference && viewer_reference != reference;
    if (lend) renderer.set_reference(reference);
    // Half of the slice for drawing, the rest (at least) for compressing.
    const auto start = Clock::now();
    Result<bool> drawn = tiled->step(renderer, start + (deadline - start) / 2);
    if (lend) renderer.set_reference(viewer_reference);
    if (!drawn) return mj::unexpected(drawn.error());
    // Compressing: as many rows as fit before the deadline at the rate measured, at least one
    // per frame.
    for (bool first = true; tiled->rows_ready() > 0; first = false) {
        const double left = std::chrono::duration<double>(deadline - Clock::now()).count();
        if (left <= 0.0 && !first) break;
        const int rows =
            seconds_per_row > 0.0
                ? std::clamp(static_cast<int>(left / seconds_per_row), 1, tiled->rows_ready())
                : 1;
        const auto bytes = tiled->rows().first(4 * static_cast<size_t>(options.width) * rows);
        const auto before = Clock::now();
        if (auto written = writer->write_rows(bytes); !written)
            return mj::unexpected(written.error());
        tiled->take(rows);
        const double rate = std::chrono::duration<double>(Clock::now() - before).count() / rows;
        seconds_per_row = seconds_per_row > 0.0 ? 0.5 * (seconds_per_row + rate) : rate;
    }
    if (!tiled->finished()) return false;
    stage = "writing";
    if (auto finished = writer->finish(); !finished) return mj::unexpected(finished.error());
    return true;
}

bool ImageExport::update(Renderer& renderer) {
    if (!job_) return false;
    Job& job = *job_;
    const auto now = Clock::now();
    const double frame_ms = milliseconds(now - job.last_frame);
    job.frame_ms.push_back(frame_ms);
    job.last_frame = now;
    const double slice_ms =
        std::clamp(k_view_share * (frame_ms - job.last_work_ms), k_slice_ms, k_max_slice_ms);
    job.options.part_seconds = 0.5e-3 * slice_ms; // half the slice draws
    if (job.tiled) job.tiled->set_part_seconds(job.options.part_seconds);
    Result<bool> done = false;
#ifdef __cpp_exceptions
    try {
#endif
        done = job.work(renderer, now + std::chrono::duration_cast<Clock::duration>(
                                            std::chrono::duration<double, std::milli>(slice_ms)));
#ifdef __cpp_exceptions
    } catch (const std::bad_alloc&) { // natively; the web build stays below its limits
        done = mj::unexpected(Error{"out of memory"});
    }
#endif
    job.last_work_ms = milliseconds(Clock::now() - now);
    job.work_seconds += job.last_work_ms / 1000.0;
    if (done && !*done) return false;
    if (done) {
        finish(job);
        job_.reset();
        return true;
    }
    fail(done.error().message);
    const bool partial = job.writer != nullptr;
    const std::filesystem::path file = job.file;
    job_.reset();
    std::error_code ec;
    if (partial) std::filesystem::remove(file, ec);
    return true;
}

void ImageExport::fail(const std::string& message) {
    status_ = "image export failed: " + message;
    failed_ = true;
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", status_.c_str());
}

void ImageExport::finish(Job& job) {
    std::error_code ec;
    const double megabytes = static_cast<double>(std::filesystem::file_size(job.file, ec)) / 1e6;
#ifdef __EMSCRIPTEN__
    web::download(job.file, "image/png");
    std::filesystem::remove(job.file, ec); // the download has its own copy
    const std::string name = job.file.filename().string() + " downloaded";
#else
    const std::string name = "saved " + job.file.string();
#endif
    const double total = std::chrono::duration<double>(Clock::now() - job.started).count();
    std::vector<double> frames = job.frame_ms;
    std::ranges::sort(frames);
    const double median = frames.empty() ? 0.0 : frames[frames.size() / 2];
    const double longest = frames.empty() ? 0.0 : frames.back();
    const std::string& note = job.tiled->note();
    status_ = mj::format("{} ({}x{}, {:.1f} MB, {:.1f} s){}{}", name, job.options.width,
                         job.options.height, megabytes, total, note.empty() ? "" : "; ", note);
    // mj::format rather than %zu, which MinGW's printf checking does not know.
    SDL_Log("%s", mj::format("image export {}, {}x{} at {}x{}: {:.1f} MB, {:.2f} s (working "
                             "{:.2f} s); {} frames meanwhile, median {:.1f} ms, longest {:.1f} ms",
                             job.file.string(), job.options.width, job.options.height,
                             job.options.supersample, job.options.supersample, megabytes, total,
                             job.work_seconds, frames.size(), median, longest)
                      .c_str());
}

} // namespace mj
