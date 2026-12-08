// The injected clock. Anything that reads time takes a `const Clock&`, so a
// test drives time with `FakeClock::advance` instead of sleeping
// (docs/standards/testing.md: a test that needs sleep is missing a seam).
#ifndef ULSP_ENGINE_CORE_CLOCK_HPP
#define ULSP_ENGINE_CORE_CLOCK_HPP

#include <atomic>
#include <chrono>

namespace ulsp::core {

class Clock {
public:
    Clock() = default;
    virtual ~Clock() = default;
    Clock(const Clock&) = delete;
    Clock& operator=(const Clock&) = delete;
    Clock(Clock&&) = delete;
    Clock& operator=(Clock&&) = delete;

    /// Monotonic time: deadlines, debounce windows, durations.
    virtual std::chrono::steady_clock::time_point now() const noexcept = 0;
    /// Wall time: log timestamps and file times (the cache's last-use stamp)
    /// only — it jumps, so never measure a duration with it.
    virtual std::chrono::system_clock::time_point wall_now() const noexcept = 0;
};

class SystemClock final : public Clock {
public:
    std::chrono::steady_clock::time_point now() const noexcept override {
        return std::chrono::steady_clock::now();
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override {
        return std::chrono::system_clock::now();
    }
};

/// Starts at the epoch of both clocks; moves only when told to. Thread-safe.
class FakeClock final : public Clock {
public:
    std::chrono::steady_clock::time_point now() const noexcept override {
        return std::chrono::steady_clock::time_point{
            std::chrono::duration_cast<std::chrono::steady_clock::duration>(elapsed())};
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override {
        return std::chrono::system_clock::time_point{
            std::chrono::duration_cast<std::chrono::system_clock::duration>(elapsed())};
    }

    void advance(std::chrono::nanoseconds by) noexcept {
        elapsed_ns_.fetch_add(by.count(), std::memory_order_relaxed);
    }

private:
    std::chrono::nanoseconds elapsed() const noexcept {
        return std::chrono::nanoseconds{elapsed_ns_.load(std::memory_order_relaxed)};
    }

    std::atomic<std::chrono::nanoseconds::rep> elapsed_ns_{0};
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_CLOCK_HPP
