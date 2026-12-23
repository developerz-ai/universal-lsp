// The committer's mutable state for one workspace: the code graph (resolver
// + materializer + graph-lite via GraphSink), PageRank, and the read model
// every snapshot shares. Mutated only on the workspace's committer strand;
// `publish` wraps the current read model in an IndexSnapshot in O(1).
//
// Two states. *Adopted*: a warm start's read model from the cache — answers
// come straight from it; the resolutions are not even decoded. *Live*: a
// CodeGraph in this process. The first `apply` of an adopted index restores
// the CodeGraph from the read model's node ids and the cached resolutions —
// no parsing, no resolving, the graph rebuilt in one bulk build rather than
// stored — then integrates incrementally from there on. A commit updates the
// read model in O(change) (ReadModel::apply).
#ifndef ULSP_ENGINE_INDEX_LIVE_INDEX_HPP
#define ULSP_ENGINE_INDEX_LIVE_INDEX_HPP

#include "analysis/graph/code_graph.hpp"
#include "analysis/rank/pagerank_job.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::indexer {

/// Decodes every source record's persisted resolution on demand, path order
/// (FileIds inside are ordinals among the source records). Empty: none saved.
using ResolutionLoader = std::function<std::vector<analysis::resolve::FileResolution>()>;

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
    /// paths out of compile_commands.json). `languages`: the workspace's, which
    /// every snapshot published here carries and keeps alive.
    LiveIndex(std::string root, std::shared_ptr<const analysis::parse::LanguageRegistry> languages);

    /// Warm start: the cache's read model, a loader for every source
    /// record's resolution when they were saved, and the graph's node end
    /// when the cache was taken (node_end()).
    void adopt(std::shared_ptr<const ReadModel> model, ResolutionLoader resolutions,
               std::uint64_t node_end);

    /// Goes live now (restore or materialize) instead of at the first apply:
    /// what a daemon runs in the background after a warm start, so the first
    /// save after it is as fast as every other. No-op when live. Gives up when
    /// `stop` fires (not while it resolves anew): then it is as adopted as before.
    ApplyStats prepare(const std::stop_token& stop = {});

    /// Integrates changed files (records without node ids yet) and removed
    /// paths. Throws InvariantError for removing a path it does not hold.
    /// All or nothing: whatever it throws, the read model is as before and the
    /// half-changed graph is dropped — the next apply builds one anew.
    ApplyStats apply(const std::vector<std::shared_ptr<FileRecord>>& upserts,
                     const std::vector<std::string>& removals);

    /// O(1): the current read model under `status`. `previous`: the
    /// snapshot this one follows (its name index is reused), or null.
    SnapshotPtr publish(const IndexStatus& status, const IndexSnapshot* previous) const;

    const std::shared_ptr<const ReadModel>& model() const noexcept { return model_; }

    /// Recomputes PageRank when many commits, each too small to call for it, have
    /// added up. Reads the whole graph, so no commit waits for it by itself.
    /// Whether it did, in a new read model.
    bool rerank();

    /// Takes `next`, the same answers as `held` in another layout (compacted, or with
    /// a search saved for it), unless a commit has replaced `held`. Whether it did.
    bool replace(const std::shared_ptr<const ReadModel>& held,
                 std::shared_ptr<const ReadModel> next);

    /// The resolutions the cache holds are this read model's: nothing was applied
    /// since `adopt`, so a checkpoint may keep them as they are.
    bool has_cached_resolutions() const noexcept { return adopted_resolutions_ != nullptr; }

    /// True while a CodeGraph built in this process is in use.
    bool live() const noexcept { return code_graph_ != nullptr; }

    /// One past the largest graph node id ever issued: what a checkpoint
    /// saves so a restored graph never issues a node id twice.
    std::uint64_t node_end() const noexcept;

    /// Every source record's resolution, path order (FileIds inside are ordinals
    /// among the source records) — some at a time, so a checkpoint neither holds
    /// them all nor keeps a commit waiting for the last. Of the index as it is
    /// here: void once a commit was applied.
    class Resolutions {
    public:
        explicit Resolutions(const LiveIndex& live);

        /// Hands `fn` the next `files` of them; false when none are left.
        bool read(const LiveIndex& live, std::size_t files,
                  const std::function<void(const analysis::resolve::FileResolution&)>& fn);

    private:
        /// Not live: the cache's own, decoded.
        std::vector<analysis::resolve::FileResolution> cached_;
        /// Live: the graph's file ids in path order, and each id's place in that.
        std::vector<analysis::resolve::FileId> ids_;
        std::vector<analysis::resolve::FileId> ordinal_;
        std::size_t next_ = 0;
    };

private:
    ApplyStats apply_changes(const std::vector<std::shared_ptr<FileRecord>>& upserts,
                             const std::vector<std::string>& removals);
    /// Back to `model` alone, the one before a change of the graph threw part way.
    void drop_graph(std::shared_ptr<const ReadModel> model);
    /// Builds the CodeGraph for the current records: restored from the
    /// adopted resolutions when they fit, else materialized.
    void go_live(ApplyStats& stats, const std::stop_token& stop);
    bool restore(ApplyStats& stats, const std::stop_token& stop);
    void materialize(ApplyStats& stats);
    /// Resolves what is dirty; a file cut short is one of the problems.
    std::vector<analysis::resolve::FileId> settle(ApplyStats& stats);
    void feed(const FileRecord& record, ApplyStats& stats);
    /// The graph's id for a source path; throws InvariantError if it is not fed.
    analysis::resolve::FileId file_of(const std::string& path) const;
    RecordPtr with_nodes(const FileRecord& record, ResolvedTables resolved) const;
    /// Of a file the last settle() resolved, and of no other: the graph may have none.
    ResolvedTables resolved_tables(analysis::resolve::FileId file) const;
    /// Every out-edge of a resolver file, in graph-lite ids.
    std::vector<GraphEdge> edges_of(analysis::resolve::FileId file) const;
    std::string root_;
    std::shared_ptr<const analysis::parse::LanguageRegistry> languages_;
    std::shared_ptr<const ReadModel> model_;
    ResolutionLoader adopted_resolutions_;
    std::uint64_t adopted_node_end_ = 1;
    std::unique_ptr<analysis::graph::CodeGraph> code_graph_;
    analysis::rank::PageRankJob rank_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_LIVE_INDEX_HPP
