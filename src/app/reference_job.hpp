#pragma once

// Reference orbits for the viewer, computed on a background thread so that navigation never
// waits for MPFR: the renderer keeps drawing with the previous reference while it is usable.

#include "core/perturbation.hpp"

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

namespace mj {

class ReferenceJob {
public:
    ReferenceJob() = default;
    ReferenceJob(const ReferenceJob&) = delete;
    ReferenceJob& operator=(const ReferenceJob&) = delete;
    ~ReferenceJob();

    // Makes sure a reference that fits `state` exactly is on its way: starts one unless the
    // running job's will fit at least usably (then the next request after it finished starts
    // the next one). A running job that would not fit at all is cancelled.
    void request(const ViewState& state);
    // The finished reference, once; null while none is new.
    std::shared_ptr<const ReferenceOrbit> take();
    bool running() const { return current_ != nullptr; }
    double running_seconds() const; // how long the running job has been computing

private:
    struct Job {
        ~Job() {
            if (thread.joinable()) thread.join();
        }
        ViewState target;
        double started = 0.0;
        std::atomic<bool> cancel{false};
        std::atomic<bool> done{false};
        std::shared_ptr<const ReferenceOrbit> result; // set before done
        std::thread thread; // not std::jthread: Apple's libc++ lacks it
    };
    void reap();

    std::unique_ptr<Job> current_;
    std::vector<std::unique_ptr<Job>> cancelled_; // still winding down
};

} // namespace mj
