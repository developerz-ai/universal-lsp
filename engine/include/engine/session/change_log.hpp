// What changed per definition between published epochs of one workspace
// (plan 101 slice 21, F5 `changes_since`). The host records the symbol diff
// of every publish of a complete index (nothing pending) — a cold index
// filling up is not "a change" — and keeps a bounded tail of them, so an
// agent can ask "what did my edits (or anyone's) change since epoch E"
// without git and without the host keeping old snapshots alive.
#ifndef ULSP_ENGINE_SESSION_CHANGE_LOG_HPP
#define ULSP_ENGINE_SESSION_CHANGE_LOG_HPP

#include "engine/index/symbol_diff.hpp"

#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <vector>

namespace ulsp::session {

class ChangeLog {
public:
    /// At most this many deltas are retained; the oldest epochs go first.
    explicit ChangeLog(std::size_t max_deltas = 20'000) : max_deltas_(max_deltas) {}

    /// `after` was published over `before` (null: the first publish). Only
    /// complete snapshots count: until both are, the history (re)starts at
    /// `after`. An epoch that does not move forward (a reload of another
    /// process's checkpoint) restarts it too. Thread-safe.
    void record(const indexer::IndexSnapshot* before, const indexer::IndexSnapshot& after);

    /// Every definition changed after `epoch`, composed into one delta per
    /// symbol; nullopt when `epoch` is older than the retained history
    /// (`oldest()`) or newer than anything recorded. Thread-safe.
    std::optional<std::vector<indexer::SymbolDelta>> since(std::uint64_t epoch) const;

    /// The oldest epoch `since` answers for; nullopt before a complete publish.
    std::optional<std::uint64_t> oldest() const;

private:
    struct Entry {
        std::uint64_t to = 0;
        std::vector<indexer::SymbolDelta> deltas;
    };

    void restart(std::uint64_t epoch);

    std::size_t max_deltas_;
    mutable std::mutex mutex_;
    std::optional<std::uint64_t> oldest_;
    std::uint64_t newest_ = 0;
    std::deque<Entry> entries_;
    std::size_t retained_ = 0;
};

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_CHANGE_LOG_HPP
