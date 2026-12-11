#include "video/frame_queue.hpp"

#include "core/compat.hpp"

#include <algorithm>
#include <chrono>

namespace mj {

FrameQueue::FrameQueue(Open open, int capacity, Cleanup cleanup)
    : capacity_(std::max(capacity, 1)), cleanup_(std::move(cleanup)),
      thread_([this, open = std::move(open)]() mutable { run(std::move(open)); }) {}

FrameQueue::~FrameQueue() {
    abort();
    if (thread_.joinable()) thread_.join();
}

void FrameQueue::run(Open open) {
    using Clock = std::chrono::steady_clock;
    Result<std::unique_ptr<VideoWriter>> opened = open();
    std::unique_ptr<VideoWriter> writer;
    std::unique_lock lock(mutex_);
    if (!opened) {
        error_ = opened.error().message;
    } else {
        writer = std::move(*opened);
        description_ = writer->description();
    }
    changed_.notify_all();
    bool finished = false;
    while (writer && error_.empty()) {
        changed_.wait(lock, [&] { return aborted_ || closed_ || !items_.empty(); });
        if (aborted_) break;
        if (items_.empty()) { // closed, everything written
            lock.unlock();
            const auto start = Clock::now();
            const Result<void> ok = writer->finish();
            const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
            lock.lock();
            encode_seconds_ += seconds;
            if (!ok)
                error_ = ok.error().message;
            else
                finished = !aborted_; // a cancel while finishing still drops the file
            break;
        }
        Item item = std::move(items_.front());
        items_.pop_front();
        changed_.notify_all(); // room for one more
        lock.unlock();
        const auto start = Clock::now();
        const Result<void> ok = writer->write_frame(item.image, item.state_json);
        const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
        lock.lock();
        encode_seconds_ += seconds;
        if (!ok) error_ = ok.error().message;
    }
    items_.clear();
    lock.unlock();
    writer.reset(); // on this thread, as it was opened
    if (!finished && cleanup_) cleanup_();
    lock.lock();
    if (!finished && error_.empty()) error_ = "cancelled";
    done_ = true;
    changed_.notify_all();
}

bool FrameQueue::has_room() const {
    const std::scoped_lock lock(mutex_);
    return error_.empty() && !closed_ && !aborted_ && static_cast<int>(items_.size()) < capacity_;
}

Result<void> FrameQueue::push(Image frame, std::string state_json, bool wait) {
    std::unique_lock lock(mutex_);
    if (wait)
        changed_.wait(lock, [&] {
            return !error_.empty() || aborted_ || static_cast<int>(items_.size()) < capacity_;
        });
    if (!error_.empty()) return mj::unexpected(Error{error_});
    if (aborted_ || closed_) return mj::unexpected(Error{"the video is closed"});
    if (static_cast<int>(items_.size()) >= capacity_)
        return mj::unexpected(Error{"the encoder's queue is full"});
    items_.push_back({std::move(frame), std::move(state_json)});
    changed_.notify_all();
    return {};
}

void FrameQueue::close() {
    const std::scoped_lock lock(mutex_);
    closed_ = true;
    changed_.notify_all();
}

void FrameQueue::abort() {
    const std::scoped_lock lock(mutex_);
    if (done_) return;
    aborted_ = true;
    items_.clear();
    changed_.notify_all();
}

bool FrameQueue::done() const {
    const std::scoped_lock lock(mutex_);
    return done_;
}

Result<void> FrameQueue::result() const {
    const std::scoped_lock lock(mutex_);
    if (!done_) return mj::unexpected(Error{"still encoding"});
    if (!error_.empty()) return mj::unexpected(Error{error_});
    return {};
}

Result<void> FrameQueue::wait() {
    {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [&] { return done_; });
    }
    return result();
}

std::string FrameQueue::description() const {
    const std::scoped_lock lock(mutex_);
    return description_;
}

int FrameQueue::queued() const {
    const std::scoped_lock lock(mutex_);
    return static_cast<int>(items_.size());
}

double FrameQueue::encode_seconds() const {
    const std::scoped_lock lock(mutex_);
    return encode_seconds_;
}

} // namespace mj
