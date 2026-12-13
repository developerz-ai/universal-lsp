// Internal storage for graph-lite — private to src/, invisible to the C header.
//
// Shape (docs/graph-lite/README.md, Storage):
//   - A frozen CSR base segment (base_segment.hpp) plus a mutable overlay
//     (delta.hpp). Every node and edge owns a dense index: base entities first,
//     in id order, then overlay entities in the order they were added. Ids are
//     issued ascending, so dense order IS id order across both halves.
//   - id -> dense goes through a rank bitmap (id_rank.hpp); dense -> id is an
//     array read. Removal clears a tombstone bit and moves nothing, and adjusts
//     the endpoints' live-degree records (delta.hpp), so a degree is O(1) and a
//     node whose every edge died is skipped without reading its list.
//   - A node's adjacency, per direction, is its base slice minus tombstones,
//     then its overlay list. Both halves ascend by edge id and every overlay id
//     is above every base id, so lists ascend by edge id with no sort.
//   - Tags are interned to u32 codes (intern.hpp); the base keeps a posting
//     list per tag code.
//   - Compaction folds overlay and tombstones into a fresh base. It runs when
//     the pending work (overlay entities plus tombstones) reaches the size of
//     the base, so every entity is rebuilt O(1) times amortized. Removals count
//     and check the trigger too, so a delete-only workload compacts.
//   - The base is immutable and shared: copying a Store (a snapshot) copies
//     the overlay, the bitmaps and a pointer, never the CSR arrays.
//   - Late ids. A batch may slot an id reserved earlier, below ids already
//     slotted (graph_lite_reserve_node_ids hands out ranges; batches apply in
//     any order). The rank bitmap only appends, so a late id goes to a small
//     side map instead, and every rank-indexed slot appended after it shifts
//     by one: dense = rank + (late slots taken before that rank). While a late
//     slot exists dense order is not id order, and every read that promises
//     ascending ids sorts what it returns. Compaction restores id order.
//
// Single-writer by contract (docs/graph-lite/README.md): nothing here is
// thread-safe; the caller serializes. A const Store may be read from any
// number of threads.
#ifndef GRAPH_LITE_STORE_HPP
#define GRAPH_LITE_STORE_HPP

#include "graph-lite.h" // graph_lite_id, graph_lite_status — the ABI spellings

#include "base_segment.hpp"
#include "bulk_rows.hpp"
#include "columns.hpp"
#include "delta.hpp"
#include "id_rank.hpp"
#include "intern.hpp"
#include "visit.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace graph_lite::internal {

// A dense index space ran out: more than kMaxSlots nodes or edges between two
// compactions. Maps to OUT_OF_MEMORY at the C seam, like any refusal to grow.
class CapacityError : public std::length_error {
public:
    using std::length_error::length_error;
};

// Dense indices are u32 with kNoIndex reserved. The internal test build may
// lower the limit: reaching the real one takes billions of entities.
#ifdef GRAPH_LITE_TEST_SLOT_LIMIT
inline uint32_t kMaxSlots = kNoIndex - 1;
#else
inline constexpr uint32_t kMaxSlots = kNoIndex - 1;
#endif

// An id counter that reaches this value is spent: the value itself is never
// issued, so the counter saturates instead of wrapping to the invalid id 0, and
// a saved counter always stays above every id it issued. An add on a spent
// counter is OUT_OF_MEMORY, like an exhausted slot space.
inline constexpr uint64_t kSpentId = UINT64_MAX;

// Everything a compaction builds before it commits; adopt() moves it in.
struct Compaction {
    std::shared_ptr<const BaseSegment> base;
    TagTable node_tags;
    TagTable edge_tags;
    IdRank node_rank;
    IdRank edge_rank;
    LiveBits node_live;
    LiveBits edge_live;
    std::vector<uint32_t> node_remap; // old dense -> new dense, kNoIndex if dead
    std::vector<uint32_t> edge_remap;
};

