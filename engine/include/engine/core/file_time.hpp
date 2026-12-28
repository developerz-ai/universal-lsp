// The time of a file as one number, in one place: every stat that is compared, saved or shown.
#ifndef ULSP_ENGINE_CORE_FILE_TIME_HPP
#define ULSP_ENGINE_CORE_FILE_TIME_HPP

#include <algorithm>
#include <cstdint>
#include <limits>

namespace ulsp::core {

/// Nanoseconds since 1970 of a `timespec`, or of the `statx_timestamp` that has the same two
/// fields. `touch -d 3000-01-01`: an int64 ends in 2262, and a later time is its last second.
template <class Time>
constexpr std::int64_t file_time_ns(const Time& time) {
    constexpr std::int64_t last = (std::numeric_limits<std::int64_t>::max() / 1'000'000'000) - 1;
    return (std::clamp<std::int64_t>(time.tv_sec, -last, last) * 1'000'000'000) + time.tv_nsec;
}

} // namespace ulsp::core

#endif
