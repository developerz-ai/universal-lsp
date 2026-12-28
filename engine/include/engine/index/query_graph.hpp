// The read model's topology: dense node indices over graph-lite node ids,
// both edge directions, each node mapped back to its file and symbol row.
// Readers traverse it without touching the committer's graph.
//
// Versioned by structural sharing, never rebuilt per commit: every column is
// a core::CowArray, and a node's edges are a slice of an immutable edge block
// (one block per file and direction, shared by every version that did not
// change that file). A node keeps its dense index for as long as it lives;
// a removed node is a tombstone (`live() == false`, no edges) until the read
// model is compacted. Mutated only through ReadModel, on the committer.
#ifndef ULSP_ENGINE_INDEX_QUERY_GRAPH_HPP
#define ULSP_ENGINE_INDEX_QUERY_GRAPH_HPP

#include "engine/core/cow_array.hpp"
#include "engine/index/candidate_sets.hpp"
#include "engine/index/query_edge.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ulsp::indexer {

inline constexpr std::uint32_t kNoIndex = std::numeric_limits<std::uint32_t>::max();

/// What a dense node stands for: a file (row == kNoIndex) or a symbol row.
/// Both kNoIndex: a tombstone.
struct NodeRef {
    std::uint32_t file = kNoIndex;
    std::uint32_t row = kNoIndex;
};

/// Immutable edges of one block, owned or aliasing a mapped cache section.
struct EdgeBlock {
    std::vector<QueryEdge> owned;
    EdgeRecords records;
    std::shared_ptr<const void> keep;
};

class QueryGraph {
public:
    /// Where a node's edges are: `size` records at `offset` of block `block`, one an
    /// edge but for those of a checkpoint's blocks that name a candidate set.
    struct Adj {
        std::uint32_t block = 0;
        std::uint32_t offset = 0;
        std::uint32_t size = 0;
    };

    /// Dense slots, tombstones included: iterate with `live()`.
    std::size_t size() const noexcept { return ids_.size(); }

    std::size_t live_count() const noexcept { return live_; }

    /// Out-edges of live nodes.
    std::size_t edge_count() const noexcept { return edges_; }

    std::optional<std::uint32_t> dense(std::uint64_t id) const;

    /// The graph-lite node id; 0 for a tombstone.
    std::uint64_t id(std::uint32_t node) const { return ids_.at(node); }

    bool live(std::uint32_t node) const { return ids_.at(node) != 0; }

    NodeRef ref(std::uint32_t node) const {
        const std::uint32_t what = stands_for_.at(node);
        if (what == kNoIndex) {
            return {};
        }
        return (what & file_bit) != 0 ? NodeRef{.file = what & ~file_bit}
                                      : NodeRef{.file = row_file_.at(what), .row = what};
    }

    /// The file of each symbol row.
    const core::CowArray<std::uint32_t>& row_file() const noexcept { return row_file_; }

    QueryEdges out(std::uint32_t node) const { return edges(out_adj(node), out_side); }

    QueryEdges in(std::uint32_t node) const { return edges(in_adj(node), in_side); }

    /// The first `most` of out() or in() that are `wanted`. To put thousands of guesses in order
    /// takes most of the time of either, and for a few of them no more than one look at each.
    std::vector<QueryEdge> first(std::uint32_t node, EdgeSide side, std::size_t most,
                                 const std::function<bool(const QueryEdge&)>& wanted) const;

    /// out() / in() without what the candidate sets stand for: every certain edge, and few
    /// others. A pass over a whole graph does not put back the millions of guesses.
    EdgeRecords out_beside_sets(std::uint32_t node) const { return beside_sets(out_adj(node)); }

    EdgeRecords in_beside_sets(std::uint32_t node) const { return beside_sets(in_adj(node)); }

