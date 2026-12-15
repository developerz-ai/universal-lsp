// Patterns that can only start at a tree's root node — `(program (import ...))`
// — are costly inside the query everything else runs in: tree-sitter keeps one
// state per alternative of each alive for the whole file and steps over all of
// them at every node it enters and leaves (TypeScript's rules: a third of an
// extraction). Run apart, with the cursor told that nothing starts below the
// root, they cost a walk over the root's children.
//
// This file divides a query's text; extract/file_facts.cpp runs the two parts.
#ifndef ULSP_ANALYSIS_PARSE_ROOTED_PATTERNS_HPP
#define ULSP_ANALYSIS_PARSE_ROOTED_PATTERNS_HPP

#include "analysis/parse/ts_handles.hpp"

#include <string>
#include <string_view>

namespace ulsp::analysis::parse {

/// The type of the root node of `language`'s trees ("program", "source_file"),
/// read off a parse of the empty text. Empty when that is not a tree of the
/// grammar's start rule: nothing is then divided.
std::string root_node_type(const TSLanguage* language);

struct RootedSplit {
    std::string anywhere; // the patterns that may start at any node, in their order
    std::string rooted;   // those whose first node is the root's type, in their order
};

/// Divides the top-level patterns of `query` by whether they start at a node
/// of `root_type`. Text this does not read as a sequence of patterns is left
/// whole in `anywhere`: undivided is slower, never wrong.
RootedSplit split_rooted_patterns(std::string_view query, std::string_view root_type);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_ROOTED_PATTERNS_HPP
