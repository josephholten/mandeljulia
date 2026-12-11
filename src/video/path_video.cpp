#include "video/path_video.hpp"

#include "core/compat.hpp"
#include "core/formulas.hpp"
#include "core/perturbation.hpp"

#include <algorithm>

namespace mj {

Result<std::unique_ptr<PathVideo>> PathVideo::create(Path path, const PathVideoOptions& options) {
    if (path.keys.empty()) return mj::unexpected(Error{"the path has no keys"});
    if (options.width < 1 || options.height < 1 || options.supersample < 1 || options.shutter < 1)
        return mj::unexpected(Error{"empty video size, supersampling or shutter"});
    for (const auto& setting : options.settings) {
        ViewState probe = path.keys.front().state;
        if (auto applied = apply_setting(probe, setting); !applied)
            return mj::unexpected(applied.error());
    }
    if (options.fps > 0.0) path.fps = options.fps;
    std::unique_ptr<PathVideo> video(new PathVideo);
    PathVideo& v = *video;
    v.path_ = std::move(path);
    v.options_ = options;
    const int total = v.path_.frame_count();
    v.first_ = std::clamp(options.first_frame, 0, total);
    v.end_ = options.end_frame < 0 ? total : std::clamp(options.end_frame, v.first_, total);
    v.frame_ = v.first_;
    return video;
}

namespace {

// The view as drawn: settings, then the section placed and the autofocus lock's focus found
// for this image, every frame anew (where it meets nothing, the state's focus_distance stays).
ViewState as_drawn(ViewState state, const PathVideoOptions& o, bool quality) {
    for (const auto& setting : o.settings) (void)apply_setting(state, setting); // checked before
    if (quality) state = with_quality(std::move(state), o.quality);
    place_section(state);
    apply_autofocus(state, o.width, o.height);
    return state;
}

} // namespace

ViewState PathVideo::frame_state(int frame) const {
    return as_drawn(state_at(path_, path_.frame_time(frame)), options_, false);
}

ViewState PathVideo::moment_state(int frame, int moment) const {
    // Moments spread evenly over the frame's interval, centred on the frame time.
    const int n = options_.shutter;
    const double t = path_.frame_time(frame) + ((moment + 0.5) / n - 0.5) / path_.fps;
    return as_drawn(state_at(path_, t), options_, true);
}

Result<PathVideo::Wait> PathVideo::prepare(Renderer& renderer) {
    if (done()) return Wait::nothing;
    if (!tiled_) {
        drawn_ = moment_state(frame_, moment_);
        TiledOptions tiled;
        tiled.width = options_.width;
        tiled.height = options_.height;
        tiled.supersample = options_.supersample;
        tiled.part_seconds = options_.part_seconds;
        auto created = TiledRender::create(drawn_, tiled);
        if (!created) return mj::unexpected(created.error());
        tiled_ = std::move(*created);
        if (!tiled_->note().empty()) note_ = tiled_->note();
        image_ = Image{options_.width, options_.height, {}};
        image_.rgba.reserve(4 * static_cast<size_t>(options_.width) * options_.height);
    }
    renderer.prepare(tiled_->state()); // without bloom, if it is left out
    if (!renderer.ready(tiled_->state())) {
        if (!renderer.building() && !renderer.error().empty())
            return mj::unexpected(Error{renderer.error()});
        return Wait::shaders;
    }
    // As mjrender has always done (prepare_reference): a reference that fits exactly stays.
    if (use_perturbation(drawn_)) {
        const auto& reference = renderer.reference();
        if (!reference || reference_fit(*reference, drawn_) != ReferenceFit::exact)
            return Wait::reference;
    }
    return Wait::nothing;
}

Result<std::optional<Image>> PathVideo::step(Renderer& renderer, Clock::time_point deadline) {
    if (done()) return std::optional<Image>();
    if (!tiled_) return mj::unexpected(Error{"PathVideo::step before prepare"});
    auto drawn = tiled_->step(renderer, deadline);
    if (!drawn) return mj::unexpected(drawn.error());
    const auto rows = tiled_->rows();
    image_.rgba.insert(image_.rgba.end(), rows.begin(), rows.end());
    tiled_->take(tiled_->rows_ready());
    if (!tiled_->finished()) return std::optional<Image>();
    tiled_.reset();
    moments_.push_back(std::move(image_));
    image_ = {};
    if (++moment_ < options_.shutter) return std::optional<Image>();
    Image frame = moments_.size() == 1 ? std::move(moments_.front()) : average(moments_);
    moments_.clear();
    moment_ = 0;
    ++frame_;
    return std::optional<Image>(std::move(frame));
}

void PathVideo::skip() {
    if (done()) return;
    tiled_.reset();
    image_ = {};
    moments_.clear();
    moment_ = 0;
    ++frame_;
}

double PathVideo::progress() const {
    const int count = end_ - first_;
    if (count <= 0) return 1.0;
    double frame = frame_ - first_;
    if (!done()) {
        const double moment = tiled_ ? tiled_->progress() : 0.0;
        frame += (moment_ + moment) / options_.shutter;
    }
    return frame / count;
}

void PathVideo::set_part_seconds(double seconds) {
    options_.part_seconds = seconds;
    if (tiled_) tiled_->set_part_seconds(seconds);
}

Result<Image> render_next_frame(Renderer& renderer, PathVideo& video) {
    if (video.done()) return mj::unexpected(Error{"no frames left"});
    for (int shader_waits = 0;;) {
        auto wait = video.prepare(renderer);
        if (!wait) return mj::unexpected(wait.error());
        if (*wait == PathVideo::Wait::shaders) {
            if (std::string error = renderer.wait_for_shaders(); !error.empty())
                return mj::unexpected(Error{error});
            if (++shader_waits > 2)
                return mj::unexpected(Error{"the shaders for this view do not build"});
            continue;
        }
        if (*wait == PathVideo::Wait::reference) {
            renderer.set_reference(
                std::make_shared<const ReferenceOrbit>(compute_reference(video.drawn_state())));
            continue;
        }
        auto frame = video.step(renderer, PathVideo::Clock::now());
        if (!frame) return mj::unexpected(frame.error());
        if (*frame) return std::move(**frame);
    }
}

// --- PathVideoJob ---------------------------------------------------------------------------

PathVideoJob::ReferenceTask::~ReferenceTask() {
    cancel = true;
    if (thread.joinable()) thread.join();
}

Result<std::unique_ptr<PathVideoJob>>
PathVideoJob::create(Path path, const PathVideoOptions& options, FrameQueue::Open open,
                     FrameQueue::Cleanup cleanup, int queue, bool frame_states) {
    auto video = PathVideo::create(std::move(path), options);
    if (!video) return mj::unexpected(video.error());
    std::unique_ptr<PathVideoJob> job(new PathVideoJob);
    job->video_ = std::move(*video);
    job->frame_states_ = frame_states;
    // The encoder opens (and probes encoders) while the first frame is drawn.
    job->queue_ = std::make_unique<FrameQueue>(std::move(open), queue, std::move(cleanup));
    return job;
}

PathVideoJob::~PathVideoJob() {
    cancel();
    reference_.reset(); // joins
    queue_.reset();     // joins
}

Result<bool> PathVideoJob::fail(std::string message) {
    stage_ = Stage::failed;
    pending_.reset();
    if (reference_) reference_->cancel = true;
    queue_->abort(); // the cleanup removes what was written
    return mj::unexpected(Error{std::move(message)});
}

void PathVideoJob::cancel() {
    if (stage_ != Stage::finished && stage_ != Stage::failed) stage_ = Stage::failed;
    pending_.reset();
    if (reference_) reference_->cancel = true;
    queue_->abort();
}

bool PathVideoJob::idle() const {
    return queue_->done() && (!reference_ || reference_->done);
}

double PathVideoJob::progress() const {
    // Drawing is most of the work; the rest is the encoder catching up.
    const int count = std::max(frame_count(), 1);
    return 0.95 * video_->progress() + 0.05 * std::min(handed_, count) / count;
}

Result<bool> PathVideoJob::update(Renderer& renderer, Clock::time_point deadline) {
    if (stage_ == Stage::finished || stage_ == Stage::failed) return true;
    renderer.poll(); // background shader builds
    // The encoder failed (it did not open, or a frame did not encode).
    if (!closed_ && queue_->done()) {
        const auto result = queue_->result();
        return fail(result ? "the encoder stopped" : result.error().message);
    }
    while (true) {
        if (pending_) {
            if (!queue_->has_room()) {
                stage_ = Stage::encoder;
                return false;
            }
            if (auto pushed = queue_->push(std::move(*pending_), std::move(pending_state_));
                !pushed)
                return fail(pushed.error().message);
            pending_.reset();
            pending_state_.clear();
            ++handed_;
        }
        if (video_->done()) {
            if (!closed_) queue_->close();
            closed_ = true;
            stage_ = Stage::finishing;
            if (!queue_->done()) return false;
            if (auto result = queue_->result(); !result) return fail(result.error().message);
            stage_ = Stage::finished;
            return true;
        }
        if (Clock::now() >= deadline) return false;
        auto wait = video_->prepare(renderer);
        if (!wait) return fail(wait.error().message);
        if (*wait == PathVideo::Wait::shaders) {
            stage_ = Stage::shaders;
            return false;
        }
        if (*wait == PathVideo::Wait::reference) {
            stage_ = Stage::reference;
            if (reference_ && reference_->done) {
                renderer.set_reference(std::move(reference_->result));
                reference_.reset();
                continue;
            }
            if (!reference_) {
                reference_ = std::make_unique<ReferenceTask>();
                ReferenceTask& task = *reference_;
                task.target = video_->drawn_state();
                task.thread = std::thread([&task] {
                    task.result = std::make_shared<const ReferenceOrbit>(
                        compute_reference(task.target, &task.cancel));
                    task.done = true;
                });
            }
            return false;
        }
        stage_ = Stage::drawing;
        const int frame = video_->frame();
        auto drawn = video_->step(renderer, deadline);
        if (!drawn) return fail(drawn.error().message);
        if (*drawn) {
            pending_ = std::move(**drawn);
            if (frame_states_) pending_state_ = to_json(video_->frame_state(frame));
        }
    }
}

} // namespace mj
