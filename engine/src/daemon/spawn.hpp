// Private to the daemon: starting it (spawn.cpp is the product's only spawn site).
#ifndef ULSP_ENGINE_SRC_DAEMON_SPAWN_HPP
#define ULSP_ENGINE_SRC_DAEMON_SPAWN_HPP

#include <filesystem>

namespace ulsp::daemon {

/// This process's own executable.
std::filesystem::path self_executable();

/// Starts `<executable> daemon run` detached (new session, stdio on
/// /dev/null, no inherited descriptors) and returns once it is detached.
void spawn_daemon(const std::filesystem::path& executable);

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_SRC_DAEMON_SPAWN_HPP
