// A node's parent, without tree-sitter's walk from the root for every call.
//
// ts_node_parent descends from the root to the node each time: O(depth). The
// extractor asks for the parent of every definition, in document order, so a
// file nested 20 000 deep, or one whose error recovery left 20 000 siblings
// under one node, cost 20 000 x 20 000 steps and ran for minutes. A cursor
// stays on the node last asked about; the next answer is a few steps on from
// it — along its siblings, up, or down — instead of a walk from the root.
#ifndef ULSP_ANALYSIS_PARSE_PARENT_CACHE_HPP
#define ULSP_ANALYSIS_PARSE_PARENT_CACHE_HPP

#include "analysis/parse/ts_handles.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace ulsp::analysis::parse {

/// Maximum cursor steps in one parent() traversal before falling back to
/// ts_node_parent(). A safety bound, not the expected path length: a document-
/// order walk takes a handful of steps regardless of tree depth.
inline constexpr std::uint32_t kDefaultMaxChainDepth = 100000;

/// While one is alive on a thread, parent_of() on that thread remembers. The
/// trees its nodes come from must outlive it. Not nested: one per extraction.
class ParentCache {
public:
    ParentCache();
    ~ParentCache();
    ParentCache(const ParentCache&) = delete;
    ParentCache& operator=(const ParentCache&) = delete;
    ParentCache(ParentCache&&) = delete;
    ParentCache& operator=(ParentCache&&) = delete;

    TSNode parent(TSNode node);

    // Bounded chain tracking. max_depth() is the per-call step bound;
    // chain_depth() is this call's step count; total_steps() accumulates over
    // the cache's life (a linear-work diagnostic for deep-file scaling).
    std::uint32_t max_depth() const { return max_depth_; }

    void set_max_depth(std::uint32_t bound) { max_depth_ = bound; }

    std::uint32_t chain_depth() const { return chain_depth_; }

    std::uint64_t total_steps() const { return total_steps_; }

    void reset_chain() { chain_depth_ = 0; }

    // Incremental reparse divergence detection. In incremental mode, parent()
    // compares the cached parent chain with the snapshot taken from a full
    // parse; a mismatch sets has_diverged(), telling the caller to reparse in
    // full. reset_on_full_parse() clears the flag and takes a new snapshot.
    void set_incremental(bool mode) { incremental_mode_ = mode; }

    bool incremental() const { return incremental_mode_; }

    bool has_diverged() const { return divergence_detected_; }

    /// Snapshots a full parse for later divergence comparison. Read-only: the
    /// root node is borrowed for the life of the comparison tree.
    void reset_on_full_parse(const TSTree* full_tree);

private:
    std::optional<TreeCursor> cursor_;
    std::vector<TSNode> above_; // the ancestors of the cursor's node, root first
    std::uint32_t max_depth_ = kDefaultMaxChainDepth; // bound on one traversal
    std::uint32_t chain_depth_ = 0;                   // steps in the current traversal
    std::uint64_t total_steps_ = 0;                   // cumulative steps, for scaling checks
    bool incremental_mode_ = false;                   // incremental reparse divergence detection
    bool divergence_detected_ = false;                // set when incremental differs from full
    // Full-parse root retained for divergence comparison.
    TSNode full_parse_root_ = TSNode{};
};

/// ts_node_parent(node), through the thread's ParentCache when there is one.
TSNode parent_of(TSNode node);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_PARENT_CACHE_HPP
