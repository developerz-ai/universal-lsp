// A node's children, in order, each step O(1).
//
// ts_node_child(node, i) and ts_node_named_child(node, i) count from the first
// child on every call, so a loop over i is quadratic in the number of children:
// a C file of 8 000 comment lines (each a child of the root) took 0.7 s to read
// its functions. A tree cursor steps from one sibling to the next, but costs
// more than those reads for the two or three children most nodes have: a
// narrow node is read by index, a wide one with a cursor.
//
//   for (const TSNode child : parse::named_children(node)) { ... }
//
// Guard: scripts/lint/indexed-children.ts (no child read by a computed index
// outside this file).
#ifndef ULSP_ANALYSIS_PARSE_CHILDREN_HPP
#define ULSP_ANALYSIS_PARSE_CHILDREN_HPP

#include "analysis/parse/ts_handles.hpp"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>

namespace ulsp::analysis::parse {

/// Below this many children an index read costs less than opening a cursor:
/// ts_node_child counts from the first child each time, a cursor steps from
/// one sibling to the next but costs an allocation to open. Measured on the
/// Tier 3 kernel (types_python: 4 -> 54.3M instructions, 6 -> 53.1M,
/// 8 -> 52.5M, 10 -> 52.5M); every walk of children takes it from here.
inline constexpr std::uint32_t kWideNode = 8;

class Children {
public:
    Children(TSNode node, bool named_only)
        : node_(node), named_only_(named_only),
          count_(ts_node_is_null(node) ? 0
                 : named_only          ? ts_node_named_child_count(node)
                                       : ts_node_child_count(node)) {}

    ~Children() = default;
    Children(const Children&) = delete;
    Children& operator=(const Children&) = delete;
    Children(Children&&) = delete;
    Children& operator=(Children&&) = delete;

    class Iterator {
    public:
        using value_type = TSNode;
        using difference_type = std::ptrdiff_t;

        explicit Iterator(Children* children) : children_(children) {}

        TSNode operator*() const { return children_->current(); }

        Iterator& operator++() {
            children_->next();
            return *this;
        }

        void operator++(int) { children_->next(); }

        bool operator==(std::default_sentinel_t) const { return children_->at_end(); }

        /// The field the child is in (`name`, `body`), or nullptr.
        const char* field() const { return children_->field(); }

    private:
        Children* children_;
    };

    /// Opens the cursor of a wide node: a walk asked for, not a count.
    Iterator begin() {
        if (count_ >= kWide && !cursor_) {
            auto& cursor = cursor_.emplace(node_);
            at_end_ = !ts_tree_cursor_goto_first_child(cursor.get());
            skip_anonymous(cursor);
        }
        return Iterator(this);
    }

    /// How many there are, counted once: no walk.
    std::uint32_t size() const noexcept { return count_; }

    static std::default_sentinel_t end() { return {}; }

private:
    static constexpr std::uint32_t kWide = kWideNode;

    bool at_end() const { return cursor_ ? at_end_ : index_ >= count_; }

    TSNode current() const {
        if (cursor_) {
            return cursor_->node();
        }
        return named_only_ ? ts_node_named_child(node_, index_) : ts_node_child(node_, index_);
    }

    const char* field() {
        if (cursor_) {
            return ts_tree_cursor_current_field_name(cursor_->get());
        }
        return named_only_ ? ts_node_field_name_for_named_child(node_, index_)
                           : ts_node_field_name_for_child(node_, index_);
    }

    void next() {
        if (!cursor_) {
            ++index_;
            return;
        }
        at_end_ = !ts_tree_cursor_goto_next_sibling(cursor_->get());
        skip_anonymous(*cursor_);
    }

    void skip_anonymous(TreeCursor& cursor) {
        while (named_only_ && !at_end_ && !ts_node_is_named(cursor.node())) {
            at_end_ = !ts_tree_cursor_goto_next_sibling(cursor.get());
        }
    }

    TSNode node_;
    bool named_only_;
    std::uint32_t count_;
    std::uint32_t index_ = 0;
    std::optional<TreeCursor> cursor_; // a wide node's
    bool at_end_ = false;              // of the cursor
};

/// Every child of `node`, anonymous tokens too, in order.
inline Children children(TSNode node) {
    return {node, false};
}

/// The named children of `node`, in order: what ts_node_named_child counts.
inline Children named_children(TSNode node) {
    return {node, true};
}

/// The last named child of `node`, or null when it has none.
inline TSNode last_named_child(TSNode node) {
    TSNode last{};
    for (const TSNode child : named_children(node)) {
        last = child;
    }
    return last;
}

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_CHILDREN_HPP
