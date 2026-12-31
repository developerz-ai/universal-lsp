// What a container or a systemd unit leaves this process of the machine: its cgroup's limits
// (Linux, cgroup v1 and v2; none elsewhere).
//
// /proc/self/cgroup says which group this process is in, /proc/self/mountinfo which part of the
// tree of groups is mounted where: a container may see all of it, its own group as the root, or a
// group in between, and one mount may hide another. The functions read both below `system`: "/", or
// a test's directory.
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

/// The effective CPU limit: the tightest quota (`cpu.max`; v1: `cpu.cfs_quota_us`) from this
/// process's cgroup up to the root of what is mounted, as a child's `max` inherits its parent's.
/// Nullopt without any finite one.
std::optional<unsigned> cgroup_cpu_limit(const std::filesystem::path& system = "/");

/// The effective memory limit in bytes: the tightest `memory.max` (v1: `memory.limit_in_bytes`),
/// where the kernel kills, or `memory.high`, where it holds the process back, on the same way. For
/// v1 also what `memory.stat` says of the groups above that are not mounted.
std::optional<std::uint64_t> cgroup_memory_limit(const std::filesystem::path& system = "/");

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_CGROUP_HPP
