#ifndef ULSP_ENGINE_SRC_CACHE_POSIX_BIRTH_TIME_HPP
#define ULSP_ENGINE_SRC_CACHE_POSIX_BIRTH_TIME_HPP

#include <cstdint>
#include <limits>

namespace ulsp::cache::detail {

// Zero is RootIdentity's sentinel for an unknown birth time.
inline std::int64_t posix_birth_ns(std::int64_t seconds, std::int64_t nanoseconds) noexcept {
    constexpr std::int64_t ns_per_second = 1'000'000'000;
    constexpr auto min_ns = std::numeric_limits<std::int64_t>::min();
    constexpr auto max_ns = std::numeric_limits<std::int64_t>::max();
    // Division truncates toward zero; normalize the lower bound to a positive fraction.
    constexpr auto min_seconds = min_ns / ns_per_second - 1;
    constexpr auto min_fraction = ns_per_second + min_ns % ns_per_second;
    constexpr auto max_seconds = max_ns / ns_per_second;
    constexpr auto max_fraction = max_ns % ns_per_second;

    if (nanoseconds < 0 || nanoseconds >= ns_per_second || seconds < min_seconds ||
        seconds > max_seconds || (seconds == max_seconds && nanoseconds > max_fraction)) {
        return 0;
    }
    if (seconds == min_seconds) {
        // Scaling this second alone would underflow even for a representable pair.
        return nanoseconds < min_fraction ? 0 : min_ns + (nanoseconds - min_fraction);
    }
    return seconds * ns_per_second + nanoseconds;
}

} // namespace ulsp::cache::detail

#endif // ULSP_ENGINE_SRC_CACHE_POSIX_BIRTH_TIME_HPP
