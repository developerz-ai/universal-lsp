// Where a test holds work of the engine's until it lets it go: what must not wait for that work
// is then asked while it cannot move, and no clock is read.
#ifndef ULSP_TESTS_ENGINE_CORE_GATE_HPP
#define ULSP_TESTS_ENGINE_CORE_GATE_HPP

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <utility>

namespace ulsp::test {

class Gate {
public:
    /// From the work: counted, then held until `open()`.
    void enter() {
        std::unique_lock lock(mutex_);
        ++held_;
        changed_.notify_all();
        changed_.wait(lock, [this] { return open_; });
    }

    void open() {
        {
            const std::scoped_lock lock(mutex_);
            open_ = true;
        }
        changed_.notify_all();
    }

    /// Whether `jobs` have come to be held within `limit`.
    bool holds(std::size_t jobs, std::chrono::milliseconds limit) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, limit, [&] { return held_ >= jobs; });
    }

    /// How many have entered. Closed, all of them are held.
    std::size_t held() {
        const std::scoped_lock lock(mutex_);
        return held_;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::size_t held_ = 0;
    bool open_ = false;
};

/// Opens the gate on the way out, whatever failed: what is held is joined after. Shared with the
/// work, which may outlive the test body.
class Opener {
public:
    explicit Opener(std::shared_ptr<Gate> gate) : gate_(std::move(gate)) {}

    ~Opener() { gate_->open(); }

    Opener(const Opener&) = delete;
    Opener& operator=(const Opener&) = delete;
    Opener(Opener&&) = delete;
    Opener& operator=(Opener&&) = delete;

private:
    std::shared_ptr<Gate> gate_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CORE_GATE_HPP
