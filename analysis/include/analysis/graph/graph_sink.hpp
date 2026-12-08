// The one seam between the materializer and graph-lite's C ABI. It owns the
// graph handle (RAII) and speaks in vocabulary kinds; nothing above it sees a
// graph_lite_* call or a status code.
//
// Writes arrive per file, bracketed by begin_file()/commit_file(). Today each
// write is one per-op C ABI call; when graph-lite's batch ABI lands, the
// bracket becomes one batch per file and nothing above this class changes.
#ifndef ULSP_ANALYSIS_GRAPH_GRAPH_SINK_HPP
#define ULSP_ANALYSIS_GRAPH_GRAPH_SINK_HPP

#include "analysis/graph/vocabulary.hpp"

#include <graph-lite.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace ulsp::analysis::graph {

using GraphId = std::uint64_t;

struct EdgeEnds {
    GraphId from = 0;
    GraphId to = 0;
    EdgeKind kind = EdgeKind::contains;
};

class GraphSink {
public:
    GraphSink();
    /// Takes ownership of a graph built elsewhere (a cache's), to keep
    /// writing into it. Throws InvariantError for null.
    explicit GraphSink(graph_lite_graph* adopted);

    void begin_file();
    void commit_file();

    /// Closes an open bracket while unwinding. Per-op writes already applied
    /// stay; a batch would be dropped. The materializer's bookkeeping is then
    /// suspect, and the thrown error says why.
    void abandon_file() noexcept { in_file_ = false; }

    GraphId add_node(NodeKind kind, Provenance provenance);
    /// Removes the node and, inside graph-lite, every incident edge.
    void remove_node(GraphId id);
    /// `candidates` > 0 is recorded on the edge (ADR 0010's `+K`).
    GraphId add_edge(GraphId from, GraphId to, EdgeKind kind, Provenance provenance,
                     std::uint32_t candidates);
    void remove_edge(GraphId id);

    /// Ids of the edges touching `node`, both directions (a self-loop once).
    std::vector<GraphId> incident_edges(GraphId node) const;
    /// Ids of the edges leaving `node`.
    std::vector<GraphId> out_edges(GraphId node) const;
    EdgeEnds edge(GraphId id) const;
    NodeKind node_kind(GraphId id) const;
    Provenance node_provenance(GraphId id) const;
    Provenance edge_provenance(GraphId id) const;
    /// The candidate count of a `*_candidate` edge; 0 on a certain edge.
    std::uint32_t edge_candidates(GraphId id) const;

    std::size_t node_count() const noexcept;
    std::size_t edge_count() const noexcept;

    /// Read access for traversal queries; the sink stays the only writer.
    const graph_lite_graph* raw() const noexcept { return graph_.get(); }

private:
    /// The `provenance` property; absent means `resolved` (the default is not stored).
    Provenance provenance(graph_lite_kind kind, GraphId id, const char* op) const;

    struct Destroy {
        void operator()(graph_lite_graph* g) const noexcept { graph_lite_graph_destroy(g); }
    };

    std::unique_ptr<graph_lite_graph, Destroy> graph_;
    bool in_file_ = false;
};

} // namespace ulsp::analysis::graph

#endif // ULSP_ANALYSIS_GRAPH_GRAPH_SINK_HPP
