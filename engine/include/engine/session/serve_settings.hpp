// What serving takes from the environment (core/environment.hpp lists the names), read
// and checked in one place: `ulsp serve` and `ulsp daemon run` start with it, and
// `ulsp doctor` says what they would refuse.
#ifndef ULSP_ENGINE_SESSION_SERVE_SETTINGS_HPP
#define ULSP_ENGINE_SESSION_SERVE_SETTINGS_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace ulsp::session {

/// How long a daemon at rest (no session, every workspace evicted) waits
/// before it exits.
inline constexpr std::chrono::milliseconds default_idle_exit = std::chrono::minutes{30};

struct ServeSettings {
    std::uint64_t memory_budget = 0;
    std::chrono::milliseconds grace{0};
    std::chrono::milliseconds idle{0};
    /// 0: never.
    std::chrono::milliseconds idle_exit{0};
    /// 0: no sweep.
    std::chrono::seconds cache_ttl{0};
    std::size_t threads = 0;
};

/// `get`: a variable's value, or null when unset. A malformed value is a ConfigError
/// naming the variable and the fix.
ServeSettings serve_settings(const std::function<const char*(const char* name)>& get);

/// From this process's environment. A variable by its 0.x name is a ConfigError too.
ServeSettings serve_settings_from_environment();

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_SERVE_SETTINGS_HPP
