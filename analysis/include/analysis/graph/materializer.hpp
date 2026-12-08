// Facts and resolved edges -> graph-lite nodes and edges, incrementally.
//
// Nodes: one per file, one per definition. A file's new facts are diffed
// against its previous ones by symbol key (ADR 0009, no range): a kept key
// keeps its node id, so moving a function 40 lines changes nothing in the
// graph. Only vanished keys are removed and only new keys are added.
//
// Edges: a file owns its out-edges (the source is always one of its nodes).
// sync_edges diffs the file's new edge list against what it owns: unchanged
// edges keep their ids, so re-resolving a dependent that resolves the same
// way writes nothing.
//
// Deletion never orphans: before a node is removed, every edge touching it is
// dropped from its owner's bookkeeping (graph-lite cascades the edges
// themselves), and owners in other files are reported by take_cut_owners()
// so they re-resolve — possibly to another target, possibly to parked.
#ifndef ULSP_ANALYSIS_GRAPH_MATERIALIZER_HPP
#define ULSP_ANALYSIS_GRAPH_MATERIALIZER_HPP

#include "analysis/graph/graph_sink.hpp"
#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"
#include "engine/core/hash.hpp"

#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::graph {

struct MaterializeStats {
    std::uint64_t nodes_added = 0;
    std::uint64_t nodes_removed = 0;
    std::uint64_t nodes_kept = 0;
    std::uint64_t edges_added = 0;
    std::uint64_t edges_removed = 0;
};

class Materializer {
public:
    explicit Materializer(GraphSink& sink) : sink_(sink) {}

    /// Diffs `facts` against the file's previous facts by symbol key.
    void sync_nodes(resolve::FileId file, std::string_view path, const extract::FileFacts& facts);
    void remove_file(resolve::FileId file);
    /// Replaces the file's out-edges; every target must have its nodes synced.
    void sync_edges(resolve::FileId file, std::span<const resolve::ResolvedEdge> edges);

    /// Warm start: records nodes that already exist in the sink's graph
    /// (loaded from a cache) for `file`, writing nothing.
    void restore_nodes(resolve::FileId file, std::string_view path, const extract::FileFacts& facts,
                       GraphId file_node, std::span<const GraphId> def_nodes);
    /// Warm start: records `file`'s existing out-edges, `ids[i]` being the
    /// graph edge of `edges[i]` (as edge_ids() returned). Every target's nodes
    /// must be restored first.
    void restore_edges(resolve::FileId file, std::span<const resolve::ResolvedEdge> edges,
                       std::span<const GraphId> ids);
    /// The graph edge of each of `edges` (the file's current out-edges, as
    /// last synced): what a cache persists for restore_edges.
    std::vector<GraphId> edge_ids(resolve::FileId file,
                                  std::span<const resolve::ResolvedEdge> edges) const;

    /// Files whose out-edges were cut by a node removal since the last call.
    std::vector<resolve::FileId> take_cut_owners();

    /// Throws InvariantError for a file or definition with no node.
    GraphId node(resolve::SymRef ref) const;
    /// The (file, def) a node stands for; nullopt for an id not issued here.
    std::optional<resolve::SymRef> symbol_of(GraphId node) const;

    const MaterializeStats& stats() const noexcept { return stats_; }

private:
    struct EdgeKey {
        GraphId from = 0;
        GraphId to = 0;
        EdgeKind kind = EdgeKind::contains;
        Provenance provenance = Provenance::resolved;
        std::uint32_t candidates = 0;

        friend bool operator==(const EdgeKey&, const EdgeKey&) = default;
    };

    struct EdgeKeyHash {
        using is_avalanching = void;
        std::uint64_t operator()(const EdgeKey& k) const noexcept;
    };

    struct KeyHash {
        using is_avalanching = void;

        std::uint64_t operator()(core::Hash128 h) const noexcept { return h.low; }
    };

    struct FileNodes {
        GraphId file = 0;
        std::vector<GraphId> defs;
        ankerl::unordered_dense::map<core::Hash128, GraphId, KeyHash> by_key;
        ankerl::unordered_dense::map<EdgeKey, GraphId, EdgeKeyHash> edges;
    };

    EdgeKey key_of(const FileNodes& fn, const resolve::ResolvedEdge& e) const;
    void drop_incident(GraphId node, resolve::FileId current);
    void remove_node(GraphId node, resolve::FileId current);

    GraphSink& sink_;
    std::vector<FileNodes> files_;
    FlatMap<GraphId, resolve::SymRef> owner_;
    FlatMap<GraphId, std::pair<resolve::FileId, EdgeKey>> edge_owner_;
    FlatSet<resolve::FileId> cut_;
    MaterializeStats stats_;
};

} // namespace ulsp::analysis::graph

#endif // ULSP_ANALYSIS_GRAPH_MATERIALIZER_HPP
