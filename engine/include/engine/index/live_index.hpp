// The committer's mutable state for one workspace: the code graph (resolver
// + materializer + graph-lite via GraphSink), PageRank, and the read model
// every snapshot shares. Mutated only on the workspace's committer strand;
// `publish` wraps the current read model in an IndexSnapshot in O(1).
//
// Two states. *Adopted*: a warm start's read model from the cache — answers
// come straight from it; the graph and the resolutions are not even decoded.
// *Live*: a CodeGraph in this process. The first `apply` of an adopted index
// restores the CodeGraph from the cached graph and resolutions (no parsing,
// no resolving), then integrates incrementally from there on. A commit
// updates the read model in O(change) (ReadModel::apply).
#ifndef ULSP_ENGINE_INDEX_LIVE_INDEX_HPP
#define ULSP_ENGINE_INDEX_LIVE_INDEX_HPP

#include "analysis/graph/code_graph.hpp"
#include "analysis/rank/pagerank_job.hpp"
#include "engine/index/index_snapshot.hpp"

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::indexer {

/// Owns a graph-lite graph loaded from disk.
struct GraphDestroy {
    void operator()(graph_lite_graph* g) const noexcept { graph_lite_graph_destroy(g); }
};

using OwnedGraph = std::unique_ptr<graph_lite_graph, GraphDestroy>;

/// Loads the cached graph on demand: only an index that goes live pays.
/// Throws cache::CacheRejected when the graph file is unusable.
using GraphLoader = std::function<OwnedGraph()>;

/// One source record's last resolution as the cache keeps it, so a warm
/// start re-resolves only what changed. FileIds inside are ordinals among the
/// checkpoint's source records (path order, configs skipped).
struct PersistedResolution {
    analysis::resolve::FileResolution resolution;
    /// The graph edge of each resolved edge (Materializer::edge_ids).
    std::vector<std::uint64_t> edge_ids;

    friend bool operator==(const PersistedResolution&, const PersistedResolution&) = default;
};

/// Decodes the persisted resolutions on demand. Empty: none were saved.
using ResolutionLoader = std::function<std::vector<PersistedResolution>()>;

struct ApplyStats {
    std::size_t upserted = 0;
    std::size_t removed = 0;
    /// The whole graph was (re)built from records this apply.
    bool materialized = false;
    /// The committer went live from the cache's resolutions, resolving nothing.
    bool restored = false;
    /// Files whose references were (re-)resolved this apply.
    std::uint64_t files_resolved = 0;
    /// Files whose read-model entry (rows, nodes or out-edges) was rewritten.
    std::size_t files_republished = 0;
    /// The read model was compacted (tombstones dropped) this apply.
    bool compacted = false;
    /// Config documents that did not parse, cache parts that could not be
    /// used (logged by the caller).
    std::vector<std::string> problems;
};

class LiveIndex {
public:
    /// Compacts the read model once this share of it is tombstones.
    static constexpr double compact_at = 0.25;

    /// `root`: the workspace's absolute path (the resolver reads absolute
    /// paths out of compile_commands.json).
    explicit LiveIndex(std::string root);

    /// Warm start: the cache's read model, and loaders for its graph and,
    /// when saved, every source record's resolution (path order).
    void adopt(std::shared_ptr<const ReadModel> model, GraphLoader graph,
               ResolutionLoader resolutions);

    /// Goes live now (restore or materialize) instead of at the first apply:
    /// what a daemon runs in the background after a warm start, so the first
    /// save after it is as fast as every other. No-op when live.
    ApplyStats prepare();

    /// Integrates changed files (records without node ids yet) and removed
    /// paths. Throws InvariantError for removing a path it does not hold.
    ApplyStats apply(const std::vector<std::shared_ptr<FileRecord>>& upserts,
                     const std::vector<std::string>& removals);

    /// O(1): the current read model under `status`. `previous`: the
    /// snapshot this one follows (its name index is reused), or null.
    SnapshotPtr publish(const IndexStatus& status, const IndexSnapshot* previous) const;

    std::span<const RecordPtr> records() const noexcept { return model_->records; }

    bool holds(std::string_view path) const { return model_->file_index(path).has_value(); }

    const std::shared_ptr<const ReadModel>& model() const noexcept { return model_; }

    /// True once a CodeGraph was built in this process.
    bool live() const noexcept { return code_graph_ != nullptr; }

    /// The live graph; null while adopted.
    const graph_lite_graph* graph() const noexcept;

    /// The cached graph's loader while adopted (null once live).
    const GraphLoader& graph_loader() const noexcept { return graph_loader_; }

    /// Changes to the graph since it was built, restored or last saved.
    bool graph_dirty() const noexcept;
    void graph_saved() noexcept;

    /// Facts already held for `key` by some record, else null. Safe to call
    /// concurrently while nothing mutates this index.
    std::shared_ptr<const Extracted> find(const analysis::extract::FactsKey& key) const;

    /// Calls `fn` with every source record's resolution, path order — one at a
    /// time, so a checkpoint never holds them all: what a checkpoint saves.
    void for_each_resolution(const std::function<void(const PersistedResolution&)>& fn) const;

private:
    struct KeyEntry {
        std::shared_ptr<const Extracted> extracted;
        std::size_t users = 0;
    };

    void track(const RecordPtr& record);
    void untrack(const RecordPtr& record);
    /// Builds the CodeGraph for the current records: restored from the
    /// adopted graph and resolutions when they fit, else materialized.
    void go_live(ApplyStats& stats);
    bool restore(ApplyStats& stats);
    void materialize(ApplyStats& stats);
    void feed(const FileRecord& record, ApplyStats& stats);
    /// The graph's id for a source path; throws InvariantError if it is not fed.
    analysis::resolve::FileId file_of(const std::string& path) const;
    RecordPtr with_nodes(const FileRecord& record) const;
    /// Every out-edge of a resolver file, in graph-lite ids.
    std::vector<GraphEdge> edges_of(analysis::resolve::FileId file) const;
    std::uint64_t graph_changes() const noexcept;

    std::string root_;
    std::shared_ptr<const ReadModel> model_;
    std::unordered_map<analysis::extract::FactsKey, KeyEntry, analysis::extract::FactsKeyHash>
        by_key_;
    GraphLoader graph_loader_;
    ResolutionLoader adopted_resolutions_;
    std::unique_ptr<analysis::graph::CodeGraph> code_graph_;
    analysis::rank::PageRankJob rank_;
    std::uint64_t saved_changes_ = 0;
    bool graph_rebuilt_ = true;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_LIVE_INDEX_HPP
