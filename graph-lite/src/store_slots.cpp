// Batch slotting: entities with caller-chosen ids, in two halves.
//
// prepare_slots() allocates everything a run of slot_node / slot_edge calls
// will need — rank blocks, late-map room, tombstone words, overlay rows and
// the degree records of every node the batch touches — so the slot calls themselves cannot fail and
// a batch commits with nothing left to refuse. An id above every ranked id appends to the rank
// bitmap; an id below (reserved earlier, applied later) is a late slot, see store.hpp.
#include "grow.hpp"
#include "store.hpp"

#include <algorithm>
#include <cassert>

namespace graph_lite::internal {
namespace {

// How many of `ids`, slotted in this order above `top`, will be late: each one
// not above every id ranked before it. Usually none.
uint32_t late_among(std::span<const graph_lite_id> ids, uint64_t top) noexcept {
    uint32_t late = 0;
    for (const graph_lite_id id : ids) {
        if (id > top)
            top = id;
        else
            ++late;
    }
    return late;
}

} // namespace

void Store::prepare_slots(std::span<const graph_lite_id> node_ids,
                          std::span<const graph_lite_id> edge_ids,
                          std::span<const uint32_t> touched) {
    if (uint64_t{node_slots()} + node_ids.size() > kMaxSlots)
        throw CapacityError("graph-lite: node slots exhausted before compaction");
    if (uint64_t{edge_slots()} + edge_ids.size() > kMaxSlots)
        throw CapacityError("graph-lite: edge slots exhausted before compaction");
    const auto nodes = static_cast<uint32_t>(node_ids.size());
    const auto edges = static_cast<uint32_t>(edge_ids.size());
    node_rank_.reserve_appends(node_ids);
    edge_rank_.reserve_appends(edge_ids);
    // Room for the late ones alone: the map is 32 bytes an id at the least, it
    // stays until the next compaction, and every snapshot copies it.
    if (const uint32_t late = late_among(node_ids, node_rank_top_); late > 0) {
        node_late_.reserve(late);
        reserve_for(node_shift_, node_shift_.size() + late);
    }
    if (const uint32_t late = late_among(edge_ids, edge_rank_top_); late > 0) {
        edge_late_.reserve(late);
        reserve_for(edge_shift_, edge_shift_.size() + late);
    }
    node_live_.reserve(nodes);
    edge_live_.reserve(edges);
    delta_.prepare_batch(nodes, edges, touched, node_slots());
}

void Store::slot_node(graph_lite_id id, uint32_t tag_code) noexcept {
    assert(id != 0 && !node_slotted(id) && "a slotted id is never slotted again");
    const uint32_t dense = node_slots();
    if (id > node_rank_top_) {
        node_rank_.prepare(id); // reserved by prepare_slots: allocates nothing
        node_rank_.commit(id);
        node_rank_top_ = id;
    } else {
        node_late_.insert_reserved(id, dense);
        node_shift_.push_back(node_rank_.size()); // reserved: cannot throw
    }
    node_live_.push_prepared();
    delta_.commit_node(id, tag_code);
    ++node_count_;
    next_node_id_ = std::max(next_node_id_, id + 1);
}

void Store::slot_edge(graph_lite_id id, uint32_t from, uint32_t to, uint32_t tag_code) noexcept {
    assert(id != 0 && !edge_slotted(id) && "a slotted id is never slotted again");
    assert(node_live_.test(from) && node_live_.test(to) && "endpoints are live");
    const uint32_t dense = edge_slots();
    if (id > edge_rank_top_) {
        edge_rank_.prepare(id);
        edge_rank_.commit(id);
        edge_rank_top_ = id;
    } else {
        edge_late_.insert_reserved(id, dense);
        edge_shift_.push_back(edge_rank_.size());
    }
    edge_live_.push_prepared();
    delta_.commit_edge(id, from, to, tag_code);
    ++edge_count_;
    next_edge_id_ = std::max(next_edge_id_, id + 1);
}

} // namespace graph_lite::internal
