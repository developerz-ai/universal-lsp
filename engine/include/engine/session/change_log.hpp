// What changed per definition between published epochs of one workspace
// (plan 101 slice 21, F5 `changes_since`). The host records every publish;
// the log diffs each COMPLETE snapshot (nothing pending) against the previous
// complete one — a bulk edit integrated over several partial chunks is one
// entry, and a cold index filling up is not "a change" — and keeps a bounded
// tail of entries, so an agent can ask "what changed since epoch E" without
// git and without the host keeping a history of snapshots.
#ifndef ULSP_ENGINE_SESSION_CHANGE_LOG_HPP
#define ULSP_ENGINE_SESSION_CHANGE_LOG_HPP

#include "engine/index/symbol_diff.hpp"

#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace ulsp::session {

class ChangeLog {
public:
    /// At most this many deltas are retained; the oldest epochs go first.
    explicit ChangeLog(std::size_t max_deltas = 20'000) : max_deltas_(max_deltas) {}

    /// `after` was published. An incomplete one is skipped (the next complete
    /// snapshot is diffed against the last complete one); an epoch that does
    /// not move forward (a reload of another process's checkpoint) restarts
    /// the history. Call from one thread (the host's); `since` may run
    /// concurrently.
    void record(const indexer::SnapshotPtr& after);

    /// Every definition changed after `epoch` up to and including `until`
    /// (the epoch of the snapshot the answer is labelled with), one delta per
    /// symbol, sorted like symbol_diff. nullopt when `epoch` is older than the
    /// retained history (`oldest()`) or newer than `until`.
    std::optional<std::vector<indexer::SymbolDelta>> since(std::uint64_t epoch,
                                                           std::uint64_t until) const;

    /// Releases the last complete snapshot (the workspace is being unloaded);
    /// the next complete publish restarts the history. Host thread only.
    void drop_baseline() noexcept { last_complete_.reset(); }

    /// The oldest epoch `since` answers for; nullopt before a complete publish.
    std::optional<std::uint64_t> oldest() const;

private:
    struct Entry {
        std::uint64_t to = 0;
        std::shared_ptr<const std::vector<indexer::SymbolDelta>> deltas;
    };

    void restart(std::uint64_t epoch);

    std::size_t max_deltas_;
    /// The last complete snapshot; host thread only.
    indexer::SnapshotPtr last_complete_;
    mutable std::mutex mutex_;
    std::optional<std::uint64_t> oldest_;
    std::uint64_t newest_ = 0;
    std::deque<Entry> entries_;
    std::size_t retained_ = 0;
};

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_CHANGE_LOG_HPP
