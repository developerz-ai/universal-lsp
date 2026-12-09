// What threads other than the writer may touch on a writable graph, and the
// one lock that guards it (docs/graph-lite/README.md, Concurrency).
//
// The writer serializes its own calls; the library adds a mutex only where
// another thread meets it: graph_lite_snapshot copies the state, reservations
// advance the id counters, graph_lite_compact hands over a built base. Every
// write holds the mutex for its duration, so those three see whole writes.
// Reads of the writable handle take nothing — they are the writer's — and
// reads of a snapshot take nothing either: a snapshot never changes.
//
// A compaction built on another thread is never installed by that thread: it
// waits here until the writer's next write installs it. Installing touches
// the live store, and only the writer may do that while it might be reading.
#ifndef GRAPH_LITE_COORDINATION_HPP
#define GRAPH_LITE_COORDINATION_HPP

#include "store.hpp"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

namespace graph_lite::internal {

// Drops one reference to a read-only handle; the last one frees it.
void release_snapshot(graph_lite_graph* snapshot) noexcept;

struct SnapshotRelease {
    void operator()(graph_lite_graph* snapshot) const noexcept { release_snapshot(snapshot); }
};

using SnapshotRef = std::unique_ptr<graph_lite_graph, SnapshotRelease>;

// Reserved, not yet used ids: disjoint half-open ranges, ascending.
class IdRanges {
public:
    void add(uint64_t first, uint64_t count) {
        if (!ranges_.empty() && ranges_.back().second == first) {
            ranges_.back().second = first + count;
            return;
        }
        ranges_.emplace_back(first, first + count);
    }

    [[nodiscard]] bool contains(uint64_t id) const noexcept {
        const auto it = std::upper_bound(ranges_.begin(), ranges_.end(), id,
                                         [](uint64_t v, const auto& r) { return v < r.first; });
        return it != ranges_.begin() && id < std::prev(it)->second;
    }

    // These ranges minus `used` (ascending, each contained). Sized exactly:
    // the result outlives the batch, so a bound of one range per used id
    // would hold a batch-sized buffer for the graph's life.
    [[nodiscard]] IdRanges without(std::span<const uint64_t> used) const {
        size_t count = 0;
        split(used, [&count](uint64_t, uint64_t) { ++count; });
        IdRanges out;
        out.ranges_.reserve(count);
        split(used, [&out](uint64_t first, uint64_t end) { out.ranges_.emplace_back(first, end); });
        return out;
    }

    // Remove a validated consecutive run without rescanning its individual IDs.
    [[nodiscard]] IdRanges without_run(uint64_t first, uint64_t last) const {
        const auto after = std::upper_bound(ranges_.begin(), ranges_.end(), first,
                                            [](uint64_t v, const auto& r) { return v < r.first; });
        assert(after != ranges_.begin());
        const auto range = std::prev(after);
        const auto end = last + 1;
        assert(first <= last && last < range->second);
        IdRanges out;
        out.ranges_.reserve((ranges_.size() - 1) + static_cast<size_t>(range->first < first) +
                            static_cast<size_t>(end < range->second));
        out.ranges_.insert(out.ranges_.end(), ranges_.begin(), range);
        if (range->first < first)
            out.ranges_.emplace_back(range->first, first);
        if (end < range->second)
            out.ranges_.emplace_back(end, range->second);
        out.ranges_.insert(out.ranges_.end(), after, ranges_.end());
        return out;
    }

private:
    template <class Fn>
    void split(std::span<const uint64_t> used, Fn&& emit) const {
        size_t at = 0;
        for (auto [first, end] : ranges_) {
            for (; at < used.size() && used[at] < end; ++at) {
                if (used[at] > first)
                    emit(first, used[at]);
                first = used[at] + 1;
            }
            if (first < end)
                emit(first, end);
        }
    }

    std::vector<std::pair<uint64_t, uint64_t>> ranges_;
};

// A base built off the writer's path, waiting for the writer to install it.
struct PendingCompaction {
    SnapshotRef source;  // the state it was built from
    uint64_t version{0}; // Coordination::version when that state was frozen
    Compaction built;
};

struct Coordination {
    std::mutex mutex;
    uint64_t version = 0; // bumped by every write
    // The last snapshot handed out and the version it froze.
    SnapshotRef cached;
    uint64_t cached_version = 0;
    std::unique_ptr<PendingCompaction> pending;
    uint64_t dropped_compactions = 0; // installs refused by an allocation failure
    // Issue counters including reservations; the store catches up at the
    // next write (a reservation must not touch what the writer may read).
    uint64_t next_node_id = 1;
    uint64_t next_edge_id = 1;
    IdRanges reserved_nodes;
    IdRanges reserved_edges;
};

// graph_lite_compact in its two halves, so a test can interleave them as
// threads do. build_pending snapshots the graph (holding the mutex only for
// that) and builds on the calling thread. offer_pending queues the result for
// the writer's next write unless it could never install — built on a base the
// writer has since replaced — or a build of a newer state is queued already;
// returns whether it was queued.
[[nodiscard]] std::unique_ptr<PendingCompaction> build_pending(graph_lite_graph& graph);
bool offer_pending(graph_lite_graph& graph, std::unique_ptr<PendingCompaction> built);

// The id counters a frozen copy must carry: the store's, raised to what
// reservations have handed out. Caller holds the mutex.
[[nodiscard]] std::pair<uint64_t, uint64_t> issued_ids(const graph_lite_graph& graph) noexcept;

// Held by every write on a writable graph: locks, installs a pending
// compaction, syncs the id counters; on exit bumps the version and drops the
// snapshot cache, which the write made stale.
class WriteScope {
public:
    explicit WriteScope(graph_lite_graph& graph) noexcept;
    ~WriteScope();
    WriteScope(const WriteScope&) = delete;
    WriteScope& operator=(const WriteScope&) = delete;

    [[nodiscard]] Coordination& coordination() noexcept { return *graph_.coordination; }

private:
    graph_lite_graph& graph_;
    std::unique_lock<std::mutex> lock_;
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_COORDINATION_HPP
