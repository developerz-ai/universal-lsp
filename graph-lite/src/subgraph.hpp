// The input of a whole-graph algorithm (graph-lite/algo.h): the subgraph a
// filter admits, copied once into compact CSR over local indices 0..n-1 in
// ascending id order. The copy costs one pass over the adjacency and buys
// every algorithm tight, tombstone-free u32 arrays — iterative algorithms
// make many passes, so they stop paying for the overlay on each one. Local
// order is id order, so "smallest id" is "smallest local index" and results
// come out ascending with no sort.
#ifndef GRAPH_LITE_SUBGRAPH_HPP
#define GRAPH_LITE_SUBGRAPH_HPP

#include "graph-lite.h"

#include "filter.hpp"
#include "store.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace graph_lite::internal {

struct Subgraph {
    std::vector<graph_lite_id> ids; // local -> id, ascending
    std::vector<uint32_t> dense;    // local -> dense slot
    std::vector<uint32_t> local;    // dense slot -> local, kNoIndex if not admitted
    // CSR per direction, filled on request by with_out_edges() and
    // with_in_edges(): an algorithm copies only what it reads. Parallel edges
    // repeat.
    // Offsets are u32: a subgraph holds at most the store's kMaxSlots edges,
    // and half-width offsets keep more of every pass in cache.
    std::vector<uint32_t> out_off;
    std::vector<uint32_t> out_nbr;
    std::vector<uint32_t> in_off;
    std::vector<uint32_t> in_nbr;
    std::vector<uint32_t> out_degree; // filled by with_out_degrees(), for a reader of nothing more
    // The admitted edges, once any of the with_*() below has read them all: what
    // sizes the next copy. SIZE_MAX until then.
    size_t admitted_edges = SIZE_MAX;

    [[nodiscard]] uint32_t size() const noexcept { return static_cast<uint32_t>(ids.size()); }

    [[nodiscard]] std::span<const uint32_t> out(uint32_t v) const noexcept {
        return std::span<const uint32_t>(out_nbr).subspan(
            static_cast<size_t>(out_off[v]), static_cast<size_t>(out_off[v + 1] - out_off[v]));
    }

    [[nodiscard]] std::span<const uint32_t> in(uint32_t v) const noexcept {
        return std::span<const uint32_t>(in_nbr).subspan(
            static_cast<size_t>(in_off[v]), static_cast<size_t>(in_off[v + 1] - in_off[v]));
    }

    [[nodiscard]] uint64_t edge_count() const noexcept { return out_nbr.size(); }
};

// How many nodes the filter admits, allocating nothing: what a size query
// answers before any mapping is built.
[[nodiscard]] uint64_t admitted_count(const Store& store, const CompiledFilter& filter) noexcept;

// The admitted nodes and their local mapping, no edges yet.
[[nodiscard]] Subgraph admitted_nodes(const Store& store, const CompiledFilter& filter);

// Each fills its part of `graph` from the admitted edges between admitted nodes.
void with_out_edges(const Store& store, const CompiledFilter& filter, Subgraph& graph);
void with_in_edges(const Store& store, const CompiledFilter& filter, Subgraph& graph);
void with_out_degrees(const Store& store, const CompiledFilter& filter, Subgraph& graph);

} // namespace graph_lite::internal

#endif // GRAPH_LITE_SUBGRAPH_HPP
