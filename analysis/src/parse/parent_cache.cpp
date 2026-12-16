#include "analysis/parse/parent_cache.hpp"

#include "engine/core/error.hpp"

#include <string_view>

namespace ulsp::analysis::parse {
namespace {

thread_local ParentCache* g_cache = nullptr;

/// `node`'s bytes are among `outer`'s: `outer` is the node, above it, or (with
/// the very same span) possibly under it.
bool covers(TSNode outer, TSNode node) {
    return ts_node_start_byte(outer) <= ts_node_start_byte(node) &&
           ts_node_end_byte(node) <= ts_node_end_byte(outer);
}

/// Find the deepest node of `root` whose byte span equals `target`'s span.
/// TSNode identity is meaningless across trees, so byte spans and types are
/// the stable comparison. Returns an empty node when spans are not aligned.
TSNode span_match(TSNode root, TSNode target) {
    if (!covers(root, target)) {
        return TSNode{};
    }
    TSNode current = root;
    for (;;) {
        TSNode next{};
        const auto want_begin = ts_node_start_byte(target);
        const auto want_end = ts_node_end_byte(target);
        for (std::uint32_t i = 0; i < ts_node_child_count(current); ++i) {
            const TSNode child = ts_node_child(current, i);
            if (ts_node_start_byte(child) <= want_begin && want_end <= ts_node_end_byte(child) &&
                (ts_node_is_null(next) || ts_node_end_byte(child) - ts_node_start_byte(child) <
                                              ts_node_end_byte(next) - ts_node_start_byte(next))) {
                next = child;
            }
        }
        if (ts_node_is_null(next) ||
            (ts_node_start_byte(next) == want_begin && ts_node_end_byte(next) == want_end)) {
            return next;
        }
        current = next;
    }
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

void ParentCache::reset_on_full_parse(const TSTree* full_tree) {
    // A fresh full parse is the source of truth: clear the divergence flag
    // and take a new snapshot to compare later incremental trees against.
    divergence_detected_ = false;
    incremental_mode_ = false;
    chain_depth_ = 0;
    full_parse_root_ = (full_tree != nullptr) ? ts_tree_root_node(full_tree) : TSNode{};
}

TSNode ParentCache::parent(TSNode node) {
    // Chain depth is per traversal: reset at the start of each call. This is
    // the counter that bounds one parent lookup.
    chain_depth_ = 0;
    const auto begin = ts_node_start_byte(node);
    if (begin == ts_node_end_byte(node)) {
        return ts_node_parent(node); // empty: on the edge of several nodes at once
    }
    if (!cursor_) {
        cursor_.emplace(ts_tree_root_node(node.tree));
    } else if (cursor_->node().tree != node.tree) {
        ts_tree_cursor_reset(cursor_->get(), ts_tree_root_node(node.tree)); // an injected tree
        above_.clear();
        // Keep the full-parse snapshot: divergence detection exists precisely
        // to compare a new (incremental) tree against it. It is replaced only
        // by reset_on_full_parse().
    }
    TSTreeCursor* at = cursor_->get();
    // Forward and up, as a walk in document order goes, until around the
    // node: the next node asked about is usually a little further on. (Up
    // first and down again would scan a parent's children from its first.)
    for (;;) {
        while (ts_node_end_byte(cursor_->node()) <= begin && ts_tree_cursor_goto_next_sibling(at)) {
            if (++chain_depth_ > max_depth_) {
                return ts_node_parent(node);
            }
        }
        if (covers(cursor_->node(), node)) {
            break;
        }
        if (!ts_tree_cursor_goto_parent(at)) {
            return ts_node_parent(node);
        }
        above_.pop_back();
        if (chain_depth_++ > max_depth_) {
            return ts_node_parent(node);
        }
    }
    // Down to it. Spans in a tree nest or are apart, so at each level one
    // child at most has the node's bytes; the cursor is left wherever this
    // stops, its ancestors in `above_` as ever.
    for (;;) {
        const TSNode here = cursor_->node();
        if (ts_node_eq(here, node)) {
            total_steps_ += chain_depth_;
            if (incremental_mode_ && !ts_node_is_null(full_parse_root_)) {
                // Compare the incremental parent chain with the full-parse
                // snapshot at the same byte span. A divergence means the two
                // parses disagree on which node contains the child and what
                // its parent is. Types of `here` and its full-parse counterpart
                // must match as well: a different type at the same span means
                // the error recovery changed the tree's shape.
                const TSNode expected = span_match(full_parse_root_, here);
                const TSNode actual_parent = above_.empty() ? TSNode{} : above_.back();
                const TSNode expected_parent =
                    ts_node_is_null(expected) ? TSNode{} : ts_node_parent(expected);
                const bool same_parent =
                    (ts_node_is_null(actual_parent) && ts_node_is_null(expected_parent)) ||
                    (!ts_node_is_null(actual_parent) && !ts_node_is_null(expected_parent) &&
                     ts_node_start_byte(actual_parent) == ts_node_start_byte(expected_parent) &&
                     ts_node_end_byte(actual_parent) == ts_node_end_byte(expected_parent) &&
                     std::string_view(ts_node_type(actual_parent)) ==
                         std::string_view(ts_node_type(expected_parent)));
                if (!ts_node_is_null(expected) && !same_parent) {
                    divergence_detected_ = true;
                }
            }
            return above_.empty() ? TSNode{} : above_.back();
        }
        if (!ts_tree_cursor_goto_first_child(at)) {
            return ts_node_parent(node); // the node is above: a parent as long as its child
        }
        above_.push_back(here);
        if (chain_depth_++ > max_depth_) {
            return ts_node_parent(node);
        }
        while (ts_node_end_byte(cursor_->node()) <= begin) {
            if (!ts_tree_cursor_goto_next_sibling(at)) {
                return ts_node_parent(node);
            }
            if (++chain_depth_ > max_depth_) {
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
