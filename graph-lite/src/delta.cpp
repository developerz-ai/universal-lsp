#include "delta.hpp"

#include "grow.hpp"

#include <cassert>
#include <cstddef>

namespace graph_lite::internal {
namespace {

constexpr Delta::Lists kEmptyLists{kNoIndex, kNoIndex, kNoIndex, kNoIndex};

} // namespace

void Delta::prepare_node() {
    reserve_for(nodes_, nodes_.size() + 1);
    if (!lists_.empty())
        reserve_for(lists_, lists_.size() + 1);
}

void Delta::commit_node(uint64_t id, uint32_t tag) noexcept {
    assert(nodes_.size() < nodes_.capacity() && "commit without prepare");
    nodes_.push_back(NodeRow{id, tag}); // reserved: cannot throw
    if (!lists_.empty()) {
        assert(lists_.size() < lists_.capacity() && "commit without prepare");
        lists_.push_back(kEmptyLists);
    }
}

void Delta::prepare_edge(uint32_t node_slots) {
    if (lists_.empty())
        lists_ = std::vector<Lists>(node_slots, kEmptyLists); // first overlay edge: every node
    assert(lists_.size() == node_slots && "list heads cover every dense node");
    reserve_for(edges_, edges_.size() + 1);
}

void Delta::reserve(uint32_t nodes, uint32_t edges, uint32_t node_slots) {
    reserve_for(nodes_, nodes_.size() + nodes);
    reserve_for(edges_, edges_.size() + edges);
    if (lists_.empty() && edges > 0) {
        std::vector<Lists> lists;
        lists.reserve(static_cast<size_t>(node_slots) + nodes);
        lists.assign(node_slots, kEmptyLists); // within capacity: cannot throw
        lists_.swap(lists);
    } else if (!lists_.empty()) {
        reserve_for(lists_, lists_.size() + nodes);
    }
}

void Delta::commit_edge(uint64_t id, uint32_t from, uint32_t to, uint32_t tag) noexcept {
    assert(edges_.size() < edges_.capacity() && "commit without prepare");
    const auto local = static_cast<uint32_t>(edges_.size());
    edges_.push_back(EdgeRow{id, from, to, tag, kNoIndex, kNoIndex}); // reserved: cannot throw

    Lists& source = lists_[from];
    if (source.out_tail == kNoIndex)
        source.out_head = local;
    else
        edges_[source.out_tail].next_out = local;
    source.out_tail = local;

    Lists& target = lists_[to];
    if (target.in_tail == kNoIndex)
        target.in_head = local;
    else
        edges_[target.in_tail].next_in = local;
    target.in_tail = local;
}

uint64_t Delta::memory_bytes() const noexcept {
    return static_cast<uint64_t>(nodes_.capacity()) * sizeof(NodeRow) +
           static_cast<uint64_t>(edges_.capacity()) * sizeof(EdgeRow) +
           static_cast<uint64_t>(lists_.capacity()) * sizeof(Lists);
}

} // namespace graph_lite::internal
