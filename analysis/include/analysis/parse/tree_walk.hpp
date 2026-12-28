// Every node of a tree, once, in the order of the text. Moving a cursor over a file's nodes costs
// some 4% of reading it: who needs something of every node joins a walk that is there.
#ifndef ULSP_ANALYSIS_PARSE_TREE_WALK_HPP
#define ULSP_ANALYSIS_PARSE_TREE_WALK_HPP

#include "analysis/parse/ts_handles.hpp"

namespace ulsp::analysis::parse {

/// `enter(node)`: the root, or the next child of the node entered last and not left; false stops.
/// `leave()`: that node, whose children were all gone by. False when `enter` stopped it.
template <typename Enter, typename Leave>
bool walk_tree(TSNode root, Enter enter, Leave leave) {
    TreeCursor cursor(root);
    while (enter(cursor.node())) {
        if (ts_tree_cursor_goto_first_child(cursor.get())) {
            continue;
        }
        leave();
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return true;
            }
            leave();
        }
    }
    return false;
}

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_TREE_WALK_HPP