    /// `node`, then the other declarations and the definition of the C/C++
    /// function it stands for (`defines` edges): one symbol, several nodes.
    std::vector<std::uint32_t> entity(std::uint32_t node) const;
    /// The one node of entity(node) that stands for all: its definition.
    std::uint32_t canonical(std::uint32_t node) const;
    /// canonical() of every node, for a pass over the graph: one call reads all
    /// in-edges of its node.
    std::vector<std::uint32_t> canonicals() const;
    /// in() / out() of the whole entity without its `defines` edges, and one
    /// edge, the surest, where the other end has several of a kind.
    std::vector<QueryEdge> entity_in(std::uint32_t node) const;
    std::vector<QueryEdge> entity_out(std::uint32_t node) const;
    /// entity_in() for a walk, which comes by one candidate set from many nodes: what the
    /// sets stand for is left out, and `sets` gains them. Their edges cost their size each
    /// time they are put back, so a walk puts back each once (index/callers.hpp).
    std::vector<QueryEdge> entity_in(std::uint32_t node, std::vector<std::uint32_t>& sets) const;

    /// The edges of `kind` into and out of the whole entity, of a kind that no candidate has
    /// (`overrides`): asked of every node a walk comes by, so no set is put back to look for one.
    std::vector<QueryEdge> entity_in(std::uint32_t node, analysis::graph::EdgeKind kind) const;
    std::vector<QueryEdge> entity_out(std::uint32_t node, analysis::graph::EdgeKind kind) const;

    /// The candidate sets that entity_in() can name are [0, that).
    std::size_t set_count() const noexcept { return sets_.size(); }

    /// The kind of every edge of `set`.
    analysis::graph::EdgeKind set_kind(std::uint32_t set) const {
        return sets_.members[in_side][sets_.rows[set].first[in_side]].kind;
    }

    /// Adds the in-edges `set` stands for to `edges`: the same at each node that names it.
    void put_back_in(std::uint32_t set, std::vector<QueryEdge>& edges) const {
        sets_.append(set, in_side, edges);
    }

    /// out(), and from a declaration on to its definition: what a path follows.
    std::vector<QueryEdge> steps(std::uint32_t node) const;

    // ---- mutation (ReadModel, on the committer)

    /// The dense index of node `id`, appending a slot when it has none.
    std::uint32_t place(std::uint64_t id, NodeRef ref);

    void set_ref(std::uint32_t node, NodeRef ref);

    /// Tombstones a node; its edges must have been rewired away already.
    void remove(std::uint32_t node);
    /// Adds a block of edges (null: reserved, filled by set_block before
    /// publishing); returns its index for set_out / set_in.
    std::uint32_t add_block(std::shared_ptr<const EdgeBlock> block);

    void set_block(std::uint32_t index, std::shared_ptr<const EdgeBlock> block) {
        blocks_.at(index) = std::move(block);
    }

    /// `edges`: those at `adj`, whose block may still be on its way.
    void set_out(std::uint32_t node, Adj adj, std::span<const QueryEdge> edges);
    void set_in(std::uint32_t node, Adj adj, std::span<const QueryEdge> edges);

    Adj out_adj(std::uint32_t node) const { return adjacency(out_.at(node), base_out_, node, 0); }

    Adj in_adj(std::uint32_t node) const { return adjacency(in_.at(node), base_in_, node, 1); }

    /// Edges referenced by no node any more: what compaction would reclaim.
    std::size_t garbage_edges() const noexcept { return garbage_; }

    // ---- persistence (engine/cache)

    struct Columns {
        /// Adopted already (a cache stores them per copy-on-write segment).
        core::CowArray<std::uint32_t> ids;
        core::CowArray<std::uint32_t> stands_for;
        core::CowArray<std::uint32_t> row_file;
        std::span<const std::uint32_t> out;
        std::span<const std::uint32_t> in;
        /// By side: block 0 and block 1. A node's edges without candidates in the
        /// graph's order, then the sets it is in, ascending.
        std::array<EdgeRecords, 2> records;
        CandidateSets sets;
    };

    /// Zero-copy over persisted columns (`keep` keeps them alive). Throws
    /// InvariantError when an adjacency points outside its block.
    static QueryGraph adopt(const Columns& columns, const std::shared_ptr<const void>& keep);

