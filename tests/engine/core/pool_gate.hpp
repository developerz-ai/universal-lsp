// Gates for the pool tests: ordering is proven with promises the test opens,
// never with sleeps — a worker is parked on a gate while the test queues work
// behind it.
#ifndef ULSP_TESTS_ENGINE_CORE_POOL_GATE_HPP
#define ULSP_TESTS_ENGINE_CORE_POOL_GATE_HPP

#include <condition_variable>
#include <future>
#include <mutex>
#include <stop_token>

namespace ulsp::test {

/// Parks one worker until `open()`; `started()` blocks until it is parked.
class Gate {
public:
    auto task() {
        return [this](const std::stop_token&) {
            started_.set_value();
            open_future_.wait();
        };
    }

    void started() { started_future_.wait(); }

    void open() { open_.set_value(); }

private:
    std::promise<void> started_;
    std::shared_future<void> started_future_ = started_.get_future().share();
    std::promise<void> open_;
    std::shared_future<void> open_future_ = open_.get_future().share();
};

/// Blocks until its stop token fires — a task that only ends by cancellation.
inline void wait_for_stop(const std::stop_token& stop) {
    std::mutex mutex;
    std::condition_variable_any never;
    std::unique_lock lock(mutex);
    never.wait(lock, stop, [] { return false; });
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CORE_POOL_GATE_HPP
