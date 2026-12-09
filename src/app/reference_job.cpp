#include "app/reference_job.hpp"

#include <chrono>

namespace mj {
namespace {

double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

ReferenceJob::~ReferenceJob() {
    if (current_) current_->cancel = true;
    for (auto& job : cancelled_) job->cancel = true;
}

void ReferenceJob::request(const ViewState& state) {
    reap();
    if (current_) {
        if (planned_fit(current_->target, state) != ReferenceFit::none) return;
        current_->cancel = true;
        cancelled_.push_back(std::move(current_));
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
    compute(); // no threads on the web; without MPFR an orbit takes milliseconds
#else
    job->thread = std::jthread(compute);
#endif
}

std::shared_ptr<const ReferenceOrbit> ReferenceJob::take() {
    reap();
    if (!current_ || !current_->done.load(std::memory_order_acquire)) return nullptr;
    if (current_->thread.joinable()) current_->thread.join();
    auto result = std::move(current_->result);
    current_.reset();
    return result->cancelled ? nullptr : result;
}

double ReferenceJob::running_seconds() const {
    return current_ ? now() - current_->started : 0.0;
}

void ReferenceJob::reap() {
    std::erase_if(cancelled_,
                  [](const auto& job) { return job->done.load(std::memory_order_acquire); });
}

} // namespace mj
