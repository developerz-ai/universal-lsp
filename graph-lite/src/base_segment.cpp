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
// keys[i]. Visiting i ascending keeps every bucket ascending. Cursors are
// u32 — a segment holds at most kMaxSlots elements — so the randomly written
// cursor array is half the size of the offsets.
std::vector<uint32_t> scatter(std::span<const uint32_t> keys, std::span<const uint64_t> offsets) {
    std::vector<uint32_t> members(keys.size());
    std::vector<uint32_t> cursor(offsets.begin(), offsets.end() - 1);
    for (size_t i = 0; i < keys.size(); ++i)
        members[cursor[keys[i]]++] = static_cast<uint32_t>(i);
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

// The heap arrays behind a segment built by compaction.
struct OwnedArrays {
    SegmentRows rows;
    std::vector<uint64_t> out_off, in_off, node_posting_off, edge_posting_off;
    std::vector<uint32_t> out_nbr, out_edge, in_nbr, in_edge, node_members, edge_members;
};

} // namespace

BaseSegment build_base_segment(SegmentRows&& rows, uint32_t node_tag_codes,
                               uint32_t edge_tag_codes) {
    assert(rows.node_ids.size() == rows.node_tags.size());
    assert(rows.edge_ids.size() == rows.edge_from.size() &&
           rows.edge_ids.size() == rows.edge_to.size() &&
           rows.edge_ids.size() == rows.edge_tags.size());
    auto owned = std::make_shared<OwnedArrays>();
    OwnedArrays& a = *owned;
    const auto nodes = static_cast<uint32_t>(rows.node_ids.size());
    if (nodes > 0) {
        fill_direction(rows.edge_from, rows.edge_to, nodes, a.out_off, a.out_nbr, a.out_edge);
        fill_direction(rows.edge_to, rows.edge_from, nodes, a.in_off, a.in_nbr, a.in_edge);
    }
    a.node_posting_off = bucket_offsets(rows.node_tags, node_tag_codes);
    a.node_members = scatter(rows.node_tags, a.node_posting_off);
    a.edge_posting_off = bucket_offsets(rows.edge_tags, edge_tag_codes);
    a.edge_members = scatter(rows.edge_tags, a.edge_posting_off);

    // Nothing below can throw: the row vectors move in.
    a.rows = std::move(rows);
    BaseSegment segment;
    segment.node_ids = a.rows.node_ids;
    segment.node_tags = a.rows.node_tags;
    segment.out_off = a.out_off;
    segment.in_off = a.in_off;
    segment.out_nbr = a.out_nbr;
    segment.out_edge = a.out_edge;
    segment.in_nbr = a.in_nbr;
    segment.in_edge = a.in_edge;
    segment.edge_ids = a.rows.edge_ids;
    segment.edge_from = a.rows.edge_from;
    segment.edge_to = a.rows.edge_to;
    segment.edge_tags = a.rows.edge_tags;
    segment.node_postings = {a.node_posting_off, a.node_members};
    segment.edge_postings = {a.edge_posting_off, a.edge_members};
    segment.storage = std::move(owned);
    return segment;
}

uint64_t BaseSegment::memory_bytes() const noexcept {
    return node_ids.size_bytes() + node_tags.size_bytes() + out_off.size_bytes() +
           in_off.size_bytes() + out_nbr.size_bytes() + out_edge.size_bytes() +
           in_nbr.size_bytes() + in_edge.size_bytes() + edge_ids.size_bytes() +
           edge_from.size_bytes() + edge_to.size_bytes() + edge_tags.size_bytes() +
           node_postings.offsets.size_bytes() + node_postings.members.size_bytes() +
           edge_postings.offsets.size_bytes() + edge_postings.members.size_bytes();
}

} // namespace graph_lite::internal
