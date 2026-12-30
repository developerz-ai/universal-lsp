// What a container or a systemd unit leaves this process of the machine: its cgroup's limits
// (Linux, cgroup v2; no limit elsewhere). The functions that take `cgroup_root` and
// `proc_self_cgroup`, the contents of /proc/self/cgroup, read any tree; the others this process's.
#ifndef ULSP_ENGINE_CORE_CGROUP_HPP
#define ULSP_ENGINE_CORE_CGROUP_HPP

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>

namespace ulsp::core {

/// Parses cgroup v2 `cpu.max` ("<quota> <period>" or "max <period>") into
/// whole CPUs, rounded up; nullopt when unlimited. Garbage is a `ConfigError`.
std::optional<unsigned> parse_cgroup_cpu_max(std::string_view contents);

/// The effective CPU limit: the tightest `cpu.max` from this process's cgroup up to
/// `cgroup_root`, as a child's `max` inherits its parent's quota. Nullopt without a v2 (`0::`)
/// line or without any finite quota on the way up.
std::optional<unsigned> cgroup_cpu_limit(const std::filesystem::path& cgroup_root,
                                         std::string_view proc_self_cgroup);
std::optional<unsigned> cgroup_cpu_limit();

/// The effective memory limit in bytes: the tightest `memory.max`, where the kernel kills, or
/// `memory.high`, where it holds the process back, on the same way.
std::optional<std::uint64_t> cgroup_memory_limit(const std::filesystem::path& cgroup_root,
                                                 std::string_view proc_self_cgroup);
std::optional<std::uint64_t> cgroup_memory_limit();

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_CGROUP_HPP
