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

#include "analysis/graph/vocabulary.hpp"
#include "engine/core/cow_array.hpp"

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace ulsp::indexer {

inline constexpr std::uint32_t kNoIndex = std::numeric_limits<std::uint32_t>::max();

/// No padding: the cache writes these as bytes (12 per edge).
struct QueryEdge {
    std::uint32_t node = 0; // the other end, dense
    /// Candidate count of a `*_candidate` edge (ADR 0010 caps it at 32); 0 on a certain edge.
    std::uint16_t candidates = 0;
    analysis::graph::EdgeKind kind = analysis::graph::EdgeKind::calls;
    analysis::graph::Provenance provenance = analysis::graph::Provenance::resolved;

    friend bool operator==(const QueryEdge&, const QueryEdge&) = default;
};

// The cache maps edge arrays as they lie (cache::adopt_view): this size is
// the VIEW's bytes per edge and direction.
static_assert(sizeof(QueryEdge) == 8);

/// What a dense node stands for: a file (row == kNoIndex) or a symbol row.
/// Both kNoIndex: a tombstone.
struct NodeRef {
    std::uint32_t file = kNoIndex;
    std::uint32_t row = kNoIndex;
};

/// Immutable edges of one block, owned or aliasing a mapped cache section.
struct EdgeBlock {
    std::vector<QueryEdge> owned;
    std::span<const QueryEdge> edges;
    std::shared_ptr<const void> keep;
};

class QueryGraph {
public:
    /// Where a node's edges are: `size` edges at `offset` of block `block`.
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

    const NodeRef& ref(std::uint32_t node) const { return refs_.at(node); }

    std::span<const QueryEdge> out(std::uint32_t node) const { return edges(out_.at(node)); }

    std::span<const QueryEdge> in(std::uint32_t node) const { return edges(in_.at(node)); }

    // ---- mutation (ReadModel, on the committer)

    /// The dense index of node `id`, appending a slot when it has none.
    std::uint32_t place(std::uint64_t id, NodeRef ref);

    void set_ref(std::uint32_t node, NodeRef ref) { refs_.set(node, ref); }

    /// Tombstones a node; its edges must have been rewired away already.
    void remove(std::uint32_t node);
    /// Adds a block of edges (null: reserved, filled by set_block before
    /// publishing); returns its index for set_out / set_in.
    std::uint32_t add_block(std::shared_ptr<const EdgeBlock> block);

    void set_block(std::uint32_t index, std::shared_ptr<const EdgeBlock> block) {
        blocks_.at(index) = std::move(block);
    }

    void set_out(std::uint32_t node, Adj adj);
    void set_in(std::uint32_t node, Adj adj);

    const Adj& out_adj(std::uint32_t node) const { return out_.at(node); }

    const Adj& in_adj(std::uint32_t node) const { return in_.at(node); }

    /// Edges referenced by no node any more: what compaction would reclaim.
    std::size_t garbage_edges() const noexcept { return garbage_; }

    // ---- persistence (engine/cache)

    struct Columns {
        /// Adopted already (a cache stores them per copy-on-write segment).
        core::CowArray<std::uint64_t> ids;
        core::CowArray<NodeRef> refs;
        std::span<const Adj> out;
        std::span<const Adj> in;
        /// Every out-edge, then every in-edge: block 0 and block 1.
        std::span<const QueryEdge> out_edges;
        std::span<const QueryEdge> in_edges;
    };

    /// Zero-copy over persisted columns (`keep` keeps them alive). Throws
    /// InvariantError when an adjacency points outside its block.
    static QueryGraph adopt(const Columns& columns, const std::shared_ptr<const void>& keep);

    /// The graph with its edges gathered into two blocks (out, in): what a
    /// cache writes. `fn(ids, refs, out, in, out_edges, in_edges)`.
    struct Flat {
        std::vector<Adj> out;
        std::vector<Adj> in;
        std::vector<QueryEdge> out_edges;
        std::vector<QueryEdge> in_edges;
    };

    Flat flatten() const;

    const core::CowArray<std::uint64_t>& ids() const noexcept { return ids_; }

    const core::CowArray<NodeRef>& refs() const noexcept { return refs_; }

private:
    std::span<const QueryEdge> edges(const Adj& a) const {
        return a.size == 0 ? std::span<const QueryEdge>{}
                           : blocks_[a.block]->edges.subspan(a.offset, a.size);
    }

    void account(const Adj& before, const Adj& after, bool out);

    core::CowArray<std::uint64_t> ids_;
    core::CowArray<NodeRef> refs_;
    /// Graph-lite id -> dense index (kNoIndex): ids are small and never reused.
    core::CowArray<std::uint32_t> dense_of_;
    core::CowArray<Adj> out_;
    core::CowArray<Adj> in_;
    std::vector<std::shared_ptr<const EdgeBlock>> blocks_;
    std::size_t live_ = 0;
    std::size_t edges_ = 0;
    std::size_t garbage_ = 0;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_QUERY_GRAPH_HPP
