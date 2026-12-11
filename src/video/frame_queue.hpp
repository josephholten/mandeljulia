#pragma once

// Encoding on a thread of its own, so that whoever renders never waits for the encoder: frames
// go into a small bounded queue, and one thread opens the writer, writes the frames in order and
// finishes the file. Encoders that keep a device (VAAPI) see it on that one thread only.
// mjrender pushes and waits when the queue is full; the viewer's video export
// (video/path_video.hpp) only pushes when there is room, and keeps the frame otherwise.

#include "video/video.hpp"

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace mj {

class FrameQueue {
public:
    using Open = std::function<Result<std::unique_ptr<VideoWriter>>()>;
    // Run on the thread when it ends without finish() (abort, a failure): e.g. removes the
    // partial file, after the writer is gone.
    using Cleanup = std::function<void()>;

    // Starts the thread, which first calls `open`; `capacity` frames may wait (at least 1).
    FrameQueue(Open open, int capacity, Cleanup cleanup = {});
    // Aborts unless finished, and waits for the thread.
    ~FrameQueue();
    FrameQueue(const FrameQueue&) = delete;
    FrameQueue& operator=(const FrameQueue&) = delete;

    // Whether push() takes a frame without waiting.
    bool has_room() const;
    // Queues a frame and its state (PNG frames keep it); with `wait`, waits while the queue is
    // full. Fails once the writer failed (to open, or to write).
    Result<void> push(Image frame, std::string state_json = {}, bool wait = false);
    // No more frames: the thread writes what is queued and finishes the file.
    void close();
    // Drops the queued frames and stops without finishing the file; does not wait for the frame
    // being encoded. The cleanup runs on the thread.
    void abort();

    bool done() const; // the thread has ended (finished, failed or aborted)
    // After done(): whether the file was finished, or why not.
    Result<void> result() const;
    // Waits for the thread to end (mjrender), then result().
    Result<void> wait();

    std::string description() const; // the writer's, once it is open
    int queued() const;
    double encode_seconds() const; // spent in the writer so far

private:
    struct Item {
        Image image;
        std::string state_json;
    };
    void run(Open open);

    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Item> items_;
    int capacity_ = 1;
    bool closed_ = false, aborted_ = false, done_ = false;
    std::string error_; // the writer failed
    std::string description_;
    double encode_seconds_ = 0.0;
    Cleanup cleanup_;
    std::thread thread_; // last: starts once the rest is set up
};

} // namespace mj
