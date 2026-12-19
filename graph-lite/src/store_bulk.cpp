// Bulk build: a batch big enough to outweigh the base, or any batch on an
// empty store, becomes a new base in one pass instead of one overlay append
// per entity. Survivors of the store (live, not removed by the batch) and the
// batch's surviving fresh entities are merged by id into rows, then the same
// counting-sort builder compaction uses turns them into CSR. Built aside,
// committed by moves, like a compaction: all or nothing.
#include "huge_pages.hpp"
#include "store.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <numeric>
#include <utility>

namespace graph_lite::internal {
namespace {

// Fresh entities that survive the batch, ascending by id. Batches usually
// add ids in ascending order, so the sort is usually skipped; and a batch
// whose every fresh entity survives in recorded order — the usual bulk load —
// is the identity, which needs no array at all: position k is fresh entity k.
class FreshOrder {
public:
    FreshOrder(const std::vector<graph_lite_id>& ids, const std::vector<uint8_t>& state) {
        if (ids.size() > kMaxSlots) // before the u32 index below could wrap
            throw CapacityError("graph-lite: bulk build stages more than the slot limit");
        size_ = ids.size();
        const auto dead = [](uint8_t bits) { return (bits & kAlive) == 0; };
        if (std::none_of(state.begin(), state.end(), dead) &&
            std::is_sorted(ids.begin(), ids.end()))
            return;
        materialize();
        std::erase_if(order_, [&](uint32_t k) { return dead(state[k]); });
        const auto by_id = [&ids](uint32_t a, uint32_t b) { return ids[a] < ids[b]; };
        if (!std::is_sorted(order_.begin(), order_.end(), by_id))
            std::sort(order_.begin(), order_.end(), by_id);
    }

    [[nodiscard]] bool identity() const noexcept { return identity_; }

    [[nodiscard]] size_t size() const noexcept { return identity_ ? size_ : order_.size(); }

    [[nodiscard]] uint32_t operator[](size_t i) const noexcept {
        return identity_ ? static_cast<uint32_t>(i) : order_[i];
    }

    // Drops the entities `dead` names, materializing the order first.
    template <typename Dead>
    void erase_if(Dead dead) {
        materialize();
        std::erase_if(order_, dead);
    }

private:
    void materialize() {
        if (!identity_)
            return;
        // Made at its size, not resized to it: g++-13 at -O3 takes the resize of
        // a vector it knows to be empty for a write through null.
        std::vector<uint32_t> order(size_);
        std::iota(order.begin(), order.end(), uint32_t{0});
        order_ = std::move(order);
        identity_ = false;
    }

    bool identity_ = true;
    size_t size_ = 0;
    std::vector<uint32_t> order_;
};

// Old tag code -> code in the rebuilt table, interned on first use.
class Codes {
public:
    Codes(const TagTable& old, TagTable& next)
        : old_(old), next_(next), map_(old.size(), kNoIndex) {}

    uint32_t old_code(uint32_t code) {
        uint32_t& mapped = map_[code];
        if (mapped == kNoIndex)
            mapped = next_.intern(old_.tag(code));
        return mapped;
    }

