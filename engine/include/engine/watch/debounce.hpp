// Turns a burst of raw watcher events into one batch (docs/engine/filesystem-changes.md).
// One logical save is 3–5 raw events; an agent's multi-file edit or a
// `git checkout` is hundreds. Two parameters, as mature watcher libraries
// converged on:
//   quiet    — resets on every event: the batch is due after this much silence;
//   max_wait — from the batch's FIRST event: bounds latency under a burst that
//              never goes quiet.
// Coalesced: one entry per path, a subtree rescan swallows the paths and
// subtrees under it. Pure — time comes only from the injected clock.
#ifndef ULSP_ENGINE_WATCH_DEBOUNCE_HPP
#define ULSP_ENGINE_WATCH_DEBOUNCE_HPP

#include "engine/core/clock.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::watch {

/// Long, so that an agent's burst of writes is one batch: a request never waits
/// for either, it takes the pending events in itself (docs/engine/filesystem-changes.md).
struct DebounceConfig {
    /// Resets on every event: a burst ends after this much silence.
    std::chrono::milliseconds quiet{2500};
    /// Bounds the wait from a batch's first event, however long the burst.
    std::chrono::milliseconds max_wait{10'000};
};

/// Open or visible in a client: reanalyse first. Everything else waits its turn.
enum class Priority : std::uint8_t { background, interactive };

enum class ChangeKind : std::uint8_t {
    path,    // this one entry may have changed (created, written, deleted, moved)
    subtree, // rescan this directory and everything under it ("" = the workspace)
};

struct Batch {
    std::vector<std::string> interactive; // paths, sorted
    std::vector<std::string> background;  // paths, sorted
    std::vector<std::string> subtrees;    // trailing '/', sorted, none nested in another
    std::size_t raw_events = 0;

    bool empty() const noexcept {
        return interactive.empty() && background.empty() && subtrees.empty();
    }
};

class Debouncer {
public:
    using time_point = std::chrono::steady_clock::time_point;

    /// `ConfigError` for a non-positive window or max_wait below quiet.
    Debouncer(DebounceConfig config, const core::Clock& clock);

    /// Other windows from now on, for what is pending too. Throws as the constructor does.
    void configure(DebounceConfig config);

    /// `path` is workspace-relative; a subtree is spelled with a trailing '/'.
    void add(std::string_view path, ChangeKind kind, Priority priority);

    bool pending() const noexcept { return first_.has_value(); }

    /// When the pending batch is due; nullopt when nothing is pending.
    std::optional<time_point> due() const;

    /// The batch, if it is due now.
    std::optional<Batch> take_due();

    /// The batch now, due or not — `settle` is the caller saying "I am done".
    std::optional<Batch> flush();

private:
    DebounceConfig config_;
    const core::Clock& clock_;
    std::map<std::string, Priority, std::less<>> paths_;
    std::set<std::string, std::less<>> subtrees_;
    std::size_t raw_ = 0;
    std::optional<time_point> first_;
    time_point last_{};
};

} // namespace ulsp::watch

#endif // ULSP_ENGINE_WATCH_DEBOUNCE_HPP
