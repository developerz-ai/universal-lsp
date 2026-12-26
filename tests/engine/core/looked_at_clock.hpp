// A clock on which every look takes a millisecond: a deadline is so many looks at it, whatever
// the machine does.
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
            std::chrono::milliseconds{looks_.fetch_add(1)}};
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override { return {}; }

private:
    mutable std::atomic<std::int64_t> looks_{0};
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CORE_LOOKED_AT_CLOCK_HPP
