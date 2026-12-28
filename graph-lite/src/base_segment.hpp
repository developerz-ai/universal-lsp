// The immutable half of the store: a compressed-sparse-row segment built once
// by compaction and never mutated afterwards.
//
//   - Nodes are sorted by id; a node's dense index is its position.
//   - Both directions are materialized as CSR: out_off/in_off hold N+1 offsets
//     into the per-direction SoA arrays nbr[] (neighbor dense index) and
//     edge[] (edge dense index). A node's adjacency is one contiguous slice.
//   - Edges are sorted by id; an edge's dense index is its position. The CSR is
//     filled by a counting sort over edges in dense order, so every slice lists
//     its edges with ascending ids — the order contract costs no sort.
//   - Ids that follow each other are not stored (IdColumn).
//   - Tags are stored as codes from the store's TagTable. A posting list per
//     tag code (CSR keyed by code) names the members of each tag, ascending.
//
// Every array is sized exactly from the counts: a segment carries no slack.
//
// The arrays are read-only views. `storage` keeps alive whatever they point
// into: heap arrays built by compaction, or a file mapping verified by the
// loader (persistence_decode.cpp). Readers never know which.
#ifndef GRAPH_LITE_BASE_SEGMENT_HPP
#define GRAPH_LITE_BASE_SEGMENT_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace graph_lite::internal {

// Bytes one node and one edge cost in a segment, excluding bitmaps and
// properties; the 8 of the id only where ids do not follow each other. The
// footprint tests in tests/graph-lite/store_csr_test.cpp hold the whole store to
// these plus a few bits.
inline constexpr uint64_t kSegmentNodeBytes =
    8 /*id*/ + 4 /*tag*/ + 8 /*out_off*/ + 8 /*in_off*/ + 4 /*posting*/;
inline constexpr uint64_t kSegmentEdgeBytes =
    8 /*id*/ + 4 /*from*/ + 4 /*to*/ + 4 /*tag*/ + 2 * (4 /*nbr*/ + 4 /*edge*/) + 4 /*posting*/;

// Members of each tag code: members[offsets[c] .. offsets[c + 1]).
struct Postings {
    std::span<const uint64_t> offsets;
    std::span<const uint32_t> members;

    [[nodiscard]] std::span<const uint32_t> of(uint32_t code) const noexcept {
        if (static_cast<uint64_t>(code) + 1 >= offsets.size())
            return {};
        return members.subspan(static_cast<size_t>(offsets[code]),
                               static_cast<size_t>(offsets[code + 1] - offsets[code]));
    }
};

// The builder's input: the live entities, ascending by id. Edge endpoints are
// dense node indices in the segment being built.
struct SegmentRows {
    std::vector<uint64_t> node_ids;
    std::vector<uint32_t> node_tags;
    std::vector<uint64_t> edge_ids;
    std::vector<uint32_t> edge_from;
    std::vector<uint32_t> edge_to;
    std::vector<uint32_t> edge_tags;
};

// The ids of a segment's nodes or edges, ascending. Where none was removed, or
// reserved and never used, they follow each other: the first and their number say
// them all, and nothing else is kept. Any others are a view of the list.
class IdColumn {
public:
    IdColumn() = default;

    // `ids` must be strictly ascending, which is what lets the two ends tell.
    explicit IdColumn(std::span<const uint64_t> ids) noexcept
        : first_(ids.empty() ? 0 : ids.front()), size_(ids.size()) {
        if (!ids.empty() && ids.back() - ids.front() != ids.size() - 1)
            listed_ = ids;
    }

    [[nodiscard]] uint64_t operator[](size_t at) const noexcept {
        return listed_.empty() ? first_ + at : listed_[at];
    }

    [[nodiscard]] uint64_t back() const noexcept { return (*this)[size_ - 1]; }

    [[nodiscard]] size_t size() const noexcept { return size_; }

    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }

    // Empty when the ids follow each other: the list is not read then.
    [[nodiscard]] std::span<const uint64_t> listed() const noexcept { return listed_; }

private:
    uint64_t first_ = 0;
    size_t size_ = 0;
    std::span<const uint64_t> listed_;
};

struct BaseSegment {
    IdColumn node_ids;
    std::span<const uint32_t> node_tags;
    std::span<const uint64_t> out_off; // N + 1, or empty when N == 0
    std::span<const uint64_t> in_off;
    std::span<const uint32_t> out_nbr;
    std::span<const uint32_t> out_edge;
    std::span<const uint32_t> in_nbr;
    std::span<const uint32_t> in_edge;
    IdColumn edge_ids;
    std::span<const uint32_t> edge_from;
    std::span<const uint32_t> edge_to;
    std::span<const uint32_t> edge_tags;
    Postings node_postings;
    Postings edge_postings;
    std::shared_ptr<const void> storage; // owns what the views above point into

    [[nodiscard]] uint32_t node_count() const noexcept {
        return static_cast<uint32_t>(node_ids.size());
    }

    [[nodiscard]] uint32_t edge_count() const noexcept {
        return static_cast<uint32_t>(edge_ids.size());
    }

    [[nodiscard]] uint64_t memory_bytes() const noexcept;
};

static_assert(sizeof(decltype(BaseSegment().node_ids[0])) == 8);
static_assert(sizeof(decltype(BaseSegment::node_tags)::value_type) == 4);
static_assert(sizeof(decltype(BaseSegment::out_off)::value_type) == 8);
static_assert(sizeof(decltype(BaseSegment::out_nbr)::value_type) == 4);
static_assert(sizeof(decltype(BaseSegment::out_edge)::value_type) == 4);
static_assert(sizeof(decltype(BaseSegment().edge_ids[0])) == 8);
static_assert(sizeof(decltype(BaseSegment::edge_from)::value_type) == 4);
static_assert(sizeof(decltype(Postings::members)::value_type) == 4);
static_assert(kSegmentNodeBytes == 32 && kSegmentEdgeBytes == 40,
              "the SoA row sizes above are the footprint budget");

// Counting sort into CSR, twice (out, in), plus the two posting lists. Throws
// on allocation failure with rows untouched; the rows move in only once every
// derived array exists.
[[nodiscard]] BaseSegment build_base_segment(SegmentRows&& rows, uint32_t node_tag_codes,
                                             uint32_t edge_tag_codes);

} // namespace graph_lite::internal

#endif // GRAPH_LITE_BASE_SEGMENT_HPP
