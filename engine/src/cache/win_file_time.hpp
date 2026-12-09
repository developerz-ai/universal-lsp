#ifndef ULSP_ENGINE_SRC_CACHE_WIN_FILE_TIME_HPP
#define ULSP_ENGINE_SRC_CACHE_WIN_FILE_TIME_HPP

#if defined(_WIN32)
#include "engine/cache/usage.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <ratio>

namespace ulsp::cache::detail {

// FILETIME is counted in 100 ns ticks since 1601-01-01 UTC.
using FileTicks = std::chrono::duration<std::int64_t, std::ratio<1, 10'000'000>>;
inline constexpr FileTicks windows_epoch_offset{116'444'736'000'000'000};

inline std::uint64_t join_words(DWORD high, DWORD low) noexcept {
    return (static_cast<std::uint64_t>(high) << 32U) | low;
}

template <class Duration>
Duration since_unix_epoch(const FILETIME& time) noexcept {
    const auto raw = std::min(join_words(time.dwHighDateTime, time.dwLowDateTime),
                              static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()));
    const auto since_unix = FileTicks{static_cast<std::int64_t>(raw)} - windows_epoch_offset;
    return std::chrono::duration_cast<Duration>(
        std::clamp(since_unix, std::chrono::duration_cast<FileTicks>(Duration::min()),
                   std::chrono::duration_cast<FileTicks>(Duration::max())));
}

inline FILETIME windows_time(WallTime time) noexcept {
    const auto ticks = std::chrono::duration_cast<FileTicks>(time.time_since_epoch());
    const auto raw = static_cast<std::uint64_t>((ticks + windows_epoch_offset).count());
    return {static_cast<DWORD>(raw), static_cast<DWORD>(raw >> 32U)};
}

} // namespace ulsp::cache::detail

#endif // _WIN32
#endif // ULSP_ENGINE_SRC_CACHE_WIN_FILE_TIME_HPP
