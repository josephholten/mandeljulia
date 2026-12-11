#pragma once

// The viewer's video export: a path (the one open, or the keys K recorded) rendered into a video
// file while the viewer keeps running, as mjrender --path renders it (video/path_video.hpp: the
// same frames for the same path and settings). Each frame of the viewer draws a few
// milliseconds of a video frame, in parts (gpu/tiled); finished frames go to an encoder on a
// thread of its own through a small queue (video/frame_queue.hpp), so neither the encoder nor
// the reference orbits of a deep path (computed on another thread) hold up the window. The
// export draws with a renderer of its own, so that its deep-zoom tables follow the path alone,
// as mjrender's do. A cancel, a failure or a reload of the code drops it and removes the
// partial file. Without FFmpeg (or when asked) it writes numbered PNG frames into a folder.
// Natively only: the web build has no FFmpeg (WebCodecs could do it there).

#include "core/path.hpp"
#include "gpu/renderer.hpp"
#include "video/path_video.hpp"
#include "video/video_settings.hpp"

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace mj {

class VideoExport {
public:
    VideoExport();
    ~VideoExport();
    VideoExport(const VideoExport&) = delete;
    VideoExport& operator=(const VideoExport&) = delete;

    // Renders `path` with `settings` into `file` (a folder for PNG frames), the window being
    // window_width x window_height pixels; draws with a renderer of its own, from `shaders`.
    // A running export is cancelled first.
    void start(const Path& path, const VideoExportSettings& settings, int window_width,
               int window_height, std::filesystem::path file, const ShaderFiles& shaders,
               GlslTarget target);
    void cancel();
    // Once per frame, with the GL context current. Returns whether the export ended (saved or
    // failed) in it.
    bool update();
    // Drops a running export and waits for its threads; call while the GL context is there.
    void shutdown();

    bool busy() const { return job_ != nullptr; }
    bool failed() const { return failed_; }
    double progress() const;
    std::string stage() const;
    int frame() const;           // frames handed to the encoder
    int frames() const;          // in the video
    double seconds_left() const; // estimated; < 0: not yet known
    std::string encoder() const;
    const std::string& status() const { return status_; } // the last result or error

private:
    struct Job;
    void fail(const std::string& message);
    void finish(Job& job);
    void drop(std::unique_ptr<Job> job); // its threads wind down in cancelled_

    std::unique_ptr<Job> job_;
    std::vector<std::unique_ptr<PathVideoJob>> cancelled_;
    std::string status_;
    bool failed_ = false;
};

} // namespace mj
