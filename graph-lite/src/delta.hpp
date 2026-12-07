// The mutable overlay on top of a base segment.
//
//   - Nodes added since the last compaction get dense indices after the base's
//     (local index i is dense base_nodes + i); edges likewise.
//   - Each node's added edges form a singly linked FIFO list per direction: a
//     head/tail record keyed by node dense index, next links in the edge row.
//     The head/tail records exist only while the overlay holds an edge, so a
//     freshly compacted store pays nothing for them.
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

#include <cstdint>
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
    };

    static_assert(sizeof(NodeRow) == 16 && sizeof(EdgeRow) == 32 && sizeof(Lists) == 16,
                  "overlay rows are sized for one cache-line touch per add");

    [[nodiscard]] uint32_t node_count() const noexcept {
        return static_cast<uint32_t>(nodes_.size());
    }

    [[nodiscard]] uint32_t edge_count() const noexcept {
        return static_cast<uint32_t>(edges_.size());
    }

    [[nodiscard]] const NodeRow& node(uint32_t local) const noexcept { return nodes_[local]; }

    [[nodiscard]] const EdgeRow& edge(uint32_t local) const noexcept { return edges_[local]; }

    // First overlay edge of a node's list, or kNoIndex.
    [[nodiscard]] uint32_t out_head(uint32_t node) const noexcept {
        return lists_.empty() ? kNoIndex : lists_[node].out_head;
    }

    [[nodiscard]] uint32_t in_head(uint32_t node) const noexcept {
        return lists_.empty() ? kNoIndex : lists_[node].in_head;
    }

    // Allocation halves; on a throw the overlay reads exactly as before.
    // node_slots is the store's dense node count before the add.
    void prepare_node();
    void prepare_edge(uint32_t node_slots);
    // Both prepares for `nodes` node and `edges` edge commits at once.
    void reserve(uint32_t nodes, uint32_t edges, uint32_t node_slots);

    // Cannot fail once the matching prepare succeeded.
    void commit_node(uint64_t id, uint32_t tag) noexcept;
    void commit_edge(uint64_t id, uint32_t from, uint32_t to, uint32_t tag) noexcept;

    [[nodiscard]] uint64_t memory_bytes() const noexcept;

private:
    std::vector<NodeRow> nodes_;
    std::vector<EdgeRow> edges_;
    std::vector<Lists> lists_; // per dense node; empty until the first edge
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_DELTA_HPP
