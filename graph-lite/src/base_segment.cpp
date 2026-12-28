#include "base_segment.hpp"

#include "huge_pages.hpp"
#include "prefetch.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <memory>
#include <utility>

namespace graph_lite::internal {
namespace {

// offsets[k + 1] counts the members of bucket k, then a prefix sum turns the
// counts into starts. Size buckets + 1.
std::vector<uint64_t> bucket_offsets(std::span<const uint32_t> keys, uint32_t buckets) {
    std::vector<uint64_t> offsets;
    assign_huge(offsets, static_cast<size_t>(buckets) + 1, 0);
    // The bucket of the next key is anywhere among them: the count kAhead keys
    // on is asked for while this one is added.
    constexpr size_t kAhead = 32;
    const size_t hinted = keys.size() > kAhead ? keys.size() - kAhead : 0;
    for (size_t i = 0; i < hinted; ++i) {
        prefetch_write(&offsets[static_cast<size_t>(keys[i + kAhead]) + 1]);
        ++offsets[static_cast<size_t>(keys[i]) + 1];
    }
    for (size_t i = hinted; i < keys.size(); ++i)
        ++offsets[static_cast<size_t>(keys[i]) + 1];
    for (size_t k = 1; k < offsets.size(); ++k)
        offsets[k] += offsets[k - 1];
    return offsets;
}

// A u32 array whose every cell is about to be written: allocated without the
// zero fill a vector would give it first, and on large pages when it is large.
struct Cells {
    std::unique_ptr<uint32_t[]> data;
    size_t size = 0;

    void allocate(size_t count) {
        if (count == 0)
            return; // nothing to hold: nothing asked for
        data = std::make_unique_for_overwrite<uint32_t[]>(count);
        size = count;
        advise_huge(data.get(), count * sizeof(uint32_t));
    }

    [[nodiscard]] uint32_t& operator[](size_t at) noexcept { return data[at]; }

