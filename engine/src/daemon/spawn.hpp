// Private to the daemon: starting this same program again, detached (the only processes a
// serving ulsp starts).
#ifndef ULSP_ENGINE_SRC_DAEMON_SPAWN_HPP
#define ULSP_ENGINE_SRC_DAEMON_SPAWN_HPP

#include <array>
#include <cstdint>
#include <filesystem>

namespace ulsp::daemon {

std::int64_t process_id() noexcept;

/// This process's own executable.
std::filesystem::path self_executable();

/// What a serving ulsp starts another one for: its command line, in words that no shell
/// and no Windows program reads as anything else. There is no third.
using Errand = std::array<const char*, 3>;
/// The shared daemon (ADR 0013).
inline constexpr Errand run_daemon_errand{"daemon", "run", nullptr};
/// The update a session is due (ADR 0033), which this process must not make itself.
inline constexpr Errand run_update_errand{"update", "--auto=run", nullptr};

/// Starts `<executable> <errand>` detached, with dedicated null streams,
/// and returns once it is detached.
void spawn_detached(const std::filesystem::path& executable, const Errand& errand);

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_SRC_DAEMON_SPAWN_HPP