    // Tags repeat heavily within a batch: a few recent ones skip the hash.
    uint32_t tag(uint64_t value) {
        for (const auto& [cached, code] : recent_)
            if (code != kNoIndex && cached == value)
                return code;
        const uint32_t code = next_.intern(value);
        recent_[next_slot_++ % recent_.size()] = {value, code};
        return code;
    }

private:
    std::array<std::pair<uint64_t, uint32_t>, 8> recent_{{{0, kNoIndex},
                                                          {0, kNoIndex},
                                                          {0, kNoIndex},
                                                          {0, kNoIndex},
                                                          {0, kNoIndex},
                                                          {0, kNoIndex},
                                                          {0, kNoIndex},
                                                          {0, kNoIndex}}};
    size_t next_slot_ = 0;
    const TagTable& old_;
    TagTable& next_;
    std::vector<uint32_t> map_;
};

} // namespace

BulkBuild Store::build_bulk(BulkRows&& rows) const {
    BulkBuild out;
    Compaction& next = out.next;
    SegmentRows seg;

    // Nodes: store survivors and fresh survivors, merged by id.
    std::vector<uint32_t> kept = live_in_id_order<true>();
    std::erase_if(kept, [&](uint32_t node) { return bit_set(rows.removed_nodes, node); });
    const FreshOrder fresh(rows.node_ids, rows.node_state);
    next.node_remap.assign(node_slots(), kNoIndex);
    out.fresh_node.assign(rows.node_ids.size(), kNoIndex);
    reserve_huge(seg.node_ids, kept.size() + fresh.size());
    reserve_huge(seg.node_tags, kept.size() + fresh.size());
    Codes node_codes(node_tags_, next.node_tags);
    for (size_t a = 0, b = 0; a < kept.size() || b < fresh.size();) {
        const auto dense = static_cast<uint32_t>(seg.node_ids.size());
        if (b == fresh.size() ||
            (a < kept.size() && node_id_at(kept[a]) < rows.node_ids[fresh[b]])) {
            next.node_remap[kept[a]] = dense;
            seg.node_ids.push_back(node_id_at(kept[a]));
            seg.node_tags.push_back(node_codes.old_code(node_tag_code(kept[a])));
            ++a;
        } else {
            out.fresh_node[fresh[b]] = dense;
            seg.node_ids.push_back(rows.node_ids[fresh[b]]);
            seg.node_tags.push_back(node_codes.tag(rows.node_tags[fresh[b]]));
            ++b;
        }
    }
    if (seg.node_ids.size() > kMaxSlots)
        throw CapacityError("graph-lite: bulk build exceeds the node slot limit");

    // Edges: an edge survives when it and both endpoints do.
    const auto from_of = [&](uint32_t k) {
        return ((rows.edge_state[k] & kFromFresh) ? out.fresh_node
                                                  : next.node_remap)[rows.edge_from[k]];
    };
    const auto to_of = [&](uint32_t k) {
        return ((rows.edge_state[k] & kToFresh) ? out.fresh_node
                                                : next.node_remap)[rows.edge_to[k]];
    };
    std::vector<uint32_t> kept_edges = live_in_id_order<false>();
    std::erase_if(kept_edges, [&](uint32_t edge) {
        return bit_set(rows.removed_edges, edge) || next.node_remap[edge_from(edge)] == kNoIndex ||
               next.node_remap[edge_to(edge)] == kNoIndex;
    });
    // Every node fresh, alive and in order on an empty store: no endpoint can
    // be dead, and each already holds its new dense index.
    const bool endpoints_final = node_slots() == 0 && fresh.identity();
    FreshOrder fresh_edges(rows.edge_ids, rows.edge_state);
    if (!endpoints_final)
        fresh_edges.erase_if(
            [&](uint32_t k) { return from_of(k) == kNoIndex || to_of(k) == kNoIndex; });
    next.edge_remap.assign(edge_slots(), kNoIndex);
    const size_t edges = kept_edges.size() + fresh_edges.size();
    if (edges > kMaxSlots)
        throw CapacityError("graph-lite: bulk build exceeds the edge slot limit");
    // The usual bulk load: the recorded rows are the new base's rows.
    const bool rows_final = endpoints_final && kept_edges.empty() && fresh_edges.identity();
    reserve_huge(seg.edge_tags, edges);
    Codes edge_codes(edge_tags_, next.edge_tags);
    if (rows_final) {
        for (const uint64_t tag : rows.edge_tags)
            seg.edge_tags.push_back(edge_codes.tag(tag));
        seg.edge_ids = std::move(rows.edge_ids);
        seg.edge_from = std::move(rows.edge_from);
        seg.edge_to = std::move(rows.edge_to);
    } else {
        out.fresh_edge.assign(rows.edge_ids.size(), kNoIndex);
        reserve_huge(seg.edge_ids, edges);
        reserve_huge(seg.edge_from, edges);
        reserve_huge(seg.edge_to, edges);
        for (size_t a = 0, b = 0; a < kept_edges.size() || b < fresh_edges.size();) {
            const auto dense = static_cast<uint32_t>(seg.edge_ids.size());
            if (b == fresh_edges.size() ||
                (a < kept_edges.size() &&
                 edge_id_at(kept_edges[a]) < rows.edge_ids[fresh_edges[b]])) {
                const uint32_t edge = kept_edges[a++];
                next.edge_remap[edge] = dense;
                seg.edge_ids.push_back(edge_id_at(edge));
                seg.edge_from.push_back(next.node_remap[edge_from(edge)]);
                seg.edge_to.push_back(next.node_remap[edge_to(edge)]);
                seg.edge_tags.push_back(edge_codes.old_code(edge_tag_code(edge)));
            } else {
                const uint32_t k = fresh_edges[b++];
                out.fresh_edge[k] = dense;
                seg.edge_ids.push_back(rows.edge_ids[k]);
                seg.edge_from.push_back(from_of(k));
                seg.edge_to.push_back(to_of(k));
                seg.edge_tags.push_back(edge_codes.tag(rows.edge_tags[k]));
            }
        }
    }

    next.node_rank = IdRank::build(seg.node_ids);
    next.edge_rank = IdRank::build(seg.edge_ids);
    next.node_live = LiveBits::all_set(static_cast<uint32_t>(seg.node_ids.size()));
    next.edge_live = LiveBits::all_set(static_cast<uint32_t>(seg.edge_ids.size()));
    next.base = std::make_shared<const BaseSegment>(
        build_base_segment(std::move(seg), next.node_tags.size(), next.edge_tags.size()));
    return out;
}

void Store::adopt_bulk(Compaction&& next) noexcept {
    const BaseSegment& base = *next.base;
    if (!base.node_ids.empty())
        next_node_id_ = std::max(next_node_id_, base.node_ids.back() + 1);
    if (!base.edge_ids.empty())
        next_edge_id_ = std::max(next_edge_id_, base.edge_ids.back() + 1);
    node_count_ = base.node_count();
    edge_count_ = base.edge_count();
    adopt(std::move(next));
}

} // namespace graph_lite::internal
