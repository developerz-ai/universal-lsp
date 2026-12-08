// What a process costs while it does nothing (docs/engine/daemon.md,
// "Resource footprint"): threads, resident memory split heap/mapped, and
// every wake-up it took. `ulsp daemon stats` prints it; the idle test holds
// the daemon to its budget with the same reader.
#ifndef ULSP_ENGINE_DAEMON_FOOTPRINT_HPP
#define ULSP_ENGINE_DAEMON_FOOTPRINT_HPP

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>

namespace ulsp::daemon {

struct Footprint {
    std::size_t threads = 0;
    /// Resident heap and stacks (RssAnon).
    std::uint64_t anon_rss = 0;
    /// Resident file-backed pages (RssFile + RssShmem): the mapped cache, the
    /// binary. Clean: the kernel reclaims them under pressure.
    std::uint64_t mapped_rss = 0;
    /// Voluntary plus involuntary context switches over every thread: each
    /// wake-up counts once, so an idle process's count stands still.
    std::uint64_t context_switches = 0;
};

/// Pure: one /proc/<pid>[/task/<tid>]/status text. Fields it lacks read 0;
/// a field whose value is not a number is a ConfigError (a kernel we do not know).
Footprint parse_proc_status(std::string_view status);

/// `proc_dir` is /proc/<pid> or /proc/self: its status, with context switches
/// summed over task/*. Nullopt off Linux or when the process is gone.
std::optional<Footprint> read_footprint(const std::filesystem::path& proc_dir);

/// Hands freed heap back to the OS: mimalloc's `mi_collect(true)` when
/// mimalloc is the allocator (the release `ulsp` binary), glibc's
/// `malloc_trim(0)` where glibc is. Called when the daemon goes idle.
void release_memory() noexcept;

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_DAEMON_FOOTPRINT_HPP
