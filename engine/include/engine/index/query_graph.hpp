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
#include "engine/index/query_edge.hpp"

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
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
    QueryEdges edges;
    std::shared_ptr<const void> keep;
    std::unique_ptr<const PackedQueryEdges> packed;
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

    NodeRef ref(std::uint32_t node) const { return {ref_files_.at(node), ref_rows_.at(node)}; }

    QueryEdges out(std::uint32_t node) const { return edges(out_adj(node)); }

    QueryEdges in(std::uint32_t node) const { return edges(in_adj(node)); }

    // ---- mutation (ReadModel, on the committer)

    /// The dense index of node `id`, appending a slot when it has none.
    std::uint32_t place(std::uint64_t id, NodeRef ref);

    void set_ref(std::uint32_t node, NodeRef ref) {
        ref_files_.set(node, ref.file);
        ref_rows_.set(node, ref.row);
    }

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

    Adj out_adj(std::uint32_t node) const { return adjacency(out_.at(node), base_out_, node, 0); }

    Adj in_adj(std::uint32_t node) const { return adjacency(in_.at(node), base_in_, node, 1); }

    /// Edges referenced by no node any more: what compaction would reclaim.
    std::size_t garbage_edges() const noexcept { return garbage_; }

    // ---- persistence (engine/cache)

    struct Columns {
        /// Adopted already (a cache stores them per copy-on-write segment).
        core::PackedCowArray<std::uint64_t> ids;
        core::PackedCowArray<std::uint32_t> ref_files;
        core::PackedCowArray<std::uint32_t> ref_rows;
        core::PackedScalarColumn out;
        core::PackedScalarColumn in;
        /// Every out-edge, then every in-edge: block 0 and block 1.
        PackedQueryEdges out_edges;
        PackedQueryEdges in_edges;
    };

    /// Zero-copy over persisted columns (`keep` keeps them alive). Throws
    /// InvariantError when an adjacency points outside its block.
    static QueryGraph adopt(const Columns& columns, const std::shared_ptr<const void>& keep);

    /// The graph with its edges gathered into two blocks (out, in): what a
    /// cache writes.
    struct Flat {
        std::vector<std::uint32_t> out;
        std::vector<std::uint32_t> in;
        std::vector<QueryEdge> out_edges;
        std::vector<QueryEdge> in_edges;
    };

    Flat flatten() const;

    const core::PackedCowArray<std::uint64_t>& ids() const noexcept { return ids_; }

    const core::PackedCowArray<std::uint32_t>& ref_files() const noexcept { return ref_files_; }

    const core::PackedCowArray<std::uint32_t>& ref_rows() const noexcept { return ref_rows_; }

private:
    QueryEdges edges(const Adj& a) const {
        return a.size == 0 ? QueryEdges{} : blocks_[a.block]->edges.subspan(a.offset, a.size);
    }

    static Adj adjacency(Adj entry, const core::PackedScalarColumn& base, std::uint32_t node,
                         std::uint32_t block) {
        if (entry.block != kNoIndex) {
            return entry;
        }
        const auto offset = static_cast<std::uint32_t>(base[node]);
        return {block, offset, static_cast<std::uint32_t>(base[std::size_t{node} + 1]) - offset};
    }

    void account(const Adj& before, const Adj& after, bool out);

    core::PackedCowArray<std::uint64_t> ids_;
    core::PackedCowArray<std::uint32_t> ref_files_;
    core::PackedCowArray<std::uint32_t> ref_rows_;
    /// Graph-lite id -> dense index (kNoIndex): ids are small and never reused.
    core::CowArray<std::uint32_t> dense_of_;
    core::CowArray<Adj> out_;
    core::CowArray<Adj> in_;
    /// CSR offsets alias the checkpoint held by blocks_[0] and blocks_[1].
    /// An adjacency with block == kNoIndex still comes from those offsets.
    core::PackedScalarColumn base_out_;
    core::PackedScalarColumn base_in_;
    std::vector<std::shared_ptr<const EdgeBlock>> blocks_;
    std::size_t live_ = 0;
    std::size_t edges_ = 0;
    std::size_t garbage_ = 0;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_QUERY_GRAPH_HPP
