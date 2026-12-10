#include "app/reference_job.hpp"

#include "core/compat.hpp"

#include <chrono>
#include <string>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace mj {
namespace {

double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

#ifdef __EMSCRIPTEN__
// The page's end of the MPFR worker (web/reference_worker.js is the other). Module.mjReference
// holds the worker, created on first use, and its jobs by number until their result is taken.
// A job is cancelled by terminating the worker; the next job starts a new one. If the worker
// fails to load, every job fails from then on. `log` keeps the timings of finished jobs, for
// measurements from the browser console.
// clang-format off
EM_JS(void, js_reference_init, (), {
    if (Module.mjReference) return;
    const r = Module.mjReference = {worker: null, failed: false, jobs: new Map(), log: []};
    const fail = (message) => {
        console.warn('mj: the MPFR reference worker failed (' + message + '); deep zoom stops at 1e-23');
        r.failed = true;
        if (r.worker) r.worker.terminate();
        r.worker = null;
        for (const job of r.jobs.values()) if (!job.result) job.result = {error: message};
    };
    r.ensure = () => {
        if (r.worker || r.failed) return r.worker;
        try {
            r.worker = new Worker('mj_reference.js');
        } catch (e) {
            fail(String(e));
            return null;
        }
        r.worker.onmessage = (event) => {
            const job = r.jobs.get(event.data.id);
            if (!job) return;
            job.result = event.data;
            r.log.push({bits: event.data.bits, points: event.data.orbit ? event.data.orbit.length / 2 : 0,
                        seconds: event.data.seconds, latency: (performance.now() - job.posted) / 1000});
        };
        r.worker.onerror = (event) => {
            event.preventDefault();
            fail(event.message || 'could not load mj_reference.js');
        };
        return r.worker;
    };
});

EM_JS(void, js_reference_warm, (), {
    Module.mjReference.ensure();
});

EM_JS(void, js_reference_start, (int id, const char* point, double scale, int max_iterations,
                                 double bailout), {
    const r = Module.mjReference;
    const job = {posted: performance.now(), result: null};
    r.jobs.set(id, job);
    const worker = r.ensure();
    if (worker) {
        worker.postMessage({id, point: UTF8ToString(point), scale, maxIterations: max_iterations,
                            bailout});
    } else {
        job.result = {error: 'no worker'};
    }
});

EM_JS(void, js_reference_cancel, (int id), {
    const r = Module.mjReference;
    const job = r.jobs.get(id);
    r.jobs.delete(id);
    if (job && !job.result && r.worker) { // it is running: stop it
        r.worker.terminate();
        r.worker = null;
    }
});

// The finished job's number of orbit points; -1 while it runs, -2 if it failed.
EM_JS(int, js_reference_poll, (int id), {
    const job = Module.mjReference.jobs.get(id);
    if (!job || !job.result) return job ? -1 : -2;
    return job.result.orbit ? job.result.orbit.length / 2 : -2;
});

// Copies the finished job's orbit to `orbit` and [primary_length, critical_offset,
// critical_length, bits, seconds] to `info`, and forgets the job.
EM_JS(void, js_reference_copy, (int id, double* orbit, double* info), {
    const r = Module.mjReference;
    const result = r.jobs.get(id).result;
    r.jobs.delete(id);
    HEAPF64.set(result.orbit, orbit >> 3);
    HEAPF64.set([result.primaryLength, result.criticalOffset, result.criticalLength, result.bits,
                 result.seconds], info >> 3);
});
// clang-format on

int next_worker_job = 1;

// Moves a worker job along: done once its orbit has arrived. If the worker failed, the build
// carries on without MPFR and computes the reference here, in double-double.
void poll_worker(const ViewState& target, int id, std::shared_ptr<const ReferenceOrbit>& result,
                 std::atomic<bool>& done) {
    const int length = js_reference_poll(id);
    if (length == -1) return;
    if (length < 0) {
        mpfr_unavailable();
        result = std::make_shared<ReferenceOrbit>(compute_reference(target));
    } else {
        auto orbit = std::make_shared<ReferenceOrbit>();
        orbit->point = target.frame.origin;
        orbit->max_iterations = target.max_iterations;
        orbit->bailout = target.bailout;
        orbit->orbit.resize(2 * static_cast<size_t>(length));
        double info[5];
        js_reference_copy(id, orbit->orbit.data(), info);
        orbit->primary_length = static_cast<int>(info[0]);
        orbit->critical_offset = static_cast<int>(info[1]);
        orbit->critical_length = static_cast<int>(info[2]);
        orbit->bits = static_cast<int>(info[3]);
        orbit->seconds = info[4];
        orbit->arithmetic = mj::format("MPFR {} bits, in a worker", orbit->bits);
        result = std::move(orbit);
    }
    done.store(true, std::memory_order_release);
}
#endif

} // namespace

ReferenceJob::~ReferenceJob() {
    if (current_) cancel_current();
    for (auto& job : cancelled_) job->cancel = true;
}

void ReferenceJob::request(const ViewState& state) {
    reap();
    if (current_) {
        if (planned_fit(current_->target, state) != ReferenceFit::none) return;
        cancel_current();
    }
    current_ = std::make_unique<Job>();
    Job* job = current_.get();
    job->target = state;
    job->started = now();
    auto compute = [job] {
        auto orbit = std::make_shared<ReferenceOrbit>(compute_reference(job->target, &job->cancel));
        job->result = std::move(orbit);
        job->done.store(true, std::memory_order_release);
    };
#ifdef __EMSCRIPTEN__
    if (uses_mpfr(state.frame.scale)) {
        js_reference_init();
        job->worker_job = next_worker_job++;
        const Point4& p = state.frame.origin;
        const std::string point = mj::format("{} {} {} {}", p[0].to_string(), p[1].to_string(),
                                              p[2].to_string(), p[3].to_string());
        js_reference_start(job->worker_job, point.c_str(), state.frame.scale, state.max_iterations,
                           state.bailout);
    } else {
        compute(); // milliseconds in double-double
    }
#else
    job->thread = std::thread(compute);
#endif
}

void ReferenceJob::anticipate(const ViewState& state) {
#ifdef __EMSCRIPTEN__
    constexpr double k_lookahead = 1.0 / 65536.0;
    if (use_perturbation(state) && uses_mpfr(state.frame.scale * k_lookahead)) {
        js_reference_init();
        js_reference_warm();
    }
#else
    (void)state;
#endif
}

std::shared_ptr<const ReferenceOrbit> ReferenceJob::take() {
    reap();
#ifdef __EMSCRIPTEN__
    if (current_ && current_->worker_job && !current_->done.load(std::memory_order_acquire))
        poll_worker(current_->target, current_->worker_job, current_->result, current_->done);
#endif
    if (!current_ || !current_->done.load(std::memory_order_acquire)) return nullptr;
    if (current_->thread.joinable()) current_->thread.join();
    auto result = std::move(current_->result);
    current_.reset();
    return result->cancelled ? nullptr : result;
}

double ReferenceJob::running_seconds() const {
    return current_ ? now() - current_->started : 0.0;
}

void ReferenceJob::cancel_current() {
#ifdef __EMSCRIPTEN__
    // Nothing winds down on the web: a job computed here is finished, and a worker job stops
    // with its worker.
    if (current_->worker_job) js_reference_cancel(current_->worker_job);
    current_.reset();
#else
    current_->cancel = true;
    cancelled_.push_back(std::move(current_));
#endif
}

void ReferenceJob::reap() {
    std::erase_if(cancelled_,
                  [](const auto& job) { return job->done.load(std::memory_order_acquire); });
}

} // namespace mj
