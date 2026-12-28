// What a load's adjacency check reads for a listed edge (persistence_decode.cpp):
// its owner and its other end in one direction, from wherever the load has them.
#ifndef GRAPH_LITE_PERSISTENCE_EDGE_ENDS_HPP
#define GRAPH_LITE_PERSISTENCE_EDGE_ENDS_HPP

#include "prefetch.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace graph_lite::internal {

// A load copies at most 1 MiB of edge ends: 8 bytes per edge, so up to
// 131,072 edges can use the copy. Larger files are checked against the image's
// own arrays. With overcommit, a large allocation can succeed only for the
// process to be killed as it fills the copy, so allocation refusal is not a
// substitute for the cap. The internal test build may lower it.
#ifdef GRAPH_LITE_TEST_EDGE_END_COPY_LIMIT
inline size_t kEdgeEndCopyLimit = size_t{1} << 20;
#else
inline constexpr size_t kEdgeEndCopyLimit = size_t{1} << 20;
#endif

// An edge's two ends: from, to.
struct Ends {
    uint32_t end[2];
};

static_assert(sizeof(Ends) == 8);

[[nodiscard]] inline bool can_copy_edge_ends(size_t edges) noexcept {
    // Divide before comparing: even an untrusted count cannot overflow the budget check.
    return edges != 0 && edges <= kEdgeEndCopyLimit / sizeof(Ends);
}

// Every edge's owner and other end in one direction: read from the load's
// side-by-side copy when it has one, from the image's two arrays when not.
struct EdgeEnds {
    const Ends* paired; // null: no copy
    std::span<const uint32_t> owners, others;
    size_t owner; // which end of a pair owns

    [[nodiscard]] size_t size() const noexcept { return owners.size(); }

    [[nodiscard]] uint32_t owner_of(uint32_t e) const noexcept {
        return paired ? paired[e].end[owner] : owners[e];
    }

    [[nodiscard]] uint32_t other_of(uint32_t e) const noexcept {
        return paired ? paired[e].end[1 - owner] : others[e];
    }

    void prefetch_if_in_range(uint32_t e) const noexcept {
        if (e >= size())
            return;
        prefetch(paired ? static_cast<const void*>(paired + e) : owners.data() + e);
        if (!paired)
            prefetch(others.data() + e);
    }
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_PERSISTENCE_EDGE_ENDS_HPP
