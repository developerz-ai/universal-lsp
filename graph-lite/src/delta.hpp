// The mutable overlay on top of a base segment.
//
//   - Nodes added since the last compaction get dense indices after the base's
//     (local index i is dense base_nodes + i); edges likewise.
//   - Each node's added edges form a singly linked FIFO list per direction: a
//     head/tail record keyed by node dense index, next links in the edge row.
//   - The same record carries the node's live-degree adjustment per direction:
//     overlay edges added minus incident edges removed since the last
//     compaction. Base slice length plus adjustment is the live degree, O(1).
//   - Records exist only for nodes an overlay edge or a removal touched. They
//     start in a hash index keyed by dense node (sparse: one edge into a graph
//     of millions costs two records, not millions) and switch to an array over
//     every dense node once 1/16 of the nodes have one (delta.cpp says
//     why that point). A freshly compacted store pays nothing.
//   - Edge ids are issued ascending and lists append at the tail, so a list is
//     ascending by id and every id is above any base id: base slice, then
//     overlay list, is the order contract without a sort.
//
// Rows, not columns: an add touches one row per vector, and a list walk reads
// the neighbor and the next link from the same cache line. The overlay is
// bounded by compaction, so its layout favours write speed over bytes.
//
// Removal is not recorded here — tombstones live in the store's LiveBits, over
// base and overlay slots alike.
#ifndef GRAPH_LITE_DELTA_HPP
#define GRAPH_LITE_DELTA_HPP

#include "id_rank.hpp" // kNoIndex
#include "u64_map.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace graph_lite::internal {

class Delta {
public:
    struct NodeRow {
        uint64_t id;
        uint32_t tag;
    };

    struct EdgeRow {
        uint64_t id;
        uint32_t from; // dense node indices
        uint32_t to;
        uint32_t tag;
        uint32_t next_out; // local index of the next list entry, or kNoIndex
        uint32_t next_in;
    };

    struct Lists {
        uint32_t out_head;
        uint32_t out_tail;
        uint32_t in_head;
        uint32_t in_tail;
        uint32_t out_adjust; // live out-degree minus base slice length, mod 2^32
        uint32_t in_adjust;
    };

    static_assert(sizeof(NodeRow) == 16 && sizeof(EdgeRow) == 32 && sizeof(Lists) == 24,
                  "overlay rows are sized for one cache-line touch per add");

    [[nodiscard]] uint32_t node_count() const noexcept {
        return static_cast<uint32_t>(nodes_.size());
    }

    [[nodiscard]] uint32_t edge_count() const noexcept {
        return static_cast<uint32_t>(edges_.size());
    }

    [[nodiscard]] const NodeRow& node(uint32_t local) const noexcept { return nodes_[local]; }

    [[nodiscard]] const EdgeRow& edge(uint32_t local) const noexcept { return edges_[local]; }

    // A node's record, or null when nothing touched it since compaction.
    [[nodiscard]] const Lists* lists(uint32_t node) const noexcept {
        if (dense_)
            return &lists_[node];
        if (index_.size() == 0)
            return nullptr;
        const uint64_t* found = index_.find(node);
        return found ? &lists_[U64Map::value(found)] : nullptr;
    }

    // Records currently held, for accounting and tests.
    [[nodiscard]] uint32_t record_count() const noexcept {
        return static_cast<uint32_t>(lists_.size());
    }

    [[nodiscard]] bool dense() const noexcept { return dense_; }

    // Allocation halves; on a throw the overlay reads exactly as before (an
    // empty record is indistinguishable from none). node_slots is the store's
    // dense node count before the operation.
    void prepare_node();
    void prepare_edge(uint32_t from, uint32_t to, uint32_t node_slots);

    void prepare_record(uint32_t node, uint32_t node_slots) {
        if (!dense_) // dense: every node already has one
            add_record(node, node_slots);
    }

    // Every prepare a batch of `nodes` node and `edges` edge commits needs at
    // once (store_slots.cpp). touched lists, ascending and unique, every node
    // whose record the batch adjusts — edge endpoints and the neighbours of
    // removed nodes — and may name the batch's own nodes, which take dense
    // indices node_slots, node_slots + 1, ... in commit order.
    void prepare_batch(uint32_t nodes, uint32_t edges, std::span<const uint32_t> touched,
                       uint32_t node_slots);

    // Cannot fail once the matching prepare succeeded.
    void commit_node(uint64_t id, uint32_t tag) noexcept;
    void commit_edge(uint64_t id, uint32_t from, uint32_t to, uint32_t tag) noexcept;
    // An incident edge died: one fewer live edge out of from and into to. Both
    // records must have been prepared.
    void commit_removed(uint32_t from, uint32_t to) noexcept;

    [[nodiscard]] uint64_t memory_bytes() const noexcept;

private:
    void add_record(uint32_t node, uint32_t node_slots);
    [[nodiscard]] Lists& record(uint32_t node) noexcept;
    void make_dense(uint32_t node_slots);

    std::vector<NodeRow> nodes_;
    std::vector<EdgeRow> edges_;
    std::vector<Lists> lists_; // sparse: one per touched node; dense: per dense node
    U64Map index_;             // sparse: dense node -> lists_ position
    bool dense_ = false;
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_DELTA_HPP
