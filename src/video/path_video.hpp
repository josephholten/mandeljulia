#pragma once

// A path (core/path.hpp) drawn frame by frame, for videos and numbered PNG frames. mjrender
// --path and the viewer's video export (app/video_export) both draw with PathVideo, so the
// same path and settings give the same frames, bit for bit:
//
//   - frame k shows the path at start + k / fps; with a shutter of N, the mean (in linear
//     light) of N moments spread evenly over the frame's interval;
//   - each moment is the path's state with the settings (mjrender's --set), the quality
//     overrides (the viewer's, core/export_settings.hpp), the section placed and the
//     autofocus lock's focus found at the video's size;
//   - it is drawn by gpu/tiled in parts, which give the pixels of a whole draw whatever their
//     size, so a viewer drawing a few milliseconds per frame gets what mjrender gets at once;
//   - a deep view's reference orbit is kept while it fits the next moment exactly and is
//     otherwise compute_reference(that moment): prepare() says when one is needed, and
//     the caller computes it (mjrender here and now, the viewer on a thread).
//
// The renderer's deep-zoom tables depend on the references and views it drew before, so the
// renderer must draw this path alone, from the first frame on: mjrender's is new, and the
// viewer's export makes one of its own.
//
// render_next_frame is mjrender's loop; PathVideoJob is the viewer's, which draws until a
// deadline each frame and hands finished frames to an encoder thread (video/frame_queue.hpp).

#include "core/export_settings.hpp"
#include "core/path.hpp"
#include "gpu/renderer.hpp"
#include "gpu/tiled.hpp"
#include "video/frame_queue.hpp"

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace mj {

struct PathVideoOptions {
    int width = 1920, height = 1080;
    int supersample = 2;                 // per axis
    int shutter = 1;                     // moments averaged per frame (motion blur)
    double fps = 0.0;                    // 0: the path's
    int first_frame = 0, end_frame = -1; // frames [first, end), -1: to the last
    std::vector<std::string> settings;   // KEY=VALUE, as mjrender's --set
    ExportQuality quality;               // none set: the path's own
    double part_seconds = 0.25;          // what a part of a frame should take (gpu/tiled)
};

class PathVideo {
public:
    using Clock = TiledRender::Clock;
    enum class Wait { nothing, shaders, reference };

    // Checks the settings; `path` with the options' fps, if one is given.
    static Result<std::unique_ptr<PathVideo>> create(Path path, const PathVideoOptions& options);

    const Path& path() const { return path_; }
    const PathVideoOptions& options() const { return options_; }
    int first() const { return first_; }
    int end() const { return end_; }
    int frame() const { return frame_; } // the next frame to come out
    bool done() const { return frame_ >= end_; }

    // A frame's state as a PNG frame carries it: at the frame's time, with the settings, the
    // section placed and the focus found (without the quality overrides, as image exports).
    ViewState frame_state(int frame) const;
    // What is drawn for a moment of a frame.
    ViewState moment_state(int frame, int moment) const;

    // Sets up the moment to draw next and asks the renderer for its shaders. Returns what the
    // drawing waits for: the shaders (they build in the background; poll the renderer), or a
    // reference orbit for drawn_state() (Renderer::set_reference). Fails if they do not build.
    Result<Wait> prepare(Renderer& renderer);
    const ViewState& drawn_state() const { return drawn_; } // after prepare()
    // Draws parts of the frame until `deadline` (at least one), once prepare() waits for
    // nothing. Returns the frame when it is complete.
    Result<std::optional<Image>> step(Renderer& renderer, Clock::time_point deadline);
    // The next frame comes from elsewhere (mjrender's PNG frames from an earlier run).
    void skip();

    double progress() const; // the share of the frames done, the current one in part
    void set_part_seconds(double seconds);
    const std::string& note() const { return note_; } // what the frames leave out (bloom)

private:
    PathVideo() = default;

    Path path_;
    PathVideoOptions options_;
    int first_ = 0, end_ = 0, frame_ = 0, moment_ = 0;
    ViewState drawn_;
    std::unique_ptr<TiledRender> tiled_; // the moment being drawn
    Image image_;                        // its rows so far
    std::vector<Image> moments_;         // of the frame, drawn
    std::string note_;
};

// mjrender: the next frame of `video`, drawn at once; shaders are waited for and references
// computed here.
Result<Image> render_next_frame(Renderer& renderer, PathVideo& video);

// The viewer's video export: a PathVideo drawn a slice at a time, references computed on a
// thread of their own, frames encoded on another (FrameQueue). update() never waits for
// either. Destroying it cancels it and waits for both threads; cancel() only tells them.
class PathVideoJob {
public:
    using Clock = PathVideo::Clock;
    enum class Stage { shaders, reference, drawing, encoder, finishing, finished, failed };

    // `open` opens the writer on the encoder's thread, `cleanup` runs there when the file is
    // not finished (it removes the partial file). `queue` frames may wait for the encoder.
    // `frame_states`: each frame goes with its state (PathVideo::frame_state), for PNG frames.
    static Result<std::unique_ptr<PathVideoJob>> create(Path path, const PathVideoOptions& options,
                                                        FrameQueue::Open open,
                                                        FrameQueue::Cleanup cleanup, int queue = 2,
                                                        bool frame_states = false);
    ~PathVideoJob();
    PathVideoJob(const PathVideoJob&) = delete;
    PathVideoJob& operator=(const PathVideoJob&) = delete;

    // Works until `deadline`: draws, hands finished frames to the encoder, and at the end
    // waits (without blocking) for it to finish the file. Returns whether the job ended, as
    // stage() finished or failed; a failure is also returned as the error.
    Result<bool> update(Renderer& renderer, Clock::time_point deadline);
    // Stops drawing, tells the reference thread to stop and the encoder to drop the file.
    void cancel();
    // After cancel(): whether both threads have ended (the partial file is gone then).
    bool idle() const;

    Stage stage() const { return stage_; }
    const PathVideo& video() const { return *video_; }
    int frames_encoded() const { return handed_; } // handed to the encoder
    int frame_count() const { return video_->end() - video_->first(); }
    double progress() const; // drawing and encoding, 0 to 1
    std::string encoder() const { return queue_->description(); }
    double encode_seconds() const { return queue_->encode_seconds(); }
    void set_part_seconds(double seconds) { video_->set_part_seconds(seconds); }

private:
    struct ReferenceTask {
        ~ReferenceTask();
        ViewState target;
        std::atomic<bool> cancel{false}, done{false};
        std::shared_ptr<const ReferenceOrbit> result; // set before done
        std::thread thread;
    };
    PathVideoJob() = default;
    Result<bool> fail(std::string message);

    std::unique_ptr<PathVideo> video_;
    std::unique_ptr<FrameQueue> queue_;
    std::unique_ptr<ReferenceTask> reference_;
    std::optional<Image> pending_; // finished, waiting for room in the queue
    std::string pending_state_;
    int handed_ = 0;
    bool closed_ = false, frame_states_ = false;
    Stage stage_ = Stage::shaders;
};

} // namespace mj
