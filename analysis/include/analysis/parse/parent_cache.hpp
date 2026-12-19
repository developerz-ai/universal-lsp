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

#include <optional>
#include <vector>

namespace ulsp::analysis::parse {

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

private:
    std::optional<TSNode> ancestor(TSNode node) const;

    std::optional<TreeCursor> cursor_;
    std::vector<TSNode> above_; // the ancestors of the cursor's node, root first
};

/// ts_node_parent(node), through the thread's ParentCache when there is one.
TSNode parent_of(TSNode node);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_PARENT_CACHE_HPP
