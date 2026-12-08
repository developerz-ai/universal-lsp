// One memory budget per process over every workspace it hosts (ADR 0015).
// Over budget, the least recently used workspace drops its heap state (it
// checkpointed first; the next request reloads it warm from the cache).
// Idle workspaces — no session attached — go before attached ones.
//
// Budget: min(25 % of RAM, 4 GiB) by default; `ULSP_MEMORY_BUDGET` overrides
// ("512M", "2G", "1073741824"). A malformed value is a ConfigError: a typo
// must not mean "unlimited".
#ifndef ULSP_ENGINE_SESSION_MEMORY_BUDGET_HPP
#define ULSP_ENGINE_SESSION_MEMORY_BUDGET_HPP

#include "engine/index/index_snapshot.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace ulsp::session {

inline constexpr std::uint64_t max_default_budget = std::uint64_t{4} << 30;

/// min(total_ram / 4, 4 GiB).
std::uint64_t default_memory_budget(std::uint64_t total_ram) noexcept;

/// Bytes from "<n>", "<n>K", "<n>M", "<n>G" (binary units; an optional "iB"
/// or "B" suffix). Zero, overflow or anything else is a ConfigError.
std::uint64_t parse_memory_budget(std::string_view text);

/// `ULSP_MEMORY_BUDGET` when set (`env_value`), else the default for this machine.
std::uint64_t memory_budget(const char* env_value);

/// Physical memory of this machine, in bytes.
std::uint64_t total_ram();

struct EvictionCandidate {
    std::size_t id = 0;
    std::uint64_t bytes = 0;
    std::chrono::steady_clock::time_point last_used;
    std::size_t sessions = 0;
};

/// Ids to evict, in order, until the rest fit in `budget`: idle ones by
/// least recent use, then attached ones the same way.
std::vector<std::size_t> choose_evictions(std::vector<EvictionCandidate> loaded,
                                          std::uint64_t budget);

/// The heap a snapshot (and the index state behind it) holds, estimated from
/// its sizes: files, symbols, facts and graph. An estimate, consistently
/// applied — what the budget compares, not what RSS will say.
std::uint64_t estimate_bytes(const indexer::IndexSnapshot& snap);

/// This process's resident memory, anonymous (heap) and file-backed (mapped
/// cache, clean pages the kernel can reclaim) reported apart. Nullopt where
/// the platform does not say.
struct ProcessMemory {
    std::uint64_t anon_rss = 0;
    std::uint64_t mapped_rss = 0;
};

std::optional<ProcessMemory> process_memory();

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_MEMORY_BUDGET_HPP
