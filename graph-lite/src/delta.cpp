#include "delta.hpp"

#include "grow.hpp"

#include <cassert>
#include <cstddef>
#include <cstdlib>

namespace graph_lite::internal {
namespace {

constexpr Delta::Lists kEmptyLists{kNoIndex, kNoIndex, kNoIndex, kNoIndex, 0, 0};

// Sparse records cost the record plus about two 16-byte index slots (~65 B)
// and a hash probe per touch; the dense array costs 24 B per node and an index.
// Switching once 1/16 of the nodes hold a record keeps the hash off the busy
// path (store_bench bulk insert stays at its pre-record speed) while the array
// stays bounded by 16 records' worth of bytes per node the overlay touched —
// proportional to overlay work, never to the graph alone.
bool dense_pays(uint64_t records, uint32_t node_slots) noexcept {
    return records * 16 >= node_slots;
}

} // namespace

void Delta::prepare_node() {
    reserve_for(nodes_, nodes_.size() + 1);
    if (dense_)
        reserve_for(lists_, lists_.size() + 1);
}

void Delta::commit_node(uint64_t id, uint32_t tag) noexcept {
    assert(nodes_.size() < nodes_.capacity() && "commit without prepare");
    nodes_.push_back(NodeRow{id, tag}); // reserved: cannot throw
    if (dense_) {
        assert(lists_.size() < lists_.capacity() && "commit without prepare");
        lists_.push_back(kEmptyLists);
    }
}

void Delta::make_dense(uint32_t node_slots) {
    std::vector<Lists> dense(node_slots, kEmptyLists);
    index_.for_each([&](uint64_t node, uint64_t at) noexcept {
        // A record above node_slots was prepared for a batch that then failed
        // before its nodes existed: empty, and dropped here.
        if (node < node_slots)
            dense[static_cast<size_t>(node)] = lists_[static_cast<size_t>(at)];
    });
    lists_ = std::move(dense);
    index_ = U64Map{};
    dense_ = true;
}

void Delta::add_record(uint32_t node, uint32_t node_slots) {
    assert(node < node_slots && "a record names a dense node");
    if (index_.find(node) != nullptr)
        return;
    if (dense_pays(uint64_t{lists_.size()} + 1, node_slots)) {
        make_dense(node_slots);
        return;
    }
    reserve_for(lists_, lists_.size() + 1);
    index_.insert(node, lists_.size()); // strong; the last fallible step
    lists_.push_back(kEmptyLists);      // reserved: cannot throw
}

void Delta::prepare_edge(uint32_t from, uint32_t to, uint32_t node_slots) {
    prepare_record(from, node_slots);
    prepare_record(to, node_slots); // a record left by a throw here reads as none
    reserve_for(edges_, edges_.size() + 1);
}

void Delta::prepare_batch(uint32_t nodes, uint32_t edges, std::span<const uint32_t> touched,
                          uint32_t node_slots) {
    reserve_for(nodes_, nodes_.size() + nodes);
    reserve_for(edges_, edges_.size() + edges);
    if (!dense_) {
        size_t fresh = 0;
        for (const uint32_t node : touched)
            fresh += index_.find(node) == nullptr ? size_t{1} : size_t{0};
        if (fresh > 0 && dense_pays(uint64_t{lists_.size()} + fresh, node_slots + nodes)) {
            make_dense(node_slots);
        } else if (fresh > 0) {
            reserve_for(lists_, lists_.size() + fresh);
            index_.reserve(fresh); // the last fallible step of the sparse path
            for (const uint32_t node : touched) {
                assert(node < uint64_t{node_slots} + nodes && "a record names a dense node");
                if (index_.find(node) != nullptr)
                    continue;
                index_.insert_reserved(node, lists_.size());
                lists_.push_back(kEmptyLists); // reserved: cannot throw
            }
        }
    }
    if (dense_)
        reserve_for(lists_, lists_.size() + nodes); // commit_node appends one each
}

Delta::Lists& Delta::record(uint32_t node) noexcept {
    if (dense_)
        return lists_[node];
    const uint64_t* found = index_.find(node);
    if (found == nullptr) // a commit without its prepare: the store is already wrong
        std::abort();
    return lists_[U64Map::value(found)];
}

void Delta::commit_edge(uint64_t id, uint32_t from, uint32_t to, uint32_t tag) noexcept {
    assert(edges_.size() < edges_.capacity() && "commit without prepare");
    const auto local = static_cast<uint32_t>(edges_.size());
    edges_.push_back(EdgeRow{id, from, to, tag, kNoIndex, kNoIndex}); // reserved: cannot throw

    Lists& source = record(from);
    if (source.out_tail == kNoIndex)
        source.out_head = local;
    else
        edges_[source.out_tail].next_out = local;
    source.out_tail = local;
    ++source.out_adjust;

    Lists& target = record(to);
    if (target.in_tail == kNoIndex)
        target.in_head = local;
    else
        edges_[target.in_tail].next_in = local;
    target.in_tail = local;
    ++target.in_adjust;
}

void Delta::commit_removed(uint32_t from, uint32_t to) noexcept {
    --record(from).out_adjust; // mod 2^32: a base edge dying takes it "below zero"
    --record(to).in_adjust;
}

uint64_t Delta::memory_bytes() const noexcept {
    return static_cast<uint64_t>(nodes_.capacity()) * sizeof(NodeRow) +
           static_cast<uint64_t>(edges_.capacity()) * sizeof(EdgeRow) +
           static_cast<uint64_t>(lists_.capacity()) * sizeof(Lists) + index_.memory_bytes();
}

} // namespace graph_lite::internal
