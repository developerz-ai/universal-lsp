// A clock on which every look takes a millisecond, or `step` of them: a deadline is so many looks
// at it, whatever the machine does.
#ifndef ULSP_TESTS_ENGINE_CORE_LOOKED_AT_CLOCK_HPP
#define ULSP_TESTS_ENGINE_CORE_LOOKED_AT_CLOCK_HPP

#include "engine/core/clock.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>

namespace ulsp::test {

class LookedAtClock final : public core::Clock {
public:
    std::chrono::steady_clock::time_point now() const noexcept override {
        return std::chrono::steady_clock::time_point{
            std::chrono::milliseconds{past_.fetch_add(step)}};
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override { return {}; }

    std::atomic<std::int64_t> step{1};

private:
    mutable std::atomic<std::int64_t> past_{0};
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CORE_LOOKED_AT_CLOCK_HPP
