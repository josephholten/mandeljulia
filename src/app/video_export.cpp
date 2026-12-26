#include "app/video_export.hpp"

#include "core/compat.hpp"

#include <SDL3/SDL_log.h>

#include <algorithm>
#include <new>

namespace mj {
namespace {

using Clock = std::chrono::steady_clock;

// Work per frame, as the image export's (app/image_export.cpp): at least this, more while the
// view itself takes long to draw, up to half its time and k_max_slice_ms. Encoding runs on its
// own thread, so all of it draws; a part takes about half of it.
constexpr double k_slice_ms = 12.0;
constexpr double k_view_share = 0.5;
constexpr double k_max_slice_ms = 100.0;
// Frames waiting for the encoder at most: up to about 100 MB of them, 1 to 4.
constexpr double k_queue_bytes = 100e6;

double milliseconds(Clock::duration d) {
    return std::chrono::duration<double, std::milli>(d).count();
}

} // namespace

struct VideoExport::Job {
    std::unique_ptr<Renderer> renderer; // the export's own
    std::unique_ptr<PathVideoJob> job;
    std::filesystem::path file;
    bool png_frames = false;
    int width = 0, height = 0, supersample = 1;
    double fps = 30.0;
    Clock::time_point started = Clock::now(), last_frame = started;
    Clock::time_point drawing_since{}; // the first frame's drawing began
    double drawn_at_start = 0.0;
    std::vector<double> frame_ms; // between the viewer's frames while it ran
    double last_work_ms = 0.0, work_seconds = 0.0;
};

VideoExport::VideoExport() = default;
VideoExport::~VideoExport() {
    shutdown();
}

void VideoExport::start(const Path& path, const VideoExportSettings& settings, int window_width,
                        int window_height, std::filesystem::path file, const ShaderFiles& shaders,
                        GlslTarget target) {
    if (job_) {
        cancel();
        SDL_Log("video export: the running one gave way to the new request");
    }
    failed_ = false;
    status_.clear();
    const auto [width, height] = video_size(settings, window_width, window_height);
    if (std::string problem = video_settings_problem(settings, width, height); !problem.empty())
        return fail(problem);
    const bool png_frames = settings.png_frames || !video_libraries_linked();

    PathVideoOptions options;
    options.width = width;
    options.height = height;
    options.supersample = settings.supersample;
    options.shutter = settings.shutter;
    options.fps = settings.fps;
    options.quality = settings.quality;
    options.part_seconds = 0.5e-3 * k_slice_ms;

    FrameQueue::Open open;
    FrameQueue::Cleanup cleanup;
    if (png_frames) {
        open = [file] { return open_png_frames(file); };
        cleanup = [file] { remove_png_frames(file); };
    } else {
        VideoOptions encoding;
        encoding.output = file;
        encoding.width = width;
        encoding.height = height;
        encoding.fps = video_timing(path, settings.fps).fps;
        encoding.codec = settings.codec;
        encoding.encoder = settings.encoder;
        open = [encoding] { return open_video(encoding); };
        cleanup = [file] {
            std::error_code ec;
            std::filesystem::remove(file, ec);
        };
    }
    const double frame_bytes = 4.0 * width * height;
    const int queue = std::clamp(static_cast<int>(k_queue_bytes / frame_bytes), 1, 4);
    auto created =
        PathVideoJob::create(path, options, std::move(open), std::move(cleanup), queue, png_frames);
    if (!created) return fail(created.error().message);
    job_ = std::make_unique<Job>();
    job_->job = std::move(*created);
    job_->renderer = std::make_unique<Renderer>(shaders, target);
    job_->file = std::move(file);
    job_->png_frames = png_frames;
    job_->width = width;
    job_->height = height;
    job_->supersample = settings.supersample;
    job_->fps = job_->job->video().path().fps;
    SDL_Log("video export: %d frames at %dx%d, %g fps, %dx%d samples per pixel%s -> %s ...",
            job_->job->frame_count(), width, height, job_->fps, settings.supersample,
            settings.supersample, settings.shutter > 1 ? ", motion blur" : "",
            job_->file.string().c_str());
}

void VideoExport::drop(std::unique_ptr<Job> job) {
    if (!job) return;
    job->job->cancel();           // the encoder thread removes the partial file
    job->renderer.reset();        // GL objects, while the context is current
    if (job->job->idle()) return; // destroyed with `job`
    cancelled_.push_back(std::move(job->job));
}

void VideoExport::cancel() {
    if (!job_) return;
    drop(std::move(job_));
    status_ = "video export cancelled";
    failed_ = false;
    SDL_Log("%s", status_.c_str());
}

void VideoExport::shutdown() {
    if (job_) cancel();
    cancelled_.clear(); // waits for their threads (and thereby for the files' removal)
}

double VideoExport::progress() const {
    return job_ ? job_->job->progress() : 0.0;
}

std::string VideoExport::stage() const {
    if (!job_) return {};
    switch (job_->job->stage()) {
    case PathVideoJob::Stage::shaders:
        return "shaders";
    case PathVideoJob::Stage::reference:
        return "reference orbit";
    case PathVideoJob::Stage::drawing:
        return "drawing";
    case PathVideoJob::Stage::encoder:
        return "waiting for the encoder";
    case PathVideoJob::Stage::finishing:
        return "finishing the file";
    case PathVideoJob::Stage::finished:
    case PathVideoJob::Stage::failed:
        break;
    }
    return {};
}

int VideoExport::frame() const {
    return job_ ? job_->job->frames_encoded() : 0;
}

int VideoExport::frames() const {
    return job_ ? job_->job->frame_count() : 0;
}

double VideoExport::seconds_left() const {
    if (!job_ || job_->drawing_since == Clock::time_point{}) return -1.0;
    const double done = job_->job->video().progress() - job_->drawn_at_start;
    const double seconds =
        std::chrono::duration<double>(Clock::now() - job_->drawing_since).count();
    if (done < 0.01 || seconds < 1.0) return -1.0;
    return seconds / done * (1.0 - job_->job->video().progress());
}

std::string VideoExport::encoder() const {
    return job_ ? job_->job->encoder() : std::string();
}

bool VideoExport::update() {
    std::erase_if(cancelled_, [](const auto& job) { return job->idle(); });
    if (!job_) return false;
    Job& job = *job_;
    const auto now = Clock::now();
    const double frame_ms = milliseconds(now - job.last_frame);
    job.frame_ms.push_back(frame_ms);
    job.last_frame = now;
    const double slice_ms =
        std::clamp(k_view_share * (frame_ms - job.last_work_ms), k_slice_ms, k_max_slice_ms);
    job.job->set_part_seconds(0.5e-3 * slice_ms);
    Result<bool> done = false;
#ifdef __cpp_exceptions
    try {
#endif
        done = job.job->update(*job.renderer,
                               now + std::chrono::duration_cast<Clock::duration>(
                                         std::chrono::duration<double, std::milli>(slice_ms)));
#ifdef __cpp_exceptions
    } catch (const std::bad_alloc&) {
        done = mj::unexpected(Error{"out of memory"});
    }
#endif
    job.last_work_ms = milliseconds(Clock::now() - now);
    job.work_seconds += job.last_work_ms / 1000.0;
    if (job.drawing_since == Clock::time_point{} &&
        job.job->stage() == PathVideoJob::Stage::drawing) {
        job.drawing_since = now;
        job.drawn_at_start = job.job->video().progress();
    }
    if (done && !*done) return false;
    if (done) {
        finish(job);
        job_.reset();
        return true;
    }
    fail(done.error().message);
    drop(std::move(job_));
    return true;
}

void VideoExport::fail(const std::string& message) {
    status_ = "video export failed: " + message;
    failed_ = true;
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", status_.c_str());
}

void VideoExport::finish(Job& job) {
    std::error_code ec;
    double megabytes = 0.0;
    if (job.png_frames) {
        for (const auto& entry : std::filesystem::directory_iterator(job.file, ec))
            megabytes += static_cast<double>(entry.file_size(ec)) / 1e6;
    } else {
        megabytes = static_cast<double>(std::filesystem::file_size(job.file, ec)) / 1e6;
    }
    const double total = std::chrono::duration<double>(Clock::now() - job.started).count();
    std::vector<double> frames = job.frame_ms;
    std::ranges::sort(frames);
    const auto at = [&](double q) {
        return frames.empty()
                   ? 0.0
                   : frames[static_cast<size_t>(q * static_cast<double>(frames.size() - 1))];
    };
    const std::string& note = job.job->video().note();
    status_ = mj::format("saved {} ({} frames, {}x{}, {:.1f} MB, {:.1f} s){}{}", job.file.string(),
                         job.job->frame_count(), job.width, job.height, megabytes, total,
                         note.empty() ? "" : "; ", note);
    // mj::format rather than %zu, which MinGW's printf checking does not know.
    const std::string log = mj::format(
        "video export {}: {} frames at {}x{}, {}x{} samples, {}: {:.1f} MB, {:.2f} s (drawing "
        "{:.2f} s, encoding {:.2f} s on its thread); {} frames meanwhile, median {:.1f} ms, "
        "95% {:.1f} ms, longest {:.1f} ms",
        job.file.string(), job.job->frame_count(), job.width, job.height, job.supersample,
        job.supersample, job.job->encoder(), megabytes, total, job.work_seconds,
        job.job->encode_seconds(), frames.size(), at(0.5), at(0.95), at(1.0));
    SDL_Log("%s", log.c_str());
}

} // namespace mj
