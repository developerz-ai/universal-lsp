// The code graph of a workspace a cache saved (resolve::Saved), read where it lies: a node with
// its edges when the first change touches it (GraphSink::attach).
#ifndef ULSP_ANALYSIS_GRAPH_SAVED_GRAPH_HPP
#define ULSP_ANALYSIS_GRAPH_SAVED_GRAPH_HPP

#include "analysis/graph/vocabulary.hpp"
#include "analysis/resolve/saved.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace ulsp::analysis::graph {

using GraphId = std::uint64_t;

struct EdgeEnds {
    GraphId from = 0;
    GraphId to = 0;
    EdgeKind kind = EdgeKind::contains;
    Provenance provenance = Provenance::resolved;
    /// The candidate count of a `*_candidate` edge; 0 on a certain edge.
    std::uint32_t candidates = 0;

    friend bool operator==(const EdgeEnds&, const EdgeEnds&) = default;
};

class SavedGraph : public resolve::Saved {
public:
    /// One past the largest node id the graph ever issued, so that no id is issued twice.
    virtual GraphId node_end() const = 0;
    virtual std::size_t node_count() const = 0;
    virtual std::size_t edge_count() const = 0;

    /// `file`'s own node, then one for each of its definitions, in the order of their rows.
    virtual std::vector<GraphId> nodes(resolve::FileId file) const = 0;
    /// Throws InvariantError for what has no node.
    virtual GraphId node(resolve::SymRef ref) const = 0;
    /// What `node` stands for; nullopt for one that is gone.
    virtual std::optional<resolve::SymRef> symbol_of(GraphId node) const = 0;
    /// By the definition alone: whose member it is may make it another one (OwnerKinds).
    virtual NodeKind kind(GraphId node) const = 0;

    /// Adds the edges that touch `node`, one that starts and ends there once.
    virtual void add_edges(GraphId node, std::vector<EdgeEnds>& out) const = 0;
};

} // namespace ulsp::analysis::graph

#endif // ULSP_ANALYSIS_GRAPH_SAVED_GRAPH_HPP
