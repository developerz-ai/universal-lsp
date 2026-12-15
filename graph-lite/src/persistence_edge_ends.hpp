// What a load's adjacency check reads for a listed edge (persistence_decode.cpp):
// its owner and its other end in one direction, from wherever the load has them.
#ifndef GRAPH_LITE_PERSISTENCE_EDGE_ENDS_HPP
#define GRAPH_LITE_PERSISTENCE_EDGE_ENDS_HPP

#include "prefetch.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace graph_lite::internal {

// An edge's two ends: from, to.
struct Ends {
    uint32_t end[2];
};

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

    void expect(uint32_t e) const noexcept {
        prefetch(paired ? static_cast<const void*>(paired + e) : owners.data() + e);
        if (!paired)
            prefetch(others.data() + e);
    }
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_PERSISTENCE_EDGE_ENDS_HPP
