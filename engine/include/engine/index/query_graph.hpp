// The read model's topology: an immutable CSR over the graph-lite graph,
// both directions, with dense node indices mapped back to files and symbol
// rows. Built once per published snapshot from whichever graph-lite handle is
// current (the live one, or one loaded from the cache), so readers traverse
// without touching the committer's graph.
#ifndef ULSP_ENGINE_INDEX_QUERY_GRAPH_HPP
#define ULSP_ENGINE_INDEX_QUERY_GRAPH_HPP

#include "analysis/graph/vocabulary.hpp"

#include <graph-lite.h>

#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace ulsp::indexer {

inline constexpr std::uint32_t kNoIndex = std::numeric_limits<std::uint32_t>::max();

struct QueryEdge {
    std::uint32_t node = 0; // the other end, dense
    analysis::graph::EdgeKind kind = analysis::graph::EdgeKind::calls;
    analysis::graph::Provenance provenance = analysis::graph::Provenance::resolved;
    std::uint32_t candidates = 0;
};

/// What a dense node stands for: a file (row == kNoIndex) or a symbol row.
struct NodeRef {
    std::uint32_t file = kNoIndex;
    std::uint32_t row = kNoIndex;
};

class QueryGraph {
public:
    /// One node per id in `ids` (which `refs` describes, index-aligned);
    /// edges are read from `graph`. An edge to an id outside `ids` means the
    /// graph and the records disagree: `InvariantError` (a corrupt cache).
    static QueryGraph build(const graph_lite_graph* graph, std::vector<std::uint64_t> ids,
                            std::vector<NodeRef> refs);

    std::size_t size() const noexcept { return ids_.size(); }

    std::size_t edge_count() const noexcept { return out_.size(); }

    std::optional<std::uint32_t> dense(std::uint64_t id) const;

    std::uint64_t id(std::uint32_t node) const { return ids_.at(node); }

    const NodeRef& ref(std::uint32_t node) const { return refs_.at(node); }

    std::span<const QueryEdge> out(std::uint32_t node) const;
    std::span<const QueryEdge> in(std::uint32_t node) const;

private:
    std::vector<std::uint64_t> ids_; // sorted
    std::vector<NodeRef> refs_;
    std::vector<std::uint32_t> out_offsets_;
    std::vector<QueryEdge> out_;
    std::vector<std::uint32_t> in_offsets_;
    std::vector<QueryEdge> in_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_QUERY_GRAPH_HPP
