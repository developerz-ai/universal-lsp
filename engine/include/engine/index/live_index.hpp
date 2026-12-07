// The committer's mutable state for one workspace: the file records, the
// code graph (resolver + materializer + graph-lite via GraphSink) and
// PageRank. Mutated only on the workspace's committer strand; `publish`
// freezes it into an IndexSnapshot.
//
// Two states. *Adopted*: a warm start's records over a graph loaded from the
// cache — answers come straight from it, no resolution ran in this process.
// *Live*: a CodeGraph built in this process. The first `apply` of an adopted
// index materializes every record into a fresh CodeGraph (no parsing: the
// facts are cached), then integrates incrementally from there on.
#ifndef ULSP_ENGINE_INDEX_LIVE_INDEX_HPP
#define ULSP_ENGINE_INDEX_LIVE_INDEX_HPP

#include "analysis/graph/code_graph.hpp"
#include "analysis/rank/pagerank_job.hpp"
#include "engine/index/index_snapshot.hpp"

#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ulsp::indexer {

/// Owns a graph-lite graph loaded from disk.
struct GraphDestroy {
    void operator()(graph_lite_graph* g) const noexcept { graph_lite_graph_destroy(g); }
};

using OwnedGraph = std::unique_ptr<graph_lite_graph, GraphDestroy>;

using RecordMap = std::map<std::string, RecordPtr, std::less<>>;

struct ApplyStats {
    std::size_t upserted = 0;
    std::size_t removed = 0;
    /// The whole graph was (re)built from records this apply.
    bool materialized = false;
    std::uint64_t files_resolved = 0;
    /// Config documents that did not parse (dropped, logged by the caller).
    std::vector<std::string> problems;
};

class LiveIndex {
public:
    /// `root`: the workspace's absolute path (the resolver reads absolute
    /// paths out of compile_commands.json).
    explicit LiveIndex(std::string root);

    /// Warm start: `records` whose node ids live in `graph`, and their PageRank.
    void adopt(RecordMap records, OwnedGraph graph,
               std::unordered_map<std::uint64_t, float> pagerank);

    /// Integrates changed files (records without node ids yet) and removed
    /// paths. Throws InvariantError for removing a path it does not hold.
    ApplyStats apply(std::vector<std::shared_ptr<FileRecord>> upserts,
                     const std::vector<std::string>& removals);

    SnapshotPtr publish(IndexStatus status) const;

    const RecordMap& records() const noexcept { return records_; }

    /// The graph the records' node ids live in (live or adopted).
    const graph_lite_graph* graph() const noexcept;

    /// True once a CodeGraph was built in this process.
    bool live() const noexcept { return code_graph_ != nullptr; }

    /// Facts already held for `key` by some record, else null. Safe to call
    /// concurrently while nothing mutates this index.
    std::shared_ptr<const Extracted> find(const analysis::extract::FactsKey& key) const;

    float pagerank(std::uint64_t node) const;

private:
    struct KeyEntry {
        std::shared_ptr<const Extracted> extracted;
        std::size_t users = 0;
    };

    void track(const RecordPtr& record);
    void untrack(const RecordPtr& record);
    void materialize(ApplyStats& stats);
    void feed(const FileRecord& record, ApplyStats& stats);
    RecordPtr with_nodes(const FileRecord& record) const;

    std::string root_;
    RecordMap records_;
    std::unordered_map<analysis::extract::FactsKey, KeyEntry, analysis::extract::FactsKeyHash>
        by_key_;
    OwnedGraph adopted_graph_;
    std::unordered_map<std::uint64_t, float> adopted_rank_;
    std::unique_ptr<analysis::graph::CodeGraph> code_graph_;
    analysis::rank::PageRankJob rank_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_LIVE_INDEX_HPP
