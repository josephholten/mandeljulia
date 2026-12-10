#pragma once

// Computations that pause and resume, as C++20 coroutines: how the viewer exports a mesh
// without stopping its frame loop, while mjmesh runs the same code straight through.
//
// A stage is a coroutine returning Task<T> that takes a Budget& and writes `co_await budget;`
// where it may pause: it goes on at once while the time slice lasts, else it suspends until
// the driver resumes the computation, on the next frame. Stages await each other
// (`T x = co_await stage(..., budget);`, which starts the inner one and goes on when it
// ends); the budget remembers the innermost suspended stage, which is where the next resume
// continues. The driver:
//
//   Budget budget;                         // unlimited: never pauses
//   Task<R> task = stage(..., budget);     // nothing runs yet
//   budget.start_slice(8ms);               // each frame:
//   if (task.resume(budget)) use(task.result());
//
// run(task, budget) resumes until the end. Destroying a task, paused or not, destroys the
// stages it is awaiting with it: that cancels the computation and frees what it holds.
// Coroutine parameters are copied into the coroutine, except references, which must outlive
// the task.
//
// An exception escaping a stage (natively: bad_alloc) passes to the awaiting stage and from
// the outermost one to result(). Own and small on purpose: std::generator is missing in
// Apple's libc++ and GCC 11.

#include <algorithm>
#include <chrono>
#include <coroutine>
#include <exception>
#include <optional>
#include <string_view>
#include <utility>

namespace mj {

class Budget {
public:
    using Clock = std::chrono::steady_clock;

    // Pause once `slice` has passed from now.
    void start_slice(Clock::duration slice) { deadline_ = Clock::now() + slice; }
    void never_pause() { deadline_ = Clock::time_point::max(); }  // the default
    void always_pause() { deadline_ = Clock::time_point::min(); } // at every co_await (tests)
    bool unlimited() const { return deadline_ == Clock::time_point::max(); }
    bool expired() const {
        return deadline_ == Clock::time_point::min() || (!unlimited() && Clock::now() >= deadline_);
    }

    // co_await budget: pause if the slice is used up.
    auto operator co_await() noexcept { return Pause{*this, false}; }
    // co_await budget.next_frame(): pause in any case, to wait for something outside (a
    // shader compile); continues at once when unlimited, so the caller must wait itself.
    auto next_frame() noexcept { return Pause{*this, true}; }

    // Progress for the overlay: `name` covers [begin, end] of the current range, which is
    // [0, 1] unless set_range() maps the stages of an inner computation into part of it.
    void set_range(double begin, double end) { range_ = {begin, end}; }
    void stage(std::string_view name, double begin, double end) {
        stage_ = name;
        begin_ = range_.first + begin * (range_.second - range_.first);
        end_ = range_.first + end * (range_.second - range_.first);
        fraction_ = begin_;
    }
    void progress(double within_stage) {
        fraction_ = begin_ + std::clamp(within_stage, 0.0, 1.0) * (end_ - begin_);
    }
    std::string_view stage_name() const { return stage_; }
    double fraction() const { return fraction_; }

    // The stage to continue, for Task::resume.
    std::coroutine_handle<> take_paused() { return std::exchange(paused_, {}); }

private:
    struct Pause {
        Budget& budget;
        bool always;
        bool await_ready() const noexcept {
            return always ? budget.unlimited() : !budget.expired();
        }
        void await_suspend(std::coroutine_handle<> stage) const noexcept { budget.paused_ = stage; }
        void await_resume() const noexcept {}
    };

    Clock::time_point deadline_ = Clock::time_point::max();
    std::coroutine_handle<> paused_;
    std::pair<double, double> range_{0.0, 1.0};
    std::string_view stage_;
    double begin_ = 0.0, end_ = 0.0, fraction_ = 0.0;
};

template <class T> class [[nodiscard]] Task {
public:
    struct promise_type {
        std::optional<T> value;
        std::exception_ptr error;
        std::coroutine_handle<> continuation; // the awaiting stage; none for the outermost

        Task get_return_object() { return Task(Handle::from_promise(*this)); }
        std::suspend_always initial_suspend() noexcept { return {}; }
        auto final_suspend() noexcept {
            struct Final {
                bool await_ready() noexcept { return false; }
                std::coroutine_handle<> await_suspend(Handle self) noexcept {
                    const std::coroutine_handle<> next = self.promise().continuation;
                    return next ? next : std::noop_coroutine();
                }
                void await_resume() noexcept {}
            };
            return Final{};
        }
        void return_value(T result) { value.emplace(std::move(result)); }
        void unhandled_exception() noexcept { error = std::current_exception(); }
        T& get() {
            if (error) std::rethrow_exception(error);
            return *value;
        }
    };
    using Handle = std::coroutine_handle<promise_type>;

    Task(Task&& other) noexcept : handle_(std::exchange(other.handle_, {})) {}
    Task& operator=(Task other) noexcept {
        std::swap(handle_, other.handle_);
        return *this;
    }
    ~Task() {
        if (handle_) handle_.destroy();
    }

    // Awaited by another stage: runs to its end, pausing whenever it pauses.
    bool await_ready() const noexcept { return false; }
    std::coroutine_handle<> await_suspend(std::coroutine_handle<> awaiting) noexcept {
        handle_.promise().continuation = awaiting;
        return handle_;
    }
    T await_resume() { return std::move(handle_.promise().get()); }

    // The outermost task: runs until it pauses or ends. Returns whether it has ended.
    bool resume(Budget& budget) {
        const std::coroutine_handle<> paused = budget.take_paused();
        if (paused)
            paused.resume();
        else if (!handle_.done())
            handle_.resume();
        return handle_.done();
    }
    T& result() { return handle_.promise().get(); } // once it has ended

private:
    explicit Task(Handle handle) : handle_(handle) {}
    Handle handle_;
};

// Resumes `task` until it ends (once if the budget is unlimited) and returns the result.
template <class T> T run(Task<T> task, Budget& budget) {
    while (!task.resume(budget)) {
    }
    return std::move(task.result());
}

} // namespace mj
