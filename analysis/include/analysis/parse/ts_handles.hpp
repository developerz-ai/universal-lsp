// Owners for tree-sitter's C handles (docs/standards/code-style.md, Ownership).
// The engine core does not link tree-sitter, so the aliases live here, beside
// the library's include, instead of in engine/core/handles.hpp. No other file
// calls ts_*_delete.
#ifndef ULSP_ANALYSIS_PARSE_TS_HANDLES_HPP
#define ULSP_ANALYSIS_PARSE_TS_HANDLES_HPP

#include "engine/core/handles.hpp"

#include <tree_sitter/api.h>

namespace ulsp::analysis::parse {

using ParserHandle = core::Handle<TSParser, ts_parser_delete>;
using TreeHandle = core::Handle<TSTree, ts_tree_delete>;
using QueryHandle = core::Handle<TSQuery, ts_query_delete>;
using QueryCursorHandle = core::Handle<TSQueryCursor, ts_query_cursor_delete>;

/// TSTreeCursor is a value struct that owns heap memory; this owns one.
class TreeCursor {
public:
    explicit TreeCursor(TSNode node) : cursor_(ts_tree_cursor_new(node)) {}

    ~TreeCursor() { ts_tree_cursor_delete(&cursor_); }

    TreeCursor(const TreeCursor&) = delete;
    TreeCursor& operator=(const TreeCursor&) = delete;
    TreeCursor(TreeCursor&&) = delete;
    TreeCursor& operator=(TreeCursor&&) = delete;

    TSTreeCursor* get() noexcept { return &cursor_; }

    TSNode node() const noexcept { return ts_tree_cursor_current_node(&cursor_); }

private:
    TSTreeCursor cursor_;
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_TS_HANDLES_HPP
