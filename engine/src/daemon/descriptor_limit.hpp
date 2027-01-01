// How many files the daemon may have open.
#ifndef ULSP_ENGINE_SRC_DAEMON_DESCRIPTOR_LIMIT_HPP
#define ULSP_ENGINE_SRC_DAEMON_DESCRIPTOR_LIMIT_HPP

namespace ulsp::daemon {

/// Raises this process's limit on open files to what the system allows it. A shell gives 1024 and
/// macOS 256; each session takes one, each workspace three. Best effort. Windows has no such limit.
void raise_descriptor_limit() noexcept;

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_SRC_DAEMON_DESCRIPTOR_LIMIT_HPP
