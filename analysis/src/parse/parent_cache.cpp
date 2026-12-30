#include "analysis/parse/parent_cache.hpp"

#include "analysis/parse/children.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <iterator>
#include <utility>
#include <vector>

namespace ulsp::analysis::parse {
namespace {

thread_local ParentCache* g_cache = nullptr;

/// `node`'s bytes are among `outer`'s: `outer` is the node, above it, or (with
/// the very same span) possibly under it.
bool covers(TSNode outer, TSNode node) {
    return ts_node_start_byte(outer) <= ts_node_start_byte(node) &&
           ts_node_end_byte(node) <= ts_node_end_byte(outer);
}

bool empty(TSNode node) {
    return ts_node_start_byte(node) == ts_node_end_byte(node);
}

/// The parent of `node`, which has no bytes and is somewhere under `top`. It is on the
/// edge of several nodes at once, so each of them is looked into. ts_node_parent does the
/// same by calling itself once per level: a file nested deep enough overflowed the stack.
TSNode parent_of_empty(TSNode top, TSNode node) {
    const auto at = ts_node_start_byte(node);
    std::vector<TSNode> open{top};
    while (!open.empty()) {
        const TSNode up = open.back();
        open.pop_back();
        for (const TSNode child : children(up)) {
            if (ts_node_eq(child, node)) {
                return up;
            }
            if (ts_node_start_byte(child) > at) {
                break;
            }
            if (ts_node_end_byte(child) >= at && ts_node_child_count(child) != 0) {
                open.push_back(child);
            }
        }
    }
    return {}; // the root
}

} // namespace

ParentCache::ParentCache() {
    if (g_cache != nullptr) {
        throw core::InvariantError("parse::ParentCache", "a second cache on one thread",
                                   "one per extraction: let the first go out of scope");
    }
    g_cache = this;
}

ParentCache::~ParentCache() {
    g_cache = nullptr;
}

TSNode ParentCache::parent(TSNode node) {
    const auto known = found_.find(node.id);
    if (known != found_.end() && known->second.tree == node.tree) {
        return known->second;
    }
    const TSNode up = find(node);
    if (!ts_node_is_null(up)) {
        found_.insert_or_assign(node.id, up);
    }
    return up;
}

TSNode ParentCache::find(TSNode node) {
    const auto begin = ts_node_start_byte(node);
    if (!cursor_) {
        cursor_.emplace(ts_tree_root_node(node.tree));
    } else if (cursor_->node().tree != node.tree) {
        ts_tree_cursor_reset(cursor_->get(), ts_tree_root_node(node.tree)); // an injected tree
        above_.clear();
    }
    if (empty(node)) {
        // Whatever has bytes on both sides of it is above it.
        const auto around = [&](TSNode up) {
            return ts_node_start_byte(up) < begin && begin < ts_node_end_byte(up);
        };
        const auto past = std::ranges::partition_point(above_, around);
        return parent_of_empty(
            past == above_.begin() ? ts_tree_root_node(node.tree) : *std::prev(past), node);
    }
    if (const auto up = ancestor(node)) {
        return *up;
    }
    TSTreeCursor* at = cursor_->get();
    // Forward and up, as a walk in document order goes, until around the
    // node: the next node asked about is usually a little further on. (Up
    // first and down again would scan a parent's children from its first.)
    for (;;) {
        TSNode here = cursor_->node();
        while (ts_node_end_byte(here) <= begin && ts_tree_cursor_goto_next_sibling(at)) {
            here = cursor_->node();
        }
        if (covers(here, node)) {
            break;
        }
        if (!ts_tree_cursor_goto_parent(at)) {
            return ts_node_parent(node);
        }
        above_.pop_back();
    }
    // Down to it. Spans in a tree nest or are apart, so at each level one
    // child at most has the node's bytes; the cursor is left wherever this
    // stops, its ancestors in `above_` as ever.
    for (;;) {
        const TSNode here = cursor_->node();
        if (ts_node_eq(here, node)) {
            return above_.empty() ? TSNode{} : above_.back();
        }
        // The first child to end past `begin`, in one step over those before it.
        if (ts_tree_cursor_goto_first_child_for_byte(at, begin) < 0) {
            return ts_node_parent(node); // the node is above: a parent as long as its child
        }
        above_.push_back(here);
        if (!covers(cursor_->node(), node)) {
            return ts_node_parent(node);
        }
    }
}

// One of the cursor's ancestors: the one above it on the stack, and the cursor
// stays. A walk from a statement up to its function and on to the next
// statement would otherwise take the cursor up and back down, along the
// block's children from its first: a scan of the block per statement.
// Ancestors nest, so the stack is sorted by start, and among one start by
// end, longest first; one span is a handful of nodes at most.
std::optional<TSNode> ParentCache::ancestor(TSNode node) const {
    const auto begin = ts_node_start_byte(node);
    const auto end = ts_node_end_byte(node);
    const auto outside = [](TSNode above, std::pair<std::uint32_t, std::uint32_t> span) {
        const auto start = ts_node_start_byte(above);
        return start < span.first || (start == span.first && ts_node_end_byte(above) > span.second);
    };
    auto at = std::lower_bound(above_.begin(), above_.end(), std::pair{begin, end}, outside);
    for (; at != above_.end() && ts_node_start_byte(*at) == begin && ts_node_end_byte(*at) == end;
         ++at) {
        if (ts_node_eq(*at, node)) {
            return at == above_.begin() ? TSNode{} : *(at - 1);
        }
    }
    return std::nullopt;
}

namespace {

SiblingIndex& siblings() {
    if (g_cache == nullptr) {
        throw core::InvariantError("parse::siblings", "no ParentCache on this thread",
                                   "keep one alive while the tree is read");
    }
    return g_cache->siblings();
}

} // namespace

std::span<const TSNode> siblings_before(TSNode node) {
    return siblings().before(node);
}

std::span<const TSNode> siblings_after(TSNode node) {
    return siblings().after(node);
}

TSNode parent_of(TSNode node) {
    if (ts_node_is_null(node)) {
        return node; // the parent of a parent, asked of the root: it has no tree to look in
    }
    if (g_cache != nullptr) {
        return g_cache->parent(node);
    }
    return empty(node) ? parent_of_empty(ts_tree_root_node(node.tree), node) : ts_node_parent(node);
}

} // namespace ulsp::analysis::parse
