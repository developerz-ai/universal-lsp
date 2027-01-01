// A node's parent, without tree-sitter's walk from the root for every call.
//
// ts_node_parent descends from the root to the node each time: O(depth). The
// extractor asks for the parent of every definition, in document order, so a
// file nested 20 000 deep, or one whose error recovery left 20 000 siblings
// under one node, cost 20 000 x 20 000 steps and ran for minutes. A cursor
// stays on the node last asked about; the next answer is a few steps on from
// it — along its siblings, up, or down — instead of a walk from the root. What was asked once is
// remembered: a definition's parent is asked for by each of the readers that go over them.
#ifndef ULSP_ANALYSIS_PARSE_PARENT_CACHE_HPP
#define ULSP_ANALYSIS_PARSE_PARENT_CACHE_HPP

#include "analysis/parse/siblings.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "analysis/support/strings.hpp"

#include <optional>
#include <span>
#include <vector>

namespace ulsp::analysis::parse {

/// While one is alive on a thread, parent_of(), siblings_before() and siblings_after()
/// on that thread remember. The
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

    SiblingIndex& siblings() noexcept { return siblings_; }

private:
    TSNode find(TSNode node);
    std::optional<TSNode> ancestor(TSNode node) const;

    FlatMap<const void*, TSNode> found_; // by the child's id
    std::optional<TreeCursor> cursor_;
    std::vector<TSNode> above_; // the ancestors of the cursor's node, root first
    SiblingIndex siblings_;
};

/// ts_node_parent(node), through the thread's ParentCache when there is one. Null of null.
TSNode parent_of(TSNode node);

/// The named siblings of `node` (SiblingIndex) through the thread's ParentCache; without
/// one they throw InvariantError, for each call would read the children again. Valid until
/// the next call of either.
std::span<const TSNode> siblings_before(TSNode node);
std::span<const TSNode> siblings_after(TSNode node);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_PARENT_CACHE_HPP
