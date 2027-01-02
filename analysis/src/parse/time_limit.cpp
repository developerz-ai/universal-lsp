#include "analysis/parse/time_limit.hpp"

#include "engine/core/error.hpp"
#include "engine/core/thread_time.hpp"

#include <utility>

namespace ulsp::analysis::parse {
namespace {

thread_local const TimeLimit* t_limit = nullptr;
thread_local TimeLimit::ByClock::Clock t_clock = nullptr; // a test's

std::chrono::nanoseconds spent() noexcept {
    return t_clock != nullptr ? t_clock() : core::thread_cpu_time();
}

/// When there is something to look up again, `left` before a limit is reached. At once for a test's
/// clock, which moves as the test likes.
std::chrono::steady_clock::time_point next_look(std::chrono::steady_clock::time_point now,
                                                std::chrono::nanoseconds left) noexcept {
    return t_clock != nullptr ? now : now + left;
}

} // namespace

TimeLimit::TimeLimit(std::chrono::milliseconds cpu)
    : next_look_(next_look(std::chrono::steady_clock::now(), cpu)), deadline_(spent() + cpu) {
    if (t_limit != nullptr) {
        throw core::InvariantError("parse::TimeLimit", "a second limit on one thread",
                                   "hold one per file, around all of its work");
    }
    t_limit = this;
}

TimeLimit::~TimeLimit() {
    t_limit = nullptr;
}

TimeLimit::Pause::Pause() : limit_(std::exchange(t_limit, nullptr)) {
    if (limit_ != nullptr) {
        from_ = spent();
    }
}

TimeLimit::Pause::~Pause() {
    if (limit_ != nullptr) {
        limit_->deadline_ += spent() - from_;
        t_limit = limit_;
    }
}

TimeLimit::ByClock::ByClock(Clock clock) noexcept {
    t_clock = clock;
}

TimeLimit::ByClock::~ByClock() {
    t_clock = nullptr;
}

bool TimeLimit::over() const noexcept {
    // The wall clock is read without a system call, and processor time is never
    // ahead of it: until it says so, there is nothing to look up.
    const auto now = std::chrono::steady_clock::now();
    if (!over_ && now >= next_look_) {
        const auto left = deadline_ - spent();
        over_ = left <= std::chrono::nanoseconds{0};
        next_look_ = next_look(now, left);
    }
    return over_;
}

bool TimeLimit::held() noexcept {
    return t_limit != nullptr;
}

bool TimeLimit::reached() noexcept {
    return t_limit != nullptr && t_limit->over();
}

void TimeLimit::check() {
    if (reached()) {
        throw core::Cancelled("parse::TimeLimit", "the file's processor time is spent",
                              "none: the file is recorded as one that failed");
    }
}

} // namespace ulsp::analysis::parse