// The base of an empty store, shared by every one of them: a fresh Store
// allocates nothing.
[[nodiscard]] const std::shared_ptr<const BaseSegment>& empty_base() noexcept;

struct BulkBuild {
    Compaction next;                  // remaps cover the current slots
    std::vector<uint32_t> fresh_node; // fresh node k -> new dense, kNoIndex if dead
    std::vector<uint32_t> fresh_edge; // likewise; empty when fresh edge k is new dense k
};

class Store {
public:
    // Fallible mutations keep the strong guarantee: on a throw, nothing a
    // reader can observe has changed.
    graph_lite_status node_add(uint64_t tag, graph_lite_id* out_id);
    // Endpoints are dense indices of live nodes.
    graph_lite_status edge_add(uint32_t from, uint32_t to, uint64_t tag, graph_lite_id* out_id);

    // Removal of a LIVE entity by dense index, in two halves: prepare
    // allocates the degree records the removal adjusts (invisible on a throw),
    // commit cannot fail. A node's commit kills every incident edge first.
    void prepare_node_remove(uint32_t node);
    void commit_node_remove(uint32_t node) noexcept;
    void prepare_edge_remove(uint32_t edge);
    void commit_edge_remove(uint32_t edge) noexcept;

    // Loader-only: become exactly `loaded` — a verified base with an empty
    // overlay and no tombstones — with the id counters a file recorded. The
    // store must be fresh. Cannot fail: the loader built everything aside.
    void adopt_loaded(Compaction&& loaded, graph_lite_id next_node,
                      graph_lite_id next_edge) noexcept;
    // Advance the monotonic id counters (never lowers them): reservations
    // made on other threads catch up here (coordination.hpp).
    void reserve_ids(graph_lite_id next_node, graph_lite_id next_edge) noexcept;

    // --- batch slotting (store_slots.cpp) ------------------------------------
    // prepare_slots allocates for exactly these new ids (any order, any
    // position relative to ids already slotted) and for the degree records of
    // `touched` (Delta::prepare_batch: ascending, unique, every node whose
    // record the batch's adds and removals adjust). Afterwards slot_node,
    // slot_edge and the batch's commit_*_remove calls cannot fail. Strong: on
    // a throw nothing a reader sees has changed. Endpoints are dense indices.
    void prepare_slots(std::span<const graph_lite_id> node_ids,
                       std::span<const graph_lite_id> edge_ids, std::span<const uint32_t> touched);
    void slot_node(graph_lite_id id, uint32_t tag_code) noexcept;
    void slot_edge(graph_lite_id id, uint32_t from, uint32_t to, uint32_t tag_code) noexcept;

    // Tag codes for slot_*: strong, an unused code is invisible.
    [[nodiscard]] uint32_t intern_node_tag(uint64_t tag) { return node_tags_.intern(tag); }

    [[nodiscard]] uint32_t intern_edge_tag(uint64_t tag) { return edge_tags_.intern(tag); }

    // --- reads by id: the contracts the C seam exposes ---------------------
    graph_lite_status node_type(graph_lite_id id, uint64_t* out_tag) const noexcept;
    // Any out pointer may be null.
    graph_lite_status edge_info(graph_lite_id id, graph_lite_id* from, graph_lite_id* to,
                                uint64_t* out_tag) const noexcept;

    // Edge-id listing: *out_count is always the required size, cap below it
    // fails BUFFER_TOO_SMALL, buffer == NULL with cap == 0 is the size query,
    // and ids come back ascending. Does not allocate.
    graph_lite_status out_edge_ids(graph_lite_id id, graph_lite_id* buffer, uint64_t capacity,
                                   uint64_t* out_count) const noexcept;
    graph_lite_status in_edge_ids(graph_lite_id id, graph_lite_id* buffer, uint64_t capacity,
                                  uint64_t* out_count) const noexcept;

