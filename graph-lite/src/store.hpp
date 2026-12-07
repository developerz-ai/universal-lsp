// Internal storage for graph-lite — private to src/, invisible to the C header.
//
// Shape (docs/graph-lite/README.md, Storage):
//   - A frozen CSR base segment (base_segment.hpp) plus a mutable overlay
//     (delta.hpp). Every node and edge owns a dense index: base entities first,
//     in id order, then overlay entities in the order they were added. Ids are
//     issued ascending, so dense order IS id order across both halves.
//   - id -> dense goes through a rank bitmap (id_rank.hpp); dense -> id is an
//     array read. Removal clears a tombstone bit and moves nothing.
//   - A node's adjacency, per direction, is its base slice minus tombstones,
//     then its overlay list. Both halves ascend by edge id and every overlay id
//     is above every base id, so lists ascend by edge id with no sort.
//   - Tags are interned to u32 codes (intern.hpp); the base keeps a posting
//     list per tag code.
//   - Compaction folds overlay and tombstones into a fresh base. It runs when
//     the pending work (overlay entities plus tombstones) reaches the size of
//     the base, so every entity is rebuilt O(1) times amortized.
//
// Single-writer by contract (docs/graph-lite/README.md): nothing here is
// thread-safe; the caller serializes.
#ifndef GRAPH_LITE_STORE_HPP
#define GRAPH_LITE_STORE_HPP

#include "graph-lite.h" // graph_lite_id, graph_lite_status — the ABI spellings

#include "base_segment.hpp"
#include "columns.hpp"
#include "delta.hpp"
#include "id_rank.hpp"
#include "intern.hpp"

#include <cstdint>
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

// Dense indices are u32 with kNoIndex reserved.
inline constexpr uint32_t kMaxSlots = kNoIndex - 1;

// Everything a compaction builds before it commits; adopt() moves it in.
struct Compaction {
    BaseSegment base;
    TagTable node_tags;
    TagTable edge_tags;
    IdRank node_rank;
    IdRank edge_rank;
    LiveBits node_live;
    LiveBits edge_live;
    std::vector<uint32_t> node_remap; // old dense -> new dense, kNoIndex if dead
    std::vector<uint32_t> edge_remap;
};

class Store {
public:
    // Fallible mutations keep the strong guarantee: on a throw, nothing a
    // reader can observe has changed. Removal never allocates.
    graph_lite_status node_add(uint64_t tag, graph_lite_id* out_id);
    graph_lite_status edge_add(graph_lite_id from, graph_lite_id to, uint64_t tag,
                               graph_lite_id* out_id);
    graph_lite_status node_remove(graph_lite_id id) noexcept;
    graph_lite_status edge_remove(graph_lite_id id) noexcept;