    [[nodiscard]] std::span<const uint32_t> view() const noexcept { return {data.get(), size}; }
};

// Second counting-sort pass: element i lands at the next free cell of bucket
// keys[i]. Visiting i ascending keeps every bucket ascending. Cursors are
// u32 — a segment holds at most kMaxSlots elements — so the randomly written
// cursor array is half the size of the offsets.
std::vector<uint32_t> scatter(std::span<const uint32_t> keys, std::span<const uint64_t> offsets) {
    std::vector<uint32_t> members;
    resize_huge(members, keys.size());
    std::vector<uint32_t> cursor(offsets.begin(), offsets.end() - 1);
    for (size_t i = 0; i < keys.size(); ++i)
        members[cursor[keys[i]]++] = static_cast<uint32_t>(i);
    return members;
}

// Nodes whose cursors and slices fit a core's L2 cache together.
constexpr uint32_t kBlockShift = 12;
constexpr uint32_t kBlockedFrom = uint32_t{1} << 16;
static_assert(kBlockShift <= 16); // an owner's place in its block fits 16 bits
// The most edges of one block copied aside, 12 bytes each.
constexpr size_t kBlockEdges = size_t{1} << 20;

// One direction's CSR: edges grouped by owner, ascending within each, the
// neighbour carried along. On a large segment the owner of the next edge is
// anywhere, so writing each row home directly misses cache every time. There,
// rows go to blocks of consecutive owners first, one sequential write stream
// per block, and home from there. They wait in the cells their block's rows end
// up in, so the scratch is 2 bytes an edge, the owner's place in its block (a
// twentieth of the segment being built), and a copy of one block at a time. A
// block too big to copy has few owners for its edges, and few blocks can be:
// its rows go home at once. Both passes are stable, so the order inside a slice
// is the same either way.
void fill_direction(std::span<const uint32_t> owner, std::span<const uint32_t> other,
                    uint32_t node_count, std::vector<uint64_t>& off, Cells& nbr, Cells& edge) {
    const size_t edges = owner.size();
    off = bucket_offsets(owner, node_count);
    nbr.allocate(edges); // a counting sort fills every cell, once
    edge.allocate(edges);
    std::vector<uint32_t> cursor(off.begin(), off.end() - 1);
    const auto place = [&](uint32_t from, uint32_t to, uint32_t e) noexcept {
        const uint32_t at = cursor[from]++;
        nbr[at] = to;
        edge[at] = e;
    };
    if (node_count < kBlockedFrom || edges == 0) { // no edge: no block scratch to size
        for (size_t e = 0; e < edges; ++e)
            place(owner[e], other[e], static_cast<uint32_t>(e));
        return;
    }

    struct Row {
        uint32_t owner, other, edge;
    };

    struct Block {
        uint32_t next; // free cell
        bool direct;
    };

    std::vector<Block> blocks(((node_count - 1) >> kBlockShift) + size_t{1});
    const auto first_cell = [&](size_t block) {
        return static_cast<size_t>(off[std::min(size_t{node_count}, block << kBlockShift)]);
    };
    const auto low = std::make_unique_for_overwrite<uint16_t[]>(edges);
    size_t largest = 1; // of those copied; a buffer is never empty
    for (size_t b = 0; b < blocks.size(); ++b) {
        const size_t size = first_cell(b + 1) - first_cell(b);
        blocks[b] = {static_cast<uint32_t>(first_cell(b)), size > kBlockEdges};
        if (!blocks[b].direct)
            largest = std::max(largest, size);
    }
    for (size_t e = 0; e < edges; ++e) {
        Block& block = blocks[owner[e] >> kBlockShift];
        const uint32_t at = block.direct ? cursor[owner[e]]++ : block.next++;
        nbr[at] = other[e];
        edge[at] = static_cast<uint32_t>(e);
        low[at] = static_cast<uint16_t>(owner[e] % (uint32_t{1} << kBlockShift));
    }
    const auto rows = std::make_unique_for_overwrite<Row[]>(largest);
    for (size_t b = 0; b < blocks.size(); ++b) {
        if (blocks[b].direct)
            continue;
        const auto first_owner = static_cast<uint32_t>(b << kBlockShift);
        const size_t begin = first_cell(b);
        const size_t size = first_cell(b + 1) - begin;
        for (size_t i = 0; i < size; ++i)
            rows[i] = {first_owner + low[begin + i], nbr[begin + i], edge[begin + i]};
        for (size_t i = 0; i < size; ++i)
            place(rows[i].owner, rows[i].other, rows[i].edge);
    }
}

// The heap arrays behind a segment built by compaction.
struct OwnedArrays {
    SegmentRows rows;
    std::vector<uint64_t> out_off, in_off, node_posting_off, edge_posting_off;
    Cells out_nbr, out_edge, in_nbr, in_edge;
    std::vector<uint32_t> node_members, edge_members;
};

// The column of `ids`, which are released when it has no need of them.
IdColumn keep_ids(std::vector<uint64_t>& ids) noexcept {
    const IdColumn column(ids);
    if (column.listed().empty())
        std::vector<uint64_t>().swap(ids);
    return column;
}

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
    segment.node_ids = keep_ids(a.rows.node_ids);
    segment.node_tags = a.rows.node_tags;
    segment.out_off = a.out_off;
    segment.in_off = a.in_off;
    segment.out_nbr = a.out_nbr.view();
    segment.out_edge = a.out_edge.view();
    segment.in_nbr = a.in_nbr.view();
    segment.in_edge = a.in_edge.view();
    segment.edge_ids = keep_ids(a.rows.edge_ids);
    segment.edge_from = a.rows.edge_from;
    segment.edge_to = a.rows.edge_to;
    segment.edge_tags = a.rows.edge_tags;
    segment.node_postings = {a.node_posting_off, a.node_members};
    segment.edge_postings = {a.edge_posting_off, a.edge_members};
    segment.storage = std::move(owned);
    return segment;
}

uint64_t BaseSegment::memory_bytes() const noexcept {
    return node_ids.listed().size_bytes() + node_tags.size_bytes() + out_off.size_bytes() +
           in_off.size_bytes() + out_nbr.size_bytes() + out_edge.size_bytes() +
           in_nbr.size_bytes() + in_edge.size_bytes() + edge_ids.listed().size_bytes() +
           edge_from.size_bytes() + edge_to.size_bytes() + edge_tags.size_bytes() +
           node_postings.offsets.size_bytes() + node_postings.members.size_bytes() +
           edge_postings.offsets.size_bytes() + edge_postings.members.size_bytes();
}

} // namespace graph_lite::internal
