// Compaction: fold the overlay and the tombstones into a fresh base segment.
//
// Built aside, committed by moves: build_compaction() reads the store and
// allocates everything the next state needs — rows, CSR, postings, rank
// bitmaps, tag tables, the dense remaps the property columns follow — and
// adopt() swaps it in without allocating. A refusal anywhere in the build
// leaves the graph exactly as it was.
#include "huge_pages.hpp"
#include "store.hpp"

#include <algorithm>
#include <cassert>
#include <utility>

namespace graph_lite::internal {
namespace {

// Below this much pending work a rebuild costs more than the overlay does.
constexpr uint64_t kMinPending = 1024;

// Old tag code -> code in the rebuilt table, assigned on first use so tags no
// live entity carries are dropped.
class CodeRemap {
public:
    explicit CodeRemap(uint32_t old_codes) : map_(old_codes, kNoIndex) {}

    uint32_t operator()(uint32_t old_code, const TagTable& old_table, TagTable& next) {
        uint32_t& code = map_[old_code];
        if (code == kNoIndex)
            code = next.intern(old_table.tag(old_code));
        return code;
    }

private:
    std::vector<uint32_t> map_;
};

} // namespace

bool Store::wants_compaction() const noexcept {
    // Pending work at least the size of the base: the base at least doubles
    // between rebuilds, so each entity is rebuilt O(1) times amortized.
    // Tombstones alone trigger at half the base: a delete-only workload (which
    // can never add as much as the base holds) still compacts, and the base
    // at least halves between those rebuilds — O(1) amortized again.
    const uint64_t dead = dead_nodes_ + dead_edges_;
    const uint64_t pending = pending_work();
    const uint64_t base = base_size();
    return pending >= kMinPending && (pending >= base || dead * 2 >= base);
}

bool Store::is_compact() const noexcept {
    return delta_.node_count() == 0 && delta_.edge_count() == 0 && dead_nodes_ == 0 &&
           dead_edges_ == 0 &&
           base_->node_postings.offsets.size() == uint64_t{node_tags_.size()} + 1 &&
           base_->edge_postings.offsets.size() == uint64_t{edge_tags_.size()} + 1;
}

Compaction Store::build_compaction() const {
    Compaction next;
    SegmentRows rows;

    const uint32_t node_slot_count = node_slots();
    reserve_huge(rows.node_ids, static_cast<size_t>(node_count_));
    reserve_huge(rows.node_tags, static_cast<size_t>(node_count_));
    next.node_remap.assign(node_slot_count, kNoIndex);
    CodeRemap node_codes(node_tags_.size());
    for (const uint32_t node : live_in_id_order<true>()) {
        next.node_remap[node] = static_cast<uint32_t>(rows.node_ids.size());
        rows.node_ids.push_back(node_id_at(node));
        rows.node_tags.push_back(node_codes(node_tag_code(node), node_tags_, next.node_tags));
    }

    const uint32_t edge_slot_count = edge_slots();
    const uint32_t base_edges = base_->edge_count();
    reserve_huge(rows.edge_ids, static_cast<size_t>(edge_count_));
    reserve_huge(rows.edge_from, static_cast<size_t>(edge_count_));
    reserve_huge(rows.edge_to, static_cast<size_t>(edge_count_));
    reserve_huge(rows.edge_tags, static_cast<size_t>(edge_count_));
    next.edge_remap.assign(edge_slot_count, kNoIndex);
    CodeRemap edge_codes(edge_tags_.size());
    for (const uint32_t edge : live_in_id_order<false>()) {
        const bool in_base = edge < base_edges;
        const uint32_t from =
            in_base ? base_->edge_from[edge] : delta_.edge(edge - base_edges).from;
        const uint32_t to = in_base ? base_->edge_to[edge] : delta_.edge(edge - base_edges).to;
        assert(next.node_remap[from] != kNoIndex && next.node_remap[to] != kNoIndex &&
               "a live edge has live endpoints");
        next.edge_remap[edge] = static_cast<uint32_t>(rows.edge_ids.size());
        rows.edge_ids.push_back(edge_id_at(edge));
        rows.edge_from.push_back(next.node_remap[from]);
        rows.edge_to.push_back(next.node_remap[to]);
        rows.edge_tags.push_back(edge_codes(edge_tag_code(edge), edge_tags_, next.edge_tags));
    }

    next.node_rank = IdRank::build(rows.node_ids);
    next.edge_rank = IdRank::build(rows.edge_ids);
    next.node_live = LiveBits::all_set(static_cast<uint32_t>(rows.node_ids.size()));
    next.edge_live = LiveBits::all_set(static_cast<uint32_t>(rows.edge_ids.size()));
    next.base = std::make_shared<const BaseSegment>(
        build_base_segment(std::move(rows), next.node_tags.size(), next.edge_tags.size()));
    return next;
}

template <bool Nodes>
std::vector<uint32_t> Store::live_in_id_order() const {
    const LiveBits& live = Nodes ? node_live_ : edge_live_;
    std::vector<uint32_t> order;
    reserve_huge(order, static_cast<size_t>(Nodes ? node_count_ : edge_count_));
    for (uint32_t slot = 0; slot < live.size(); ++slot)
        if (live.test(slot))
            order.push_back(slot);
    if (!(Nodes ? nodes_in_id_order() : edges_in_id_order()))
        std::sort(order.begin(), order.end(), [this](uint32_t a, uint32_t b) {
            return Nodes ? node_id_at(a) < node_id_at(b) : edge_id_at(a) < edge_id_at(b);
        });
    return order;
}

template std::vector<uint32_t> Store::live_in_id_order<true>() const;
template std::vector<uint32_t> Store::live_in_id_order<false>() const;

void Store::adopt(Compaction&& next) noexcept {
    assert(next.base->node_count() == node_count_ && next.base->edge_count() == edge_count_ &&
           "a compaction adopts exactly the live entities");
    base_ = std::move(next.base);
    delta_ = Delta{};
    node_rank_ = std::move(next.node_rank);
    edge_rank_ = std::move(next.edge_rank);
    node_late_ = U64Map{};
    edge_late_ = U64Map{};
    std::vector<uint32_t>().swap(node_shift_);
    std::vector<uint32_t>().swap(edge_shift_);
    node_rank_top_ = base_->node_ids.empty() ? 0 : base_->node_ids.back();
    edge_rank_top_ = base_->edge_ids.empty() ? 0 : base_->edge_ids.back();
    node_live_ = std::move(next.node_live);
    edge_live_ = std::move(next.edge_live);
    node_tags_ = std::move(next.node_tags);
    edge_tags_ = std::move(next.edge_tags);
    dead_nodes_ = 0;
    dead_edges_ = 0;
}

void Store::adopt_loaded(Compaction&& loaded, graph_lite_id next_node,
                         graph_lite_id next_edge) noexcept {
    assert(node_count_ == 0 && edge_count_ == 0 && next_node_id_ == 1 && next_edge_id_ == 1 &&
           "only a fresh store adopts a file");
    node_count_ = loaded.base->node_count();
    edge_count_ = loaded.base->edge_count();
    adopt(std::move(loaded));
    next_node_id_ = next_node;
    next_edge_id_ = next_edge;
}

} // namespace graph_lite::internal

void graph_lite_graph::compact() {
    graph_lite::internal::Compaction next = store.build_compaction();
    graph_lite::internal::PropertyLayout layout = properties.remapped(
        next.node_remap, next.base->node_count(), next.edge_remap, next.base->edge_count());
    // Nothing below can throw.
    store.adopt(std::move(next));
    properties.adopt(std::move(layout));
}

bool graph_lite_graph::maintain() {
    if (store.wants_compaction()) {
        compact(); // rebuilds the property layout too
        return true;
    }
    if (properties.wants_rebuild())
        properties.adopt(properties.remapped({}, store.node_slots(), {}, store.edge_slots()));
    return false;
}