    graph_lite_status out_degree(graph_lite_id id, uint64_t* out_degree) const noexcept;
    graph_lite_status in_degree(graph_lite_id id, uint64_t* out_degree) const noexcept;
    // Neighbor listing (graph.cpp contract): too small a buffer reports the
    // required count and writes nothing; a null buffer with room is an error.
    graph_lite_status out_neighbors(graph_lite_id id, graph_lite_id* buffer, uint64_t capacity,
                                    uint64_t* out_count) const noexcept;
    graph_lite_status in_neighbors(graph_lite_id id, graph_lite_id* buffer, uint64_t capacity,
                                   uint64_t* out_count) const noexcept;

    [[nodiscard]] bool has_node(graph_lite_id id) const noexcept {
        return node_dense(id) != kNoIndex;
    }

    [[nodiscard]] bool has_edge(graph_lite_id id) const noexcept {
        return edge_dense(id) != kNoIndex;
    }

    [[nodiscard]] uint64_t node_count() const noexcept { return node_count_; }

    [[nodiscard]] uint64_t edge_count() const noexcept { return edge_count_; }

    [[nodiscard]] uint64_t next_node_id() const noexcept { return next_node_id_; }

    [[nodiscard]] uint64_t next_edge_id() const noexcept { return next_edge_id_; }

    [[nodiscard]] uint64_t memory_usage() const noexcept;

    // Append every live id, ascending. May throw; the caller guards.
    void collect_node_ids(std::vector<graph_lite_id>& out) const;
    void collect_edge_ids(std::vector<graph_lite_id>& out) const;

    // Live members of one tag, ascending: base posting list, then overlay.
    void nodes_with_tag(uint64_t tag, std::vector<graph_lite_id>& out) const;
    void edges_with_tag(uint64_t tag, std::vector<graph_lite_id>& out) const;

    // --- reads by dense index: the merged view -----------------------------
    // Dense index of a LIVE entity, or kNoIndex.
    [[nodiscard]] uint32_t node_dense(graph_lite_id id) const noexcept {
        const uint32_t dense = slot_of(node_rank_, node_late_, node_shift_, id);
        return dense != kNoIndex && node_live_.test(dense) ? dense : kNoIndex;
    }

    [[nodiscard]] uint32_t edge_dense(graph_lite_id id) const noexcept {
        const uint32_t dense = slot_of(edge_rank_, edge_late_, edge_shift_, id);
        return dense != kNoIndex && edge_live_.test(dense) ? dense : kNoIndex;
    }

    // True while dense order is id order (no late slot since compaction).
    [[nodiscard]] bool nodes_in_id_order() const noexcept { return node_shift_.empty(); }

    [[nodiscard]] bool edges_in_id_order() const noexcept { return edge_shift_.empty(); }

    // Any slot ever handed out to this id, dead or alive: an id that has one
    // can never be slotted again.
    [[nodiscard]] bool node_slotted(graph_lite_id id) const noexcept {
        return slot_of(node_rank_, node_late_, node_shift_, id) != kNoIndex;
    }

    [[nodiscard]] bool edge_slotted(graph_lite_id id) const noexcept {
        return slot_of(edge_rank_, edge_late_, edge_shift_, id) != kNoIndex;
    }

    // Pending work against the base: overlay entities plus tombstones, the
    // measure compaction triggers on and compaction_debt reports.
    [[nodiscard]] uint64_t pending_work() const noexcept {
        return uint64_t{delta_.node_count()} + delta_.edge_count() + dead_nodes_ + dead_edges_;
    }

    [[nodiscard]] uint64_t base_size() const noexcept {
        return uint64_t{base_->node_count()} + base_->edge_count();
    }

    [[nodiscard]] const std::shared_ptr<const BaseSegment>& shared_base() const noexcept {
        return base_;
    }

    // Slots ever handed out since the last compaction, dead ones included.
    [[nodiscard]] uint32_t node_slots() const noexcept { return node_live_.size(); }

    [[nodiscard]] uint32_t edge_slots() const noexcept { return edge_live_.size(); }

    [[nodiscard]] bool node_live(uint32_t node) const noexcept { return node_live_.test(node); }

