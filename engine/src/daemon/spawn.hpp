// Private to the daemon: starting it (spawn.cpp is the product's only spawn site).
#ifndef ULSP_ENGINE_SRC_DAEMON_SPAWN_HPP
#define ULSP_ENGINE_SRC_DAEMON_SPAWN_HPP

#include <cstdint>
#include <filesystem>

namespace ulsp::daemon {

std::int64_t process_id() noexcept;

/// This process's own executable.
std::filesystem::path self_executable();

/// Starts `<executable> daemon run` detached, with dedicated null streams,
/// and returns once it is detached.
void spawn_daemon(const std::filesystem::path& executable);

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_SRC_DAEMON_SPAWN_HPP
