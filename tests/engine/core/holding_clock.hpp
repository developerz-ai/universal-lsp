// A clock that stops one reader. A workspace's host reads the engine's clock as it is made,
// where it also asks the disk: held there, it is a workspace on a disk that does not answer.
#ifndef ULSP_TESTS_ENGINE_CORE_HOLDING_CLOCK_HPP
#define ULSP_TESTS_ENGINE_CORE_HOLDING_CLOCK_HPP

#include "engine/core/clock.hpp"
#include "gate.hpp"

#include <atomic>
#include <chrono>

namespace ulsp::test {

class HoldingClock final : public core::Clock {
public:
    std::chrono::steady_clock::time_point now() const noexcept override {
        if (armed_.exchange(false)) {
            gate_.enter();
        }
        return clock_.now();
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override {
        return clock_.wall_now();
    }

    void advance(std::chrono::milliseconds by) { clock_.advance(by); }

    /// The next `now()` returns once `release()` was called.
    void hold_next() { armed_ = true; }

    /// Whether a reader has come to be held within `limit`.
    bool holds(std::chrono::milliseconds limit) const { return gate_.holds(1, limit); }

    void release() { gate_.open(); }

private:
    core::FakeClock clock_;
    mutable std::atomic<bool> armed_{false};
    mutable Gate gate_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CORE_HOLDING_CLOCK_HPP
