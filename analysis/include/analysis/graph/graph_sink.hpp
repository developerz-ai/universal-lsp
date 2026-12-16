// The one seam between the materializer and graph-lite's C ABI. It owns the
// graph handle (RAII) and speaks in vocabulary kinds; nothing above it sees a
// graph_lite_* call or a status code.
//
// Writes arrive per file, bracketed by begin_file()/commit_file(). Each
// write is one C ABI call: all of them together are 0.3% of a cold index, so a
// batch per file has nothing to win (docs/engine/performance.md). Only a
// restored graph, which is one write of everything, goes in as a batch.
#ifndef ULSP_ANALYSIS_GRAPH_GRAPH_SINK_HPP
#define ULSP_ANALYSIS_GRAPH_GRAPH_SINK_HPP

#include "analysis/graph/vocabulary.hpp"

#include <graph-lite.h>

#include <cstdint>
#include <memory>
#include <span>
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
};

class GraphSink {
public:
    GraphSink();
    ~GraphSink();
    GraphSink(const GraphSink&) = delete;
    GraphSink& operator=(const GraphSink&) = delete;
    GraphSink(GraphSink&&) = delete;
    GraphSink& operator=(GraphSink&&) = delete;

    void begin_file();
    void commit_file();

    /// Closes an open bracket while unwinding. Per-op writes already applied
    /// stay; a batch would be dropped. The materializer's bookkeeping is then
    /// suspect, and the thrown error says why.
    void abandon_file() noexcept { in_file_ = false; }

    GraphId add_node(NodeKind kind, Provenance provenance);
    /// Removes the node and, inside graph-lite, every incident edge.
    void remove_node(GraphId id);
    /// `candidates` > 0 is ADR 0010's `+K`; it and the provenance live in the edge's tag.
    GraphId add_edge(GraphId from, GraphId to, EdgeKind kind, Provenance provenance,
                     std::uint32_t candidates);
    void remove_edge(GraphId id);

    /// Ids of the edges touching `node`, both directions (a self-loop once).
    std::vector<GraphId> incident_edges(GraphId node) const;
    /// Ids of the edges leaving `node`.
    std::vector<GraphId> out_edges(GraphId node) const;
    EdgeEnds edge(GraphId id) const;
    NodeTag node(GraphId id) const;

    /// Warm start into this empty graph: reserves every node id below
    /// `node_end` (one past the largest id the saved graph ever issued), so
    /// restored nodes keep their ids and new ones never reuse a dead one.
    void begin_restore(GraphId node_end);
    /// Records a node (its saved id) or edges (fresh ids, one reservation)
    /// for finish_restore.
    void restore_node(GraphId id, NodeKind kind);
    void restore_edges(std::span<const EdgeEnds> edges);
    /// Applies everything recorded as one bulk build.
    void finish_restore();

    /// One past the largest node id this graph issued (what a cache saves).
    GraphId node_end() const noexcept { return node_end_; }

    std::size_t node_count() const noexcept;
    std::size_t edge_count() const noexcept;

    /// Read access for traversal queries; the sink stays the only writer.
    const graph_lite_graph* raw() const noexcept { return graph_.get(); }

private:
    struct Destroy {
        void operator()(graph_lite_graph* g) const noexcept { graph_lite_graph_destroy(g); }
    };

    std::unique_ptr<graph_lite_graph, Destroy> graph_;
    /// Open between begin_restore and finish_restore.
    graph_lite_batch* restoring_ = nullptr;
    GraphId node_end_ = 1;
    bool in_file_ = false;
};

} // namespace ulsp::analysis::graph

#endif // ULSP_ANALYSIS_GRAPH_GRAPH_SINK_HPP