    [[nodiscard]] bool edge_live(uint32_t edge) const noexcept { return edge_live_.test(edge); }

    [[nodiscard]] graph_lite_id node_id_at(uint32_t node) const noexcept {
        const uint32_t base = base_->node_count();
        return node < base ? base_->node_ids[node] : delta_.node(node - base).id;
    }

    [[nodiscard]] graph_lite_id edge_id_at(uint32_t edge) const noexcept {
        const uint32_t base = base_->edge_count();
        return edge < base ? base_->edge_ids[edge] : delta_.edge(edge - base).id;
    }

    [[nodiscard]] uint32_t node_tag_code(uint32_t node) const noexcept {
        const uint32_t base = base_->node_count();
        return node < base ? base_->node_tags[node] : delta_.node(node - base).tag;
    }

    [[nodiscard]] uint32_t edge_from(uint32_t edge) const noexcept {
        const uint32_t base = base_->edge_count();
        return edge < base ? base_->edge_from[edge] : delta_.edge(edge - base).from;
    }

    [[nodiscard]] uint32_t edge_to(uint32_t edge) const noexcept {
        const uint32_t base = base_->edge_count();
        return edge < base ? base_->edge_to[edge] : delta_.edge(edge - base).to;
    }

    // Live out- (Out) or in-degree of a live node: base slice length plus the
    // node's record adjustment. O(1); never reads the list.
    template <bool Out>
    [[nodiscard]] uint64_t degree(uint32_t node) const noexcept {
        return degree<Out>(node, delta_.lists(node));
    }

    [[nodiscard]] uint32_t edge_tag_code(uint32_t edge) const noexcept {
        const uint32_t base = base_->edge_count();
        return edge < base ? base_->edge_tags[edge] : delta_.edge(edge - base).tag;
    }

    // Codes in use: every tag code is below these.
    [[nodiscard]] uint32_t node_tag_codes() const noexcept { return node_tags_.size(); }

    [[nodiscard]] uint32_t edge_tag_codes() const noexcept { return edge_tags_.size(); }

    // Tag -> code, kNoIndex when no entity ever carried the tag.
    [[nodiscard]] uint32_t find_node_tag(uint64_t tag) const noexcept {
        return node_tags_.find(tag);
    }

    [[nodiscard]] uint32_t find_edge_tag(uint64_t tag) const noexcept {
        return edge_tags_.find(tag);
    }

    // fn(neighbor dense, edge dense) for every live edge of a live node, in
    // ascending edge-id order, until it returns false (visit.hpp). Out = edges
    // the node sources. Throws only what fn throws.
    template <bool Out, typename Fn>
    void for_each_adjacent(uint32_t node, Fn&& fn) const
        noexcept(noexcept(fn(uint32_t{}, uint32_t{}))) {
        walk<Out>(node, delta_.lists(node), fn);
    }

    // --- compaction (store_compact.cpp) -------------------------------------
    [[nodiscard]] bool wants_compaction() const noexcept;
    // True when the base alone is the canonical compacted form: no overlay,
    // no tombstones, and a posting list for exactly every tag code.
    [[nodiscard]] bool is_compact() const noexcept;
    // Fallible and read-only: the store is untouched until adopt().
    [[nodiscard]] Compaction build_compaction() const;
    void adopt(Compaction&& next) noexcept;

    // Install a compaction built from an earlier copy of this store (`from`)
    // into `next`: tombstones and entities added since `from` are replayed
    // over the new base. remaps receive old dense -> new dense for every slot
    // of this store, kNoIndex for the dead. False when `from` is not an
    // ancestor sharing this store's base (a compaction ran since): discard.
    // Read-only and fallible; this store is untouched (store_rebase.cpp).
    [[nodiscard]] bool rebase(const Store& from, Compaction&& built, Store& next,
                              std::vector<uint32_t>& node_remap,
                              std::vector<uint32_t>& edge_remap) const;

