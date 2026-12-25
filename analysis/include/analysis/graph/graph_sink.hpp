// The one seam between the materializer and graph-lite's C ABI. It owns the
// graph handle (RAII) and speaks in vocabulary kinds; nothing above it sees a
// graph_lite_* call or a status code.
//
// Writes arrive per file, bracketed by begin_file()/commit_file(). Each
// write is one C ABI call: all of them together are 0.3% of a cold index, so a
// batch per file has nothing to win (docs/engine/performance.md).
//
// Over a graph that a cache saved (SavedGraph), the graph here holds what was touched: a node
// comes in with all its edges, and the node at the other end of each comes in without its own.
// An edge is thus here when either end was touched, and once that end was, what the saved graph
// says of the edge counts for nothing any more.
#ifndef ULSP_ANALYSIS_GRAPH_GRAPH_SINK_HPP
#define ULSP_ANALYSIS_GRAPH_GRAPH_SINK_HPP

#include "analysis/graph/saved_graph.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/support/strings.hpp"

#include <graph-lite.h>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace ulsp::analysis::graph {

class GraphSink {
public:
    GraphSink();
    ~GraphSink() = default;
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

    /// Goes on from `saved`, in an empty graph: its nodes keep their ids, and a new one gets
    /// none that was ever used. `functions`: its nodes that are functions, whatever kind it
    /// says they are (OwnerKinds).
    void attach(std::shared_ptr<const SavedGraph> saved, FlatSet<GraphId> functions);
    /// Reads these saved nodes and their edges as one write: whoever asks about a file asks
    /// about all its nodes. Not needed: one that is asked about comes in by itself.
    void bring(std::span<const GraphId> nodes) const;

    /// One past the largest node id this graph issued (what a cache saves).
    GraphId node_end() const noexcept { return node_end_; }

    std::size_t node_count() const noexcept;
    std::size_t edge_count() const noexcept;

    /// Read access for traversal queries; the sink stays the only writer.
    const graph_lite_graph* raw() const noexcept { return graph_.get(); }

private:
    struct Destroy {
        void operator()(graph_lite_graph* g) const noexcept { graph_lite_graph_destroy(g); }

        void operator()(graph_lite_batch* b) const noexcept { graph_lite_batch_destroy(b); }
    };

    using Batch = std::unique_ptr<graph_lite_batch, Destroy>;

    /// How much of a saved node is in the graph.
    enum class Here : std::uint8_t { nothing, node, edges };

    static Batch make_batch();
    void apply(const Batch& batch) const;

    bool is_here(GraphId node, Here part) const noexcept {
        return node >= here_.size() || here_[node] >= part;
    }

    /// Adds the saved node, without its edges, to `batch` unless it is here.
    void bring_alone(GraphId node, const Batch& batch) const;

    void bring(GraphId node) const {
        if (!is_here(node, Here::edges)) {
            bring(std::span(&node, 1));
        }
    }

    std::unique_ptr<graph_lite_graph, Destroy> graph_;
    std::shared_ptr<const SavedGraph> saved_;
    FlatSet<GraphId> functions_;
    // What is read of the saved graph changes no answer: a reader reads it too.
    /// By id, as far as the saved graph's go.
    mutable std::vector<Here> here_;
    /// Of the saved graph, those not here.
    mutable std::size_t nodes_elsewhere_ = 0;
    mutable std::size_t edges_elsewhere_ = 0;
    GraphId node_end_ = 1;
    bool in_file_ = false;
};

} // namespace ulsp::analysis::graph

#endif // ULSP_ANALYSIS_GRAPH_GRAPH_SINK_HPP
