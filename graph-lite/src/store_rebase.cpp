// Rebase: install a compaction that was built from an older copy of the store.
//
// graph_lite_compact builds the new base from a snapshot, off the writer's
// path. By the time the writer installs it, more has happened. Because the
// overlay only appends and tombstones only accumulate between compactions, the
// difference between that snapshot and now is exactly:
//   - slots live in the snapshot and dead now  -> tombstone them in the result;
//   - slots appended after the snapshot        -> slot them again on top.
// Nothing else can have changed, provided no compaction ran in between —
// checked by the base pointer they share.
#include "store.hpp"

#include <algorithm>
#include <cassert>
#include <utility>

namespace graph_lite::internal {

bool Store::rebase(const Store& from, Compaction&& built, Store& next,
                   std::vector<uint32_t>& node_remap, std::vector<uint32_t>& edge_remap) const {
    if (from.base_ != base_ || from.node_slots() > node_slots() || from.edge_slots() > edge_slots())
        return false;

    next = Store{};
    next.base_ = std::move(built.base);
    next.node_rank_ = std::move(built.node_rank);
    next.edge_rank_ = std::move(built.edge_rank);
    next.node_live_ = std::move(built.node_live);
    next.edge_live_ = std::move(built.edge_live);
    next.node_tags_ = std::move(built.node_tags);
    next.edge_tags_ = std::move(built.edge_tags);
    next.node_count_ = next.base_->node_count();
    next.edge_count_ = next.base_->edge_count();
    next.node_rank_top_ = next.base_->node_ids.empty() ? 0 : next.base_->node_ids.back();
    next.edge_rank_top_ = next.base_->edge_ids.empty() ? 0 : next.base_->edge_ids.back();
    next.next_node_id_ = next_node_id_;
    next.next_edge_id_ = next_edge_id_;

    // Slots the snapshot had: same entity, new position, maybe dead since.
    node_remap.assign(node_slots(), kNoIndex);
    edge_remap.assign(edge_slots(), kNoIndex);
    for (uint32_t node = 0; node < from.node_slots(); ++node) {
        if (!from.node_live_.test(node))
            continue;
        const uint32_t moved = built.node_remap[node];
        if (node_live_.test(node)) {
            node_remap[node] = moved;
            continue;
        }
        // Its edges died with it; the edge pass below tombstones them.
        next.node_live_.clear(moved);
        --next.node_count_;
        ++next.dead_nodes_;
    }
    for (uint32_t edge = 0; edge < from.edge_slots(); ++edge) {
        if (!from.edge_live_.test(edge))
            continue;
        const uint32_t moved = built.edge_remap[edge];
        if (edge_live_.test(edge)) {
            edge_remap[edge] = moved;
            continue;
        }
        next.prepare_edge_remove(moved); // the endpoints' degree records
        next.commit_edge_remove(moved);
    }

    // Slots appended since: slot again, in the same order, with the same ids.
    // Appended node k (live ones counted) lands at next's slot count + k.
    std::vector<graph_lite_id> node_ids;
    std::vector<graph_lite_id> edge_ids;
    for (uint32_t node = from.node_slots(); node < node_slots(); ++node) {
        if (!node_live_.test(node))
            continue;
        node_remap[node] = next.node_slots() + static_cast<uint32_t>(node_ids.size());
        node_ids.push_back(node_id_at(node));
    }
    std::vector<uint32_t> touched;
    for (uint32_t edge = from.edge_slots(); edge < edge_slots(); ++edge) {
        if (!edge_live_.test(edge))
            continue;
        edge_ids.push_back(edge_id_at(edge));
        touched.push_back(node_remap[edge_from(edge)]);
        touched.push_back(node_remap[edge_to(edge)]);
    }
    std::sort(touched.begin(), touched.end());
    touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
    next.prepare_slots(node_ids, edge_ids, touched);
    for (uint32_t node = from.node_slots(); node < node_slots(); ++node) {
        if (!node_live_.test(node))
            continue;
        const uint32_t code = next.node_tags_.intern(node_tags_.tag(node_tag_code(node)));
        assert(node_remap[node] == next.node_slots() && "slotted in the order counted above");
        next.slot_node(node_id_at(node), code);
    }
    const uint32_t base_edges = base_->edge_count();
    for (uint32_t edge = from.edge_slots(); edge < edge_slots(); ++edge) {
        if (!edge_live_.test(edge))
            continue;
        assert(edge >= base_edges && "slots after a snapshot are overlay slots");
        const Delta::EdgeRow& row = delta_.edge(edge - base_edges);
        const uint32_t code = next.edge_tags_.intern(edge_tags_.tag(row.tag));
        edge_remap[edge] = next.edge_slots();
        next.slot_edge(row.id, node_remap[row.from], node_remap[row.to], code);
    }
    return true;
}

} // namespace graph_lite::internal
