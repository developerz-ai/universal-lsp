// Store mutations and id-level reads over the merged base + overlay view.
// Compaction lives in store_compact.cpp.
#include "store.hpp"

#include "graph-lite.h"

#include <algorithm>
#include <cassert>

namespace graph_lite::internal {

const std::shared_ptr<const BaseSegment>& empty_base() noexcept {
    // A static segment behind a non-owning pointer (shared_ptr aliasing form
    // with an empty owner): no control block, so nothing here can allocate.
    static const BaseSegment segment;
    static const std::shared_ptr<const BaseSegment> empty(std::shared_ptr<const BaseSegment>{},
                                                          &segment);
    return empty;
}

// ---------------------------------------------------------------------------
// Mutations
// ---------------------------------------------------------------------------

graph_lite_status Store::node_add(uint64_t tag, graph_lite_id* out_id) {
    assert(out_id != nullptr && "null out_id is rejected at the C seam");
    if (node_slots() >= kMaxSlots)
        throw CapacityError("graph-lite: node slots exhausted before compaction");
    const graph_lite_id id = next_node_id_;
    const uint32_t code = node_tags_.intern(tag);
    node_rank_.prepare(id);
    node_live_.prepare();
    delta_.prepare_node();
    // Every allocation is behind us; the commit cannot fail.
    node_rank_.commit(id);
    node_rank_top_ = id;
    node_live_.push_prepared();
    delta_.commit_node(id, code);
    ++node_count_;
    next_node_id_ = id + 1; // the id is issued only once its record exists
    *out_id = id;
    return GRAPH_LITE_OK;
}

graph_lite_status Store::edge_add(graph_lite_id from, graph_lite_id to, uint64_t tag,
                                  graph_lite_id* out_id) {
    assert(out_id != nullptr && "null out_id is rejected at the C seam");
    const uint32_t source = node_dense(from);
    const uint32_t target = node_dense(to);
    if (source == kNoIndex || target == kNoIndex)
        return GRAPH_LITE_ERR_NOT_FOUND;
    if (edge_slots() >= kMaxSlots)
        throw CapacityError("graph-lite: edge slots exhausted before compaction");
    const graph_lite_id id = next_edge_id_;
    const uint32_t code = edge_tags_.intern(tag);
    edge_rank_.prepare(id);
    edge_live_.prepare();
    delta_.prepare_edge(node_slots());
    edge_rank_.commit(id);
    edge_rank_top_ = id;
    edge_live_.push_prepared();
    delta_.commit_edge(id, source, target, code);
    ++edge_count_;
    next_edge_id_ = id + 1; // issued only once both directions list it
    *out_id = id;
    return GRAPH_LITE_OK;
}

graph_lite_status Store::node_remove(graph_lite_id id) noexcept {
    const uint32_t node = node_dense(id);
    if (node == kNoIndex)
        return GRAPH_LITE_ERR_NOT_FOUND;
    // An edge never outlives an endpoint (docs/graph-lite/data-model.md).
    // Tombstoning moves nothing, so the lists can be walked while they die; a
    // self-loop dies in the out pass and is skipped by the in pass.
    const auto kill = [this](uint32_t, uint32_t edge) noexcept {
        edge_live_.clear(edge);
        --edge_count_;
        ++dead_edges_;
    };
    for_each_adjacent<true>(node, kill);
    for_each_adjacent<false>(node, kill);
    node_live_.clear(node);
    --node_count_;
    ++dead_nodes_;
    return GRAPH_LITE_OK;
}

graph_lite_status Store::edge_remove(graph_lite_id id) noexcept {
    const uint32_t edge = edge_dense(id);
    if (edge == kNoIndex)
        return GRAPH_LITE_ERR_NOT_FOUND;
    edge_live_.clear(edge);
    --edge_count_;
    ++dead_edges_;
    return GRAPH_LITE_OK;
}

graph_lite_status Store::restore_node(graph_lite_id id, uint64_t tag) {
    if (id == 0 || id < next_node_id_)
        return GRAPH_LITE_ERR_CORRUPT;
    const graph_lite_id previous = next_node_id_;
    next_node_id_ = id;
    graph_lite_id issued = 0;
    try {
        return node_add(tag, &issued);
    } catch (...) {
        next_node_id_ = previous;
        throw;
    }
}

graph_lite_status Store::restore_edge(graph_lite_id id, graph_lite_id from, graph_lite_id to,
                                      uint64_t tag) {
    if (id == 0 || id < next_edge_id_)
        return GRAPH_LITE_ERR_CORRUPT;
    const graph_lite_id previous = next_edge_id_;
    next_edge_id_ = id;
    graph_lite_id issued = 0;
    graph_lite_status status = GRAPH_LITE_OK;
    try {
        status = edge_add(from, to, tag, &issued);
    } catch (...) {
        next_edge_id_ = previous;
        throw;
    }
    if (status != GRAPH_LITE_OK)
        next_edge_id_ = previous;
    return status;
}

void Store::reserve_ids(graph_lite_id next_node, graph_lite_id next_edge) noexcept {
    if (next_node > next_node_id_)
        next_node_id_ = next_node;
    if (next_edge > next_edge_id_)
        next_edge_id_ = next_edge;
}

// ---------------------------------------------------------------------------
// Reads by id
// ---------------------------------------------------------------------------

graph_lite_status Store::node_type(graph_lite_id id, uint64_t* out_tag) const noexcept {
    assert(out_tag != nullptr && "null out_tag is rejected at the C seam");
    const uint32_t node = node_dense(id);
    if (node == kNoIndex)
        return GRAPH_LITE_ERR_NOT_FOUND;
    *out_tag = node_tags_.tag(node_tag_code(node));
    return GRAPH_LITE_OK;
}

graph_lite_status Store::edge_info(graph_lite_id id, graph_lite_id* from, graph_lite_id* to,
                                   uint64_t* out_tag) const noexcept {
    const uint32_t edge = edge_dense(id);
    if (edge == kNoIndex)
        return GRAPH_LITE_ERR_NOT_FOUND;
    const uint32_t base = base_->edge_count();
    const bool in_base = edge < base;
    if (from)
        *from = node_id_at(in_base ? base_->edge_from[edge] : delta_.edge(edge - base).from);
    if (to)
        *to = node_id_at(in_base ? base_->edge_to[edge] : delta_.edge(edge - base).to);
    if (out_tag)
        *out_tag = edge_tags_.tag(edge_tag_code(edge));
    return GRAPH_LITE_OK;
}

template <bool Out>
uint64_t Store::degree(uint32_t node) const noexcept {
    uint64_t count = 0;
    if (dead_edges_ == 0) {
        // No tombstones: a base slice is all live, its length is its degree.
        if (node < base_->node_count()) {
            const std::vector<uint64_t>& off = Out ? base_->out_off : base_->in_off;
            count = off[node + 1] - off[node];
        }
        for (uint32_t local = Out ? delta_.out_head(node) : delta_.in_head(node); local != kNoIndex;
             local = Out ? delta_.edge(local).next_out : delta_.edge(local).next_in)
            ++count;
        return count;
    }
    for_each_adjacent<Out>(node, [&count](uint32_t, uint32_t) noexcept { ++count; });
    return count;
}

template <bool Out>
void Store::fill(uint32_t node, bool edges, graph_lite_id* buffer) const noexcept {
    uint64_t at = 0;
    for_each_adjacent<Out>(node, [&](uint32_t nbr, uint32_t edge) noexcept {
        buffer[at++] = edges ? edge_id_at(edge) : node_id_at(nbr);
    });
}

template <bool Out>
graph_lite_status Store::list(graph_lite_id id, graph_lite_id* buffer, uint64_t capacity,
                              uint64_t* out_count) const noexcept {
    assert(out_count != nullptr && "null out_count is rejected at the C seam");
    assert((buffer != nullptr || capacity == 0) &&
           "null buffer with capacity is rejected at the C seam");
    const uint32_t node = node_dense(id);
    if (node == kNoIndex)
        return GRAPH_LITE_ERR_NOT_FOUND;
    const uint64_t required = degree<Out>(node);
    *out_count = required;
    if (required > capacity)
        return GRAPH_LITE_ERR_BUFFER_TOO_SMALL;
    fill<Out>(node, true, buffer);
    if (!edges_in_id_order()) // a late edge sits out of id order in its list
        std::sort(buffer, buffer + required);
    return GRAPH_LITE_OK;
}

template <bool Out>
graph_lite_status Store::neighbors(graph_lite_id id, graph_lite_id* buffer, uint64_t capacity,
                                   uint64_t* out_count) const noexcept {
    assert(out_count != nullptr && "null out_count is rejected at the C seam");
    const uint32_t node = node_dense(id);
    if (node == kNoIndex)
        return GRAPH_LITE_ERR_NOT_FOUND;
    // Check order is the contract: capacity first (so buffer == NULL with
    // capacity 0 stays the "how many?" probe), then a null buffer that would
    // actually be written into.
    const uint64_t required = degree<Out>(node);
    if (required > capacity) {
        *out_count = required;
        return GRAPH_LITE_ERR_BUFFER_TOO_SMALL;
    }
    if (required > 0 && buffer == nullptr)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    fill<Out>(node, false, buffer);
    *out_count = required;
    return GRAPH_LITE_OK;
}

graph_lite_status Store::out_edge_ids(graph_lite_id id, graph_lite_id* buffer, uint64_t capacity,
                                      uint64_t* out_count) const noexcept {
    return list<true>(id, buffer, capacity, out_count);
}

graph_lite_status Store::in_edge_ids(graph_lite_id id, graph_lite_id* buffer, uint64_t capacity,
                                     uint64_t* out_count) const noexcept {
    return list<false>(id, buffer, capacity, out_count);
}

graph_lite_status Store::out_neighbors(graph_lite_id id, graph_lite_id* buffer, uint64_t capacity,
                                       uint64_t* out_count) const noexcept {
    return neighbors<true>(id, buffer, capacity, out_count);
}

graph_lite_status Store::in_neighbors(graph_lite_id id, graph_lite_id* buffer, uint64_t capacity,
                                      uint64_t* out_count) const noexcept {
    return neighbors<false>(id, buffer, capacity, out_count);
}

graph_lite_status Store::out_degree(graph_lite_id id, uint64_t* out_degree) const noexcept {
    assert(out_degree != nullptr && "null out_degree is rejected at the C seam");
    const uint32_t node = node_dense(id);
    if (node == kNoIndex)
        return GRAPH_LITE_ERR_NOT_FOUND;
    *out_degree = degree<true>(node);
    return GRAPH_LITE_OK;
}

graph_lite_status Store::in_degree(graph_lite_id id, uint64_t* out_degree) const noexcept {
    assert(out_degree != nullptr && "null out_degree is rejected at the C seam");
    const uint32_t node = node_dense(id);
    if (node == kNoIndex)
        return GRAPH_LITE_ERR_NOT_FOUND;
    *out_degree = degree<false>(node);
    return GRAPH_LITE_OK;
}

void Store::collect_node_ids(std::vector<graph_lite_id>& out) const {
    const size_t first = out.size();
    out.reserve(out.size() + node_count_);
    for (uint32_t node = 0; node < node_slots(); ++node)
        if (node_live_.test(node))
            out.push_back(node_id_at(node));
    if (!nodes_in_id_order())
        std::sort(out.begin() + static_cast<std::ptrdiff_t>(first), out.end());
}

void Store::collect_edge_ids(std::vector<graph_lite_id>& out) const {
    const size_t first = out.size();
    out.reserve(out.size() + edge_count_);
    for (uint32_t edge = 0; edge < edge_slots(); ++edge)
        if (edge_live_.test(edge))
            out.push_back(edge_id_at(edge));
    if (!edges_in_id_order())
        std::sort(out.begin() + static_cast<std::ptrdiff_t>(first), out.end());
}

void Store::nodes_with_tag(uint64_t tag, std::vector<graph_lite_id>& out) const {
    const uint32_t code = node_tags_.find(tag);
    if (code == kNoIndex)
        return;
    const size_t first = out.size();
    for (const uint32_t node : base_->node_postings.of(code))
        if (node_live_.test(node))
            out.push_back(base_->node_ids[node]);
    const uint32_t base = base_->node_count();
    for (uint32_t local = 0; local < delta_.node_count(); ++local)
        if (delta_.node(local).tag == code && node_live_.test(base + local))
            out.push_back(delta_.node(local).id);
    if (!nodes_in_id_order())
        std::sort(out.begin() + static_cast<std::ptrdiff_t>(first), out.end());
}

void Store::edges_with_tag(uint64_t tag, std::vector<graph_lite_id>& out) const {
    const uint32_t code = edge_tags_.find(tag);
    if (code == kNoIndex)
        return;
    const size_t first = out.size();
    for (const uint32_t edge : base_->edge_postings.of(code))
        if (edge_live_.test(edge))
            out.push_back(base_->edge_ids[edge]);
    const uint32_t base = base_->edge_count();
    for (uint32_t local = 0; local < delta_.edge_count(); ++local)
        if (delta_.edge(local).tag == code && edge_live_.test(base + local))
            out.push_back(delta_.edge(local).id);
    if (!edges_in_id_order())
        std::sort(out.begin() + static_cast<std::ptrdiff_t>(first), out.end());
}

uint64_t Store::memory_usage() const noexcept {
    return base_->memory_bytes() + delta_.memory_bytes() + node_rank_.memory_bytes() +
           edge_rank_.memory_bytes() + node_live_.memory_bytes() + edge_live_.memory_bytes() +
           node_tags_.memory_bytes() + edge_tags_.memory_bytes() + node_late_.memory_bytes() +
           edge_late_.memory_bytes() +
           (node_shift_.capacity() + edge_shift_.capacity()) * sizeof(uint32_t);
}

} // namespace graph_lite::internal