    // A new base holding the survivors of this store and of `rows`, in id
    // order — the batch path for large inputs (store_bulk.cpp). Read-only and
    // fallible; consumes `rows`. adopt_bulk() commits without allocating.
    [[nodiscard]] BulkBuild build_bulk(BulkRows&& rows) const;
    void adopt_bulk(Compaction&& next) noexcept;

    // Introspection for tests and accounting.
    [[nodiscard]] const BaseSegment& base() const noexcept { return *base_; }

    [[nodiscard]] const Delta& delta() const noexcept { return delta_; }

    [[nodiscard]] const TagTable& node_tag_table() const noexcept { return node_tags_; }

    [[nodiscard]] const TagTable& edge_tag_table() const noexcept { return edge_tags_; }

private:
    // dense = rank + late slots taken before that rank; late ids by map.
    [[nodiscard]] static uint32_t slot_of(const IdRank& rank, const U64Map& late,
                                          const std::vector<uint32_t>& shift,
                                          graph_lite_id id) noexcept {
        const uint32_t ranked = rank.lookup(id);
        if (ranked != kNoIndex) {
            if (shift.empty())
                return ranked;
            return ranked +
                   static_cast<uint32_t>(std::upper_bound(shift.begin(), shift.end(), ranked) -
                                         shift.begin());
        }
        if (shift.empty())
            return kNoIndex;
        const uint64_t* found = late.find(id);
        return found ? static_cast<uint32_t>(U64Map::value(found)) : kNoIndex;
    }

    // Live dense slots ordered by id (store_compact.cpp).
    template <bool Nodes>
    [[nodiscard]] std::vector<uint32_t> live_in_id_order() const;

    // for_each_adjacent with the node's record already looked up.
    template <bool Out, typename Fn>
    void walk(uint32_t node, const Delta::Lists* lists, Fn&& fn) const
        noexcept(noexcept(fn(uint32_t{}, uint32_t{}))) {
        if (degree<Out>(node, lists) == 0)
            return; // nothing live: skip a list of tombstones unread
        if (node < base_->node_count()) {
            const auto& off = Out ? base_->out_off : base_->in_off;
            const auto& nbr = Out ? base_->out_nbr : base_->in_nbr;
            const auto& edge = Out ? base_->out_edge : base_->in_edge;
            const uint64_t begin = off[node];
            const uint64_t end = off[node + 1];
            if (lists == nullptr) {
                // No record: no incident edge died since compaction, so the
                // slice is all live.
                for (uint64_t p = begin; p < end && visit(fn, nbr[p], edge[p]);)
                    ++p;
                return;
            }
            for (uint64_t p = begin; p < end; ++p)
                if (edge_live_.test(edge[p]) && !visit(fn, nbr[p], edge[p]))
                    return;
        }
        if (lists == nullptr)
            return;
        const uint32_t base_edges = base_->edge_count();
        for (uint32_t local = Out ? lists->out_head : lists->in_head; local != kNoIndex;
             local = Out ? delta_.edge(local).next_out : delta_.edge(local).next_in)
            if (edge_live_.test(base_edges + local) &&
                !visit(fn, Out ? delta_.edge(local).to : delta_.edge(local).from,
                       base_edges + local))
                return;
    }

    template <bool Out>
    void fill(uint32_t node, const Delta::Lists* lists, bool edges,
              graph_lite_id* buffer) const noexcept;
    template <bool Out>
    graph_lite_status list(graph_lite_id id, graph_lite_id* buffer, uint64_t capacity,
                           uint64_t* out_count) const noexcept;
    template <bool Out>
    graph_lite_status neighbors(graph_lite_id id, graph_lite_id* buffer, uint64_t capacity,
                                uint64_t* out_count) const noexcept;

    template <bool Out>
    [[nodiscard]] uint64_t degree(uint32_t node, const Delta::Lists* lists) const noexcept {
        // Every live count fits u32 (kMaxSlots), so the mod-2^32 sum is exact.
        uint32_t count = 0;
        if (node < base_->node_count()) {
            const auto& off = Out ? base_->out_off : base_->in_off;
            count = static_cast<uint32_t>(off[node + 1] - off[node]);
        }
        if (lists != nullptr)
            count += Out ? lists->out_adjust : lists->in_adjust;
        return count;
    }

