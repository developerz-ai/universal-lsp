// Facts and resolved edges -> graph-lite nodes and edges, incrementally.
//
// Nodes: one per file, one per definition. A file's new facts are diffed
// against its previous ones by symbol key (ADR 0009, no range): a kept key
// keeps its node id, so moving a function 40 lines changes nothing in the
// graph. Only vanished keys are removed and only new keys are added.
//
// Edges: a file owns its out-edges (the source is always one of its nodes).
// sync_edges diffs the file's new edge list against what it owns — the
// out-edges of its nodes, read from the graph, never kept a second time here:
// unchanged edges keep their ids, so re-resolving a dependent that resolves the
// same way writes nothing.
//
// Deletion never orphans: graph-lite cascades a removed node's edges, and the
// owners in other files of edges into it are reported by take_cut_owners() so
// they re-resolve — possibly to another target, possibly to parked.
#ifndef ULSP_ANALYSIS_GRAPH_MATERIALIZER_HPP
#define ULSP_ANALYSIS_GRAPH_MATERIALIZER_HPP

#include "analysis/graph/graph_sink.hpp"
#include "analysis/graph/owner_kinds.hpp"
#include "analysis/graph/saved_graph.hpp"
#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"
#include "engine/core/hash.hpp"

#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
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
    /// Returns the kept definitions that took another row, and who points at them.
    resolve::MovedRows sync_nodes(resolve::FileId file, std::string_view path,
                                  const extract::FileFacts& facts);
    void remove_file(resolve::FileId file);
    /// Replaces the file's out-edges; every target must have its nodes synced.
    void sync_edges(resolve::FileId file, std::span<const resolve::ResolvedEdge> edges);

    /// Warm start into an empty sink: goes on from the graph a cache saved. Its files' nodes
    /// and edges are read when a change comes by them.
    void attach(std::shared_ptr<const SavedGraph> saved);

    /// Before that: `file` of the saved graph holds `facts`, where OwnerKinds asks for them.
    void know_owners(resolve::FileId file, const extract::FileFacts& facts) {
        owners_.replace(file, &facts);
    }

    /// Gives every C++ out-of-line definition whose owner proved to be another
    /// kind than its node says a node of the right kind. A node is never
    /// retagged: the new one has a new id, its edges are cut, and the files
    /// that own them are in take_cut_owners().
    void settle_kinds();

    /// Files whose out-edges were cut by a node removal since the last call.
    std::vector<resolve::FileId> take_cut_owners();

    /// Throws InvariantError for a file or definition with no node.
    GraphId node(resolve::SymRef ref) const;
    /// Every node of a live file: its own, then one for each definition.
    std::vector<GraphId> nodes(resolve::FileId file) const;
    /// The (file, def) a node stands for; nullopt for an id not issued here.
    std::optional<resolve::SymRef> symbol_of(GraphId node) const;

    const MaterializeStats& stats() const noexcept { return stats_; }

private:
    /// Of a node of the saved graph that nothing changed: the saved graph says what it is.
    static constexpr resolve::SymRef kAsSaved{.file = resolve::kNoFile, .def = 0};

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
        /// Each definition's symbol key hash, in defs order. Not a map of
        /// key to node: every file holds one, and only a file being synced
        /// looks a key up (sync_nodes builds the map for that one diff).
        std::vector<core::Hash128> keys;
    };

    /// What is kept of `file`, a saved one's read first.
    FileNodes& nodes_of(resolve::FileId file);

    /// `file` is a saved one, and nothing of it was asked for yet.
    bool unread(resolve::FileId file) const noexcept { return file < read_.size() && !read_[file]; }

    EdgeKey key_of(const FileNodes& fn, const resolve::ResolvedEdge& e) const;
    /// The edges `fn` owns now: the out-edges of its nodes, by key.
    ankerl::unordered_dense::map<EdgeKey, GraphId, EdgeKeyHash> owned(const FileNodes& fn) const;
    void drop_incident(GraphId node, resolve::FileId current);
    void remove_node(GraphId node, resolve::FileId current);

    resolve::MovedRows moved_rows(resolve::FileId file, std::span<const GraphId> before) const;
    NodeKind kind_of(const extract::FileFacts& facts, std::uint32_t def) const;
    void own(GraphId node, resolve::SymRef ref);

    GraphSink& sink_;
    OwnerKinds owners_;
    std::shared_ptr<const SavedGraph> saved_;
    /// By saved file: files_ has it.
    std::vector<bool> read_;
    std::vector<FileNodes> files_;
    /// What each node stands for, by id: ids are small and never reused, and a hash table
    /// of them took four times the bytes. No file: no node of that id now, or kAsSaved.
    std::vector<resolve::SymRef> owner_;
    FlatSet<resolve::FileId> cut_;
    MaterializeStats stats_;
};

} // namespace ulsp::analysis::graph

#endif // ULSP_ANALYSIS_GRAPH_MATERIALIZER_HPP
