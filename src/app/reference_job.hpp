#pragma once

// Reference orbits for the viewer, computed on a background thread so that navigation never
// waits for MPFR: the renderer keeps drawing with the previous reference while it is usable.
//
// The web build has no threads: orbits in double and double-double (milliseconds) are computed
// right away, and MPFR orbits by a separate module in a Web Worker (app/reference_worker.cpp),
// fetched only once the zoom gets close to needing it.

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
    // Web: starts loading the MPFR worker once `state` is within 2^16 of zoom of needing it,
    // so that the first MPFR reference does not wait for the download. Does nothing natively.
    void anticipate(const ViewState& state);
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
        // Web: the worker's job number, 0 if computed here.
        int worker_job = 0;
    };
    void reap();
    void cancel_current();

    std::unique_ptr<Job> current_;
    std::vector<std::unique_ptr<Job>> cancelled_; // still winding down
};

} // namespace mj