    /// The edges as a cache writes them, beside ids(), stands_for() and row_file(): by side, each
    /// node's end among the records, and the records. What adopt() reads back.
    /// `names`: CandidateSetWriter's, one a node.
    struct Packed {
        std::array<std::vector<std::uint32_t>, 2> offsets;
        std::array<std::string, 2> records;
        CandidateSetWriter::Packed sets;
    };

    Packed packed(std::span<const std::uint32_t> names) const;

    const core::CowArray<std::uint32_t>& ids() const noexcept { return ids_; }

    /// What stands_for() has of a node that is a file.
    static constexpr std::uint32_t file_bit = std::uint32_t{1} << 31U;

    /// ref() by node, a number each: a symbol row, or a file and `file_bit`. A row's file is
    /// said once, by row_file().
    const core::CowArray<std::uint32_t>& stands_for() const noexcept { return stands_for_; }

private:
    EdgeRecords records(const Adj& a) const {
        return a.size == 0 ? EdgeRecords{} : blocks_[a.block]->records.subspan(a.offset, a.size);
    }

    EdgeRecords beside_sets(const Adj& a) const;

    QueryEdges edges(const Adj& a, EdgeSide side) const {
        const EdgeRecords all = records(a);
        return all.empty() || all[all.size() - 1].kind != EdgeRecords::names_set
                   ? QueryEdges(all)
                   : QueryEdges(put_back(all, side));
    }

    /// What the checkpoint this graph was adopted from has of `node`, and its candidate sets.
    /// Empty for a node that came later.
    EdgeRecords stored_records(std::uint32_t node, EdgeSide side) const;

    /// The edges `all` stands for, those of its candidate sets where they belong.
    std::vector<QueryEdge> put_back(const EdgeRecords& all, EdgeSide side) const;

    /// The same, those of the sets after the others.
    std::vector<QueryEdge> unsorted(const EdgeRecords& all, EdgeSide side) const;

    /// Leaves the first `most` of `edges`, in the graph's order.
    void sort_first(std::vector<QueryEdge>& edges, std::size_t most) const;

    static Adj adjacency(Adj entry, std::span<const std::uint32_t> base, std::uint32_t node,
                         std::uint32_t block) {
        if (entry.block != kNoIndex) {
            return entry;
        }
        return {block, base[node], base[std::size_t{node} + 1] - base[node]};
    }

    void account(std::size_t before, std::size_t after, bool out);

    /// Whether `node` has a `defines` edge, or once had.
    bool joined(std::uint32_t node) const { return joined_.at(node); }

    void join(std::uint32_t node, std::span<const QueryEdge> edges);

    /// Graph-lite ids: small (dense_of_), so half of what graph-lite gives them; place()
    /// refuses one that does not fit.
    core::CowArray<std::uint32_t> ids_;
    core::CowArray<std::uint32_t> stands_for_; // kNoIndex: a tombstone
    core::CowArray<std::uint32_t> row_file_;
    /// Graph-lite id -> dense index (kNoIndex): ids are small and never reused.
    core::CowArray<std::uint32_t> dense_of_;
    core::CowArray<Adj> out_;
    core::CowArray<Adj> in_;
    /// CSR offsets alias the checkpoint held by blocks_[0] and blocks_[1].
    /// An adjacency with block == kNoIndex still comes from those offsets.
    std::span<const std::uint32_t> base_out_;
    std::span<const std::uint32_t> base_in_;
    /// Of the records in blocks_[0] and blocks_[1], and kept alive by them.
    CandidateSets sets_;
    std::vector<std::shared_ptr<const EdgeBlock>> blocks_;
    /// Nodes with a `defines` edge, C and C++ alone: entity() of any other is the node, and
    /// every step of every walk asks for one.
    std::vector<bool> joined_;
    std::size_t live_ = 0;
    std::size_t edges_ = 0;
    std::size_t garbage_ = 0;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_QUERY_GRAPH_HPP
