#include "analysis/parse/parent_cache.hpp"

#include "engine/core/error.hpp"

namespace ulsp::analysis::parse {
namespace {

thread_local ParentCache* g_cache = nullptr;

/// `node`'s bytes are among `outer`'s: `outer` is the node, above it, or (with
/// the very same span) possibly under it.
bool covers(TSNode outer, TSNode node) {
    return ts_node_start_byte(outer) <= ts_node_start_byte(node) &&
           ts_node_end_byte(node) <= ts_node_end_byte(outer);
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
    const auto begin = ts_node_start_byte(node);
    if (begin == ts_node_end_byte(node)) {
        return ts_node_parent(node); // empty: on the edge of several nodes at once
    }
    if (!cursor_) {
        cursor_.emplace(ts_tree_root_node(node.tree));
    } else if (cursor_->node().tree != node.tree) {
        ts_tree_cursor_reset(cursor_->get(), ts_tree_root_node(node.tree)); // an injected tree
        above_.clear();
    }
    TSTreeCursor* at = cursor_->get();
    // Forward and up, as a walk in document order goes, until around the
    // node: the next node asked about is usually a little further on. (Up
    // first and down again would scan a parent's children from its first.)
    for (;;) {
        while (ts_node_end_byte(cursor_->node()) <= begin && ts_tree_cursor_goto_next_sibling(at)) {
        }
        if (covers(cursor_->node(), node)) {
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
        if (!ts_tree_cursor_goto_first_child(at)) {
            return ts_node_parent(node); // the node is above: a parent as long as its child
        }
        above_.push_back(here);
        while (ts_node_end_byte(cursor_->node()) <= begin) {
            if (!ts_tree_cursor_goto_next_sibling(at)) {
                return ts_node_parent(node);
            }
        }
        if (!covers(cursor_->node(), node)) {
            return ts_node_parent(node);
        }
    }
}

TSNode parent_of(TSNode node) {
    return g_cache != nullptr ? g_cache->parent(node) : ts_node_parent(node);
}

} // namespace ulsp::analysis::parse
