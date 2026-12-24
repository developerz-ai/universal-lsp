// Time that passes when a test says so, for the limit on what one file may take
// (parse/time_limit.hpp). A busy machine has no part in it.
#ifndef ULSP_TESTS_ANALYSIS_HELD_CLOCK_HPP
#define ULSP_TESTS_ANALYSIS_HELD_CLOCK_HPP

#include "analysis/parse/time_limit.hpp"

#include <chrono>

namespace ulsp::analysis::test {

/// What the limits made on this thread go by while it is alive. One a thread.
class HeldClock {
public:
    /// `a_look`: what passes whenever somebody looks at it. With one, a limit is a number of looks,
    /// and work that never looks takes no time.
    explicit HeldClock(std::chrono::nanoseconds a_look = {}) {
        time_ = {};
        a_look_ = a_look;
    }

    void pass(std::chrono::nanoseconds time) { time_ += time; }

private:
    static std::chrono::nanoseconds now() noexcept { return time_ += a_look_; }

    inline static thread_local std::chrono::nanoseconds time_{0};
    inline static thread_local std::chrono::nanoseconds a_look_{0};
    parse::TimeLimit::ByClock by_{now};
};

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_HELD_CLOCK_HPP