    // Loader-only: become exactly `loaded` — a verified base with an empty
    // overlay and no tombstones — with the id counters a file recorded. The
    // store must be fresh. Cannot fail: the loader built everything aside.
    void adopt_loaded(Compaction&& loaded, graph_lite_id next_node,
                      graph_lite_id next_edge) noexcept;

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
        const uint32_t dense = node_rank_.lookup(id);
        return dense != kNoIndex && node_live_.test(dense) ? dense : kNoIndex;
    }

    [[nodiscard]] uint32_t edge_dense(graph_lite_id id) const noexcept {
        const uint32_t dense = edge_rank_.lookup(id);
        return dense != kNoIndex && edge_live_.test(dense) ? dense : kNoIndex;
    }

    // Slots ever handed out since the last compaction, dead ones included.
    [[nodiscard]] uint32_t node_slots() const noexcept { return node_live_.size(); }

    [[nodiscard]] uint32_t edge_slots() const noexcept { return edge_live_.size(); }

    [[nodiscard]] bool node_live(uint32_t node) const noexcept { return node_live_.test(node); }

    [[nodiscard]] bool edge_live(uint32_t edge) const noexcept { return edge_live_.test(edge); }

    [[nodiscard]] graph_lite_id node_id_at(uint32_t node) const noexcept {
        const uint32_t base = base_.node_count();
        return node < base ? base_.node_ids[node] : delta_.node(node - base).id;
    }

    [[nodiscard]] graph_lite_id edge_id_at(uint32_t edge) const noexcept {
        const uint32_t base = base_.edge_count();
        return edge < base ? base_.edge_ids[edge] : delta_.edge(edge - base).id;
    }

    [[nodiscard]] uint32_t node_tag_code(uint32_t node) const noexcept {
        const uint32_t base = base_.node_count();
        return node < base ? base_.node_tags[node] : delta_.node(node - base).tag;
    }

    [[nodiscard]] uint32_t edge_tag_code(uint32_t edge) const noexcept {
        const uint32_t base = base_.edge_count();
        return edge < base ? base_.edge_tags[edge] : delta_.edge(edge - base).tag;
    }

    // Tag -> code, kNoIndex when no entity ever carried the tag.
    [[nodiscard]] uint32_t find_node_tag(uint64_t tag) const noexcept {
        return node_tags_.find(tag);
    }

    [[nodiscard]] uint32_t find_edge_tag(uint64_t tag) const noexcept {
        return edge_tags_.find(tag);
    }

    // fn(neighbor dense, edge dense) for every live edge of a live node, in
    // ascending edge-id order. Out = edges the node sources. Throws only what
    // fn throws.
    template <bool Out, typename Fn>
    void for_each_adjacent(uint32_t node, Fn&& fn) const
        noexcept(noexcept(fn(uint32_t{}, uint32_t{}))) {
        if (node < base_.node_count()) {
            const std::span<const uint64_t> off = Out ? base_.out_off : base_.in_off;
            const std::span<const uint32_t> nbr = Out ? base_.out_nbr : base_.in_nbr;
            const std::span<const uint32_t> edge = Out ? base_.out_edge : base_.in_edge;
            for (uint64_t p = off[node], end = off[node + 1]; p < end; ++p)
                if (edge_live_.test(edge[p]))
                    fn(nbr[p], edge[p]);
        }
        const uint32_t base_edges = base_.edge_count();
        for (uint32_t local = Out ? delta_.out_head(node) : delta_.in_head(node); local != kNoIndex;
             local = Out ? delta_.edge(local).next_out : delta_.edge(local).next_in)
            if (edge_live_.test(base_edges + local))
                fn(Out ? delta_.edge(local).to : delta_.edge(local).from, base_edges + local);
    }

    // --- compaction (store_compact.cpp) -------------------------------------
    [[nodiscard]] bool wants_compaction() const noexcept;
    // True when the base alone is the canonical compacted form: no overlay,
    // no tombstones, and a posting list for exactly every tag code.
    [[nodiscard]] bool is_compact() const noexcept;
    // Fallible and read-only: the store is untouched until adopt().
    [[nodiscard]] Compaction build_compaction() const;
    void adopt(Compaction&& next) noexcept;

    // Introspection for tests and accounting.
    [[nodiscard]] const BaseSegment& base() const noexcept { return base_; }

    [[nodiscard]] const Delta& delta() const noexcept { return delta_; }

    [[nodiscard]] const TagTable& node_tag_table() const noexcept { return node_tags_; }

    [[nodiscard]] const TagTable& edge_tag_table() const noexcept { return edge_tags_; }

private:
    template <bool Out>
    void fill(uint32_t node, bool edges, graph_lite_id* buffer) const noexcept;
    template <bool Out>
    graph_lite_status list(graph_lite_id id, graph_lite_id* buffer, uint64_t capacity,
                           uint64_t* out_count) const noexcept;
    template <bool Out>
    graph_lite_status neighbors(graph_lite_id id, graph_lite_id* buffer, uint64_t capacity,
                                uint64_t* out_count) const noexcept;
    template <bool Out>
    [[nodiscard]] uint64_t degree(uint32_t node) const noexcept;

    BaseSegment base_;
    Delta delta_;
    IdRank node_rank_;
    IdRank edge_rank_;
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

static_assert(std::is_nothrow_move_assignable_v<BaseSegment> &&
                  std::is_nothrow_move_assignable_v<Delta> &&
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
struct graph_lite_graph {
    graph_lite::internal::Store store;
    graph_lite::internal::PropertyStore properties;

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

    // compact() when the store asks for it — call before an add.
    void maybe_compact() {
        if (store.wants_compaction())
            compact();
    }
};

#endif // GRAPH_LITE_STORE_HPP
