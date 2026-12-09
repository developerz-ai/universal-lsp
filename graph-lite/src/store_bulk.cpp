// Bulk build: a batch big enough to outweigh the base, or any batch on an
// empty store, becomes a new base in one pass instead of one overlay append
// per entity. Survivors of the store (live, not removed by the batch) and the
// batch's surviving fresh entities are merged by id into rows, then the same
// counting-sort builder compaction uses turns them into CSR. Built aside,
// committed by moves, like a compaction: all or nothing.
#include "store.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <utility>

namespace graph_lite::internal {
namespace {

// Fresh entities that survive the batch, ascending by id. Batches usually
// add ids in ascending order, so the sort is usually skipped; and a batch
// whose every fresh entity survives in recorded order — the usual bulk load —
// is the identity, which needs no array at all: position k is fresh entity k.
class FreshOrder {
public:
    FreshOrder(const std::vector<graph_lite_id>& ids, const std::vector<uint8_t>& alive) {
        if (ids.size() > kMaxSlots) // before the u32 index below could wrap
            throw CapacityError("graph-lite: bulk build stages more than the slot limit");
        size_ = ids.size();
        if (std::all_of(alive.begin(), alive.end(), [](uint8_t a) { return a != 0; }) &&
            std::is_sorted(ids.begin(), ids.end()))
            return;
        materialize();
        std::erase_if(order_, [&alive](uint32_t k) { return alive[k] == 0; });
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
        order_.resize(size_);
        for (size_t k = 0; k < size_; ++k)
            order_[k] = static_cast<uint32_t>(k);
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

void finish_bulk(Compaction& next, SegmentRows&& seg) {
    next.node_rank = IdRank::build(seg.node_ids);
    next.edge_rank = IdRank::build(seg.edge_ids);
    next.node_live = LiveBits::all_set(static_cast<uint32_t>(seg.node_ids.size()));
    next.edge_live = LiveBits::all_set(static_cast<uint32_t>(seg.edge_ids.size()));
    next.base = std::make_shared<const BaseSegment>(
        build_base_segment(std::move(seg), next.node_tags.size(), next.edge_tags.size()));
}

} // namespace

BulkBuild Store::build_bulk(BulkRows& rows, SegmentRows* direct) const {
    BulkBuild out;
    Compaction& next = out.next;
    if (direct != nullptr) {
        direct->node_ids = std::move(rows.node_ids);
        direct->edge_ids = std::move(rows.edge_ids);
        direct->node_tags.reserve(rows.node_tags.size());
        direct->edge_tags.reserve(rows.edge_tags.size());
        Codes node_codes(node_tags_, next.node_tags);
        Codes edge_codes(edge_tags_, next.edge_tags);
        for (const auto tag : rows.node_tags)
            direct->node_tags.push_back(node_codes.tag(tag));
        for (const auto tag : rows.edge_tags)
            direct->edge_tags.push_back(edge_codes.tag(tag));
        finish_bulk(next, std::move(*direct));
        return out;
    }
    SegmentRows seg;

    // Nodes: store survivors and fresh survivors, merged by id.
    std::vector<uint32_t> kept = live_in_id_order<true>();
    std::erase_if(kept, [&](uint32_t node) { return bit_set(rows.removed_nodes, node); });
    const FreshOrder fresh(rows.node_ids, rows.node_alive);
    next.node_remap.assign(node_slots(), kNoIndex);
    out.fresh_node.assign(rows.node_ids.size(), kNoIndex);
    seg.node_ids.reserve(kept.size() + fresh.size());
    seg.node_tags.reserve(kept.size() + fresh.size());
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

    // Edges: an edge survives when it and both endpoints do. On a store with
    // no live node, every endpoint is a fresh node; when those all survive in
    // order, fresh node k is new dense k: endpoints resolve without a lookup,
    // and none can be dead.
    const bool fresh_nodes_only = node_count_ == 0 && fresh.identity();
    const auto ref = [&](uint64_t endpoint) {
        if (endpoint >= kFreshRef)
            return fresh_nodes_only ? static_cast<uint32_t>(endpoint - kFreshRef)
                                    : out.fresh_node[static_cast<size_t>(endpoint - kFreshRef)];
        return next.node_remap[static_cast<uint32_t>(endpoint)];
    };
    std::vector<uint32_t> kept_edges = live_in_id_order<false>();
    std::erase_if(kept_edges, [&](uint32_t edge) {
        return bit_set(rows.removed_edges, edge) || next.node_remap[edge_from(edge)] == kNoIndex ||
               next.node_remap[edge_to(edge)] == kNoIndex;
    });
    FreshOrder fresh_edges(rows.edge_ids, rows.edge_alive);
    if (!fresh_nodes_only)
        fresh_edges.erase_if([&](uint32_t k) {
            return ref(rows.edge_from[k]) == kNoIndex || ref(rows.edge_to[k]) == kNoIndex;
        });
    next.edge_remap.assign(edge_slots(), kNoIndex);
    out.fresh_edge.assign(rows.edge_ids.size(), kNoIndex);
    const size_t edges = kept_edges.size() + fresh_edges.size();
    if (edges > kMaxSlots)
        throw CapacityError("graph-lite: bulk build exceeds the edge slot limit");
    seg.edge_ids.reserve(edges);
    seg.edge_from.reserve(edges);
    seg.edge_to.reserve(edges);
    seg.edge_tags.reserve(edges);
    Codes edge_codes(edge_tags_, next.edge_tags);
    for (size_t a = 0, b = 0; a < kept_edges.size() || b < fresh_edges.size();) {
        const auto dense = static_cast<uint32_t>(seg.edge_ids.size());
        if (b == fresh_edges.size() ||
            (a < kept_edges.size() && edge_id_at(kept_edges[a]) < rows.edge_ids[fresh_edges[b]])) {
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
            seg.edge_from.push_back(ref(rows.edge_from[k]));
            seg.edge_to.push_back(ref(rows.edge_to[k]));
            seg.edge_tags.push_back(edge_codes.tag(rows.edge_tags[k]));
        }
    }

    finish_bulk(next, std::move(seg));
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
