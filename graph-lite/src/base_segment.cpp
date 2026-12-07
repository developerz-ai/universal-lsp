#include "base_segment.hpp"

#include <cassert>
#include <cstddef>
#include <utility>

namespace graph_lite::internal {
namespace {

// offsets[k + 1] counts the members of bucket k, then a prefix sum turns the
// counts into starts. Size buckets + 1.
std::vector<uint64_t> bucket_offsets(std::span<const uint32_t> keys, uint32_t buckets) {
    std::vector<uint64_t> offsets(static_cast<size_t>(buckets) + 1, 0);
    for (const uint32_t key : keys)
        ++offsets[static_cast<size_t>(key) + 1];
    for (size_t k = 1; k < offsets.size(); ++k)
        offsets[k] += offsets[k - 1];
    return offsets;
}

// Second counting-sort pass: element i lands at the next free cell of bucket
// keys[i]. Visiting i ascending keeps every bucket ascending.
std::vector<uint32_t> scatter(std::span<const uint32_t> keys, std::span<const uint64_t> offsets) {
    std::vector<uint32_t> members(keys.size());
    std::vector<uint64_t> cursor(offsets.begin(), offsets.end() - 1);
    for (size_t i = 0; i < keys.size(); ++i)
        members[static_cast<size_t>(cursor[keys[i]]++)] = static_cast<uint32_t>(i);
    return members;
}

void fill_direction(std::span<const uint32_t> owner, std::span<const uint32_t> other,
                    uint32_t node_count, std::vector<uint64_t>& off, std::vector<uint32_t>& nbr,
                    std::vector<uint32_t>& edge) {
    off = bucket_offsets(owner, node_count);
    edge = scatter(owner, off);
    nbr.resize(edge.size());
    for (size_t p = 0; p < edge.size(); ++p)
        nbr[p] = other[edge[p]];
}

template <typename T>
uint64_t bytes_of(const std::vector<T>& v) noexcept {
    return static_cast<uint64_t>(v.capacity()) * sizeof(T);
}

} // namespace

BaseSegment build_base_segment(SegmentRows&& rows, uint32_t node_tag_codes,
                               uint32_t edge_tag_codes) {
    assert(rows.node_ids.size() == rows.node_tags.size());
    assert(rows.edge_ids.size() == rows.edge_from.size() &&
           rows.edge_ids.size() == rows.edge_to.size() &&
           rows.edge_ids.size() == rows.edge_tags.size());
    BaseSegment segment;
    const auto nodes = static_cast<uint32_t>(rows.node_ids.size());
    if (nodes > 0) {
        fill_direction(rows.edge_from, rows.edge_to, nodes, segment.out_off, segment.out_nbr,
                       segment.out_edge);
        fill_direction(rows.edge_to, rows.edge_from, nodes, segment.in_off, segment.in_nbr,
                       segment.in_edge);
    }
    segment.node_postings.offsets = bucket_offsets(rows.node_tags, node_tag_codes);
    segment.node_postings.members = scatter(rows.node_tags, segment.node_postings.offsets);
    segment.edge_postings.offsets = bucket_offsets(rows.edge_tags, edge_tag_codes);
    segment.edge_postings.members = scatter(rows.edge_tags, segment.edge_postings.offsets);

    // Nothing below can throw: the row vectors move in.
    segment.node_ids = std::move(rows.node_ids);
    segment.node_tags = std::move(rows.node_tags);
    segment.edge_ids = std::move(rows.edge_ids);
    segment.edge_from = std::move(rows.edge_from);
    segment.edge_to = std::move(rows.edge_to);
    segment.edge_tags = std::move(rows.edge_tags);
    return segment;
}

uint64_t BaseSegment::memory_bytes() const noexcept {
    return bytes_of(node_ids) + bytes_of(node_tags) + bytes_of(out_off) + bytes_of(in_off) +
           bytes_of(out_nbr) + bytes_of(out_edge) + bytes_of(in_nbr) + bytes_of(in_edge) +
           bytes_of(edge_ids) + bytes_of(edge_from) + bytes_of(edge_to) + bytes_of(edge_tags) +
           bytes_of(node_postings.offsets) + bytes_of(node_postings.members) +
           bytes_of(edge_postings.offsets) + bytes_of(edge_postings.members);
}

} // namespace graph_lite::internal
