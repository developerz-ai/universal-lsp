// Cache hygiene (docs/engine/cache.md, "Hygiene"): delete the cache
// directories nobody uses any more, and nothing else.
//
// A directory under `<cache home>/ulsp/` is looked at only when its name is
// a cache's (location.hpp, `parse_cache_name`), whichever engine version wrote
// it. It goes when its workspace root is gone, when another tree now sits at
// that path, when it was last used more than the TTL ago, or when it was not used
// for a day while another version's cache of the same workspace was (what an
// upgrade leaves behind) — and only while this process holds its writer.lock, taken
// without waiting and held through the delete, so no writer starts mid-delete
// and a cache in use is never touched. A symlink, a non-directory or a
// directory owned by someone else is skipped with a warning naming it and the
// fix: never followed, never removed.
#ifndef ULSP_ENGINE_CACHE_SWEEP_HPP
#define ULSP_ENGINE_CACHE_SWEEP_HPP

#include "engine/cache/location.hpp"
#include "engine/cache/usage.hpp"
#include "engine/core/handles.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::cache {

inline constexpr std::chrono::seconds default_cache_ttl = std::chrono::days{7};

/// A cache unused this long goes when another version's cache of its workspace
/// was used since. Two versions in daily use beside each other both stay.
inline constexpr std::chrono::seconds superseded_after = std::chrono::days{1};

/// The automatic sweep runs at most this often per user, across processes.
inline constexpr std::chrono::hours sweep_interval{24};

/// `<cache home>/ulsp/.sweep`: its mtime is the last automatic sweep.
inline constexpr const char* sweep_stamp_file = ".sweep";

/// `<n><s|m|h|d|w>` ("7d", "12h"), or "0" for never. Anything else — a bare
/// number, a sign, a fraction, a zero with a unit, an overflow — is a
/// ConfigError naming `what` and the value.
std::chrono::seconds parse_ttl(std::string_view text, std::string_view what);

/// ULSP_CACHE_TTL: `default_cache_ttl` when unset, else `parse_ttl`.
std::chrono::seconds cache_ttl_from_env(const char* value);

/// The largest whole unit: "30d", "5h", "12m", "40s" (negative reads "0s").
std::string short_duration(std::chrono::seconds span);

enum class CacheState : std::uint8_t {
    fresh,      // kept: used within the TTL
    stale,      // last used longer ago than the TTL
    superseded, // another version's cache of the same workspace is the one in use
    orphaned,   // its workspace root is gone
    replaced,   // another tree now sits at its workspace root's path
    in_use,     // would go, but a writer holds it: kept
    skipped,    // not safe to touch (symlink, not a directory, foreign owner): kept, warned
};

std::string_view to_string(CacheState state) noexcept;

struct CacheEntry {
    std::filesystem::path dir;
    /// Whose cache of which workspace: what its name says.
    CacheName name;
    /// The workspace root it was made of; "" when unknown.
    std::string root;
    std::uint64_t bytes = 0;
    std::optional<WallTime> last_used;
    CacheState state = CacheState::fresh;
    /// Why it is in that state, in words.
    std::string reason;
    /// Deleted by this sweep (never in a dry run).
    bool removed = false;
};

struct SweepPolicy {
    /// Older than this is stale; 0: age never makes a cache go.
    std::chrono::seconds ttl = default_cache_ttl;
    WallTime now;
    /// Classify and count, delete nothing, create nothing.
    bool dry_run = false;
    /// Whose cache directories these may be; nullopt: this process's effective
    /// uid. The base itself is always checked against the effective uid.
    std::optional<std::uint32_t> owner;
};

struct SweepReport {
    /// Every cache-shaped entry, sorted by directory.
    std::vector<CacheEntry> entries;
    /// One line per entry skipped as unsafe or failing to delete: the path and the fix.
    std::vector<std::string> warnings;
    /// Deleted — or, in a dry run, that would be.
    std::size_t removed = 0;
    std::uint64_t freed = 0;
};

/// Sweeps (or, dry, surveys) `base` = `<cache home>/ulsp`. An absent base is
/// an empty report; a base that is a symlink or not ours is one warning.
SweepReport sweep(const std::filesystem::path& base, const SweepPolicy& policy);

/// The automatic sweep's claim on `base`: an exclusive lock on its stamp file,
/// held for the sweep, released on destruction.
class SweepGate {
public:
    /// The gate when a sweep is due — the stamp is `interval` old or absent —
    /// and no other process holds it; the stamp then reads `now`.
    static std::optional<SweepGate> claim(const std::filesystem::path& base, WallTime now,
                                          std::chrono::seconds interval = sweep_interval);

private:
#if defined(_WIN32)
    /// Unlocks first: Windows may release a closed handle's locks late.
    static void unlock_and_close(void* handle) noexcept;
    using File = core::Handle<void, unlock_and_close>;
#else
    using File = core::UniqueFd;
#endif
    explicit SweepGate(File stamp) noexcept : stamp_(std::move(stamp)) {}

    File stamp_; // releases the lock
};

/// The automatic sweep: nullopt when the TTL is 0, `base` does not exist, or
/// a sweep ran within `sweep_interval` (or runs now, elsewhere).
std::optional<SweepReport> sweep_if_due(const std::filesystem::path& base,
                                        const SweepPolicy& policy);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_SWEEP_HPP