    std::shared_ptr<const BaseSegment> base_ = empty_base();
    Delta delta_;
    IdRank node_rank_; // base ids, then overlay ids slotted in ascending order
    IdRank edge_rank_;
    U64Map node_late_; // late id -> dense; empty while node_shift_ is
    U64Map edge_late_;
    // Rank count at the moment each late slot was taken, non-decreasing.
    std::vector<uint32_t> node_shift_;
    std::vector<uint32_t> edge_shift_;
    uint64_t node_rank_top_ = 0; // highest id in node_rank_, 0 if none
    uint64_t edge_rank_top_ = 0;
    LiveBits node_live_;
    LiveBits edge_live_;
    TagTable node_tags_;
    TagTable edge_tags_;
    uint64_t node_count_ = 0; // live
    uint64_t edge_count_ = 0; // live
    uint64_t dead_nodes_ = 0; // tombstones since the last compaction
    uint64_t dead_edges_ = 0;
    uint64_t next_node_id_ = 1; // 0 never names an entity
    uint64_t next_edge_id_ = 1;
};

static_assert(std::is_nothrow_move_assignable_v<std::shared_ptr<const BaseSegment>> &&
                  std::is_nothrow_move_assignable_v<Delta> &&
                  std::is_nothrow_move_assignable_v<U64Map> &&
                  std::is_nothrow_move_assignable_v<IdRank> &&
                  std::is_nothrow_move_assignable_v<LiveBits> &&
                  std::is_nothrow_move_assignable_v<TagTable> &&
                  std::is_nothrow_move_assignable_v<PropertyStore>,
              "adopt() and the graph's compaction commit must not throw");

} // namespace graph_lite::internal

// Completes the handle typedef'd in graph-lite.h. The C header deliberately
// leaves it opaque — no binding may size or depend on this layout. Adjacency
// lives in the store; properties live in their own columns keyed by owner
// dense index, so a walk of the adjacency never touches property storage
// (docs/graph-lite/data-model.md).
namespace graph_lite::internal {
struct Coordination; // coordination.hpp: what threads other than the writer touch
} // namespace graph_lite::internal

struct graph_lite_graph {
    graph_lite::internal::Store store;
    graph_lite::internal::PropertyStore properties;

    // A read-only handle (graph_lite_snapshot) never changes after it is
    // built; `refs` counts the callers and the source's cache holding it. A
    // writable graph has a Coordination and refs == 1.
    bool read_only = false;
    mutable std::atomic<uint32_t> refs{1};
    std::unique_ptr<graph_lite::internal::Coordination> coordination;

    graph_lite_graph();
    ~graph_lite_graph(); // coordination.cpp: Coordination is incomplete here
    graph_lite_graph(const graph_lite_graph&) = delete;
    graph_lite_graph& operator=(const graph_lite_graph&) = delete;

    // Dense index of a live owner, or kNoIndex.
    [[nodiscard]] uint32_t owner_dense(graph_lite_kind kind, graph_lite_id id) const noexcept {
        return kind == GRAPH_LITE_NODE ? store.node_dense(id) : store.edge_dense(id);
    }

    [[nodiscard]] uint32_t owner_slots(graph_lite_kind kind) const noexcept {
        return kind == GRAPH_LITE_NODE ? store.node_slots() : store.edge_slots();
    }

    // Fold the overlay and tombstones into a fresh base, properties remapped
    // alongside. Strong guarantee: on a throw the graph is unchanged.
    void compact();

    // compact() when the store asks for it, else rebuild the property layout
    // when its churn asks for it. Every mutating entry point calls this first,
    // so neither topology nor property history outgrows the live graph by more
    // than a constant factor. Strong guarantee. True when dense indices moved:
    // one resolved before the call must be resolved again.
    bool maintain();
};

#endif // GRAPH_LITE_STORE_HPP
