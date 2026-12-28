// The committer's mutable state for one workspace: the code graph (resolver
// + materializer + graph-lite via GraphSink), PageRank, and the read model
// every snapshot shares. Mutated only on the workspace's committer strand;
// `publish` wraps the current read model in an IndexSnapshot in O(1).
//
// Two states. *Adopted*: a warm start's read model from the cache — answers
// come straight from it; the resolutions are not even opened. *Live*: a
// CodeGraph in this process. The first `apply` of an adopted index attaches a
// CodeGraph to the read model and the cached resolutions (SavedIndex): it
// parses, resolves and builds nothing, and reads a file, a name or a node of
// them when a change comes by it. A commit updates the read model in O(change)
// (ReadModel::apply).
#ifndef ULSP_ENGINE_INDEX_LIVE_INDEX_HPP
#define ULSP_ENGINE_INDEX_LIVE_INDEX_HPP

#include "analysis/graph/code_graph.hpp"
#include "analysis/rank/pagerank_job.hpp"
#include "engine/cache/resolve_codec.hpp"
#include "engine/index/index_snapshot.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

/// Opens the persisted resolutions of the source records (FileIds are ordinals among them, in
/// path order). Empty: none saved.
using ResolutionLoader = std::function<std::shared_ptr<const cache::StoredResolutions>()>;

struct ApplyStats {
    std::size_t upserted = 0;
    std::size_t removed = 0;
    /// The whole graph was (re)built from records this apply.
    bool materialized = false;
    /// The committer went live from the cache's resolutions, resolving nothing.
    bool restored = false;
    /// Files whose references were (re-)resolved this apply.
    std::uint64_t files_resolved = 0;
    /// Source files still using the checkpoint's resolutions after the last nonempty apply.
    /// A no-op has no reuse to report; it does not replace an earlier batch's count.
    std::size_t resolutions_reused = 0;
    /// File entries written or removed in the read model, including discarded work on retry.
    std::size_t files_republished = 0;
    /// The read model was compacted (tombstones dropped) this apply.
    bool compacted = false;
    /// Why the adopted resolutions could not be used; empty without a fallback.
    std::string resolution_fallback = {};

    struct Problem {
        std::string what;
        /// The path of a config document that did not parse; empty for any other.
        std::string config = {};
    };

    /// Config documents that did not parse, cache parts that could not be
    /// used (logged by the caller).
    std::vector<Problem> problems;

    ApplyStats& operator+=(ApplyStats&& later) {
        if (later.upserted != 0 || later.removed != 0 || later.restored || later.materialized) {
            resolutions_reused = later.resolutions_reused;
        }
        upserted += later.upserted;
        removed += later.removed;
        materialized = materialized || later.materialized;
        restored = restored || later.restored;
        files_resolved += later.files_resolved;
        files_republished += later.files_republished;
        compacted = compacted || later.compacted;
        if (resolution_fallback.empty()) {
            resolution_fallback = std::move(later.resolution_fallback);
        }
        std::ranges::move(later.problems, std::back_inserter(problems));
        return *this;
    }

    /// The document at `path` was read again, or is gone: what was wrong with it is past.
    void read_again(std::string_view path) {
        std::erase_if(problems, [&](const Problem& p) { return p.config == path; });
    }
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

    /// Goes live now (attach or materialize) instead of at the first apply:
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

    /// Every source record's resolution as a checkpoint writes it (the RESOLVE section), those
    /// the cache holds copied from there. Some at a time, so a commit does not wait for the
    /// last. Of the index as it is here: void once a commit was applied.
    class Resolutions {
    public:
        explicit Resolutions(const LiveIndex& live);

        /// Encodes the next `files` of them, and keeps those between; false when none are left.
        bool encode(const LiveIndex& live, std::size_t files);

        /// The section, once all are encoded. Any thread.
        std::string finish() { return encoder_.finish(); }

    private:
        /// Fills the ids, and has an encoder that begins with what the cache holds of them.
        cache::ResolutionEncoder begin(const LiveIndex& live);

        /// The graph's file ids in path order, and each id's place in that.
        std::vector<analysis::resolve::FileId> ids_;
        std::vector<analysis::resolve::FileId> ordinal_;
        cache::ResolutionEncoder encoder_;
        std::size_t next_ = 0;
    };

private:
    void apply_changes(const std::vector<std::shared_ptr<FileRecord>>& upserts,
                       const std::vector<std::string>& removals, ApplyStats& stats);
    /// Back to `model` alone, the one before a change of the graph threw part way.
    void drop_graph(std::shared_ptr<const ReadModel> model);
    /// Makes the CodeGraph for the current records: over the adopted read model
    /// and resolutions when they fit, else materialized.
    void go_live(ApplyStats& stats, const std::stop_token& stop);
    bool attach(ApplyStats& stats, const std::stop_token& stop);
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
    /// Those the CodeGraph goes on from; null when it was built from the records.
    std::shared_ptr<const cache::StoredResolutions> stored_;
    std::unique_ptr<analysis::graph::CodeGraph> code_graph_;
    analysis::rank::PageRankJob rank_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_LIVE_INDEX_HPP
