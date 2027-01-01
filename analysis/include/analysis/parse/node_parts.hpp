// The parts of a syntax node, for code that may lack them. Tree-sitter reads through a null node,
// and any part is one where the code has none, or is half typed: a field that a grammar requires is
// missing in an ERROR's tree. These ask first, so what is read of a missing part is missing too.
#ifndef ULSP_ANALYSIS_PARSE_NODE_PARTS_HPP
#define ULSP_ANALYSIS_PARSE_NODE_PARTS_HPP

#include <tree_sitter/api.h>

#include <string_view>

namespace ulsp::analysis::parse {

/// What `grammar` counts the field `name` as; 0 where it has none. tree-sitter compares a name with
/// each of the grammar's: a thread asks that once.
TSFieldId field_id(const TSLanguage* grammar, std::string_view name);

/// The child that `node` has as `name` (`body`, `parameters`); null where it has none.
inline TSNode field(TSNode node, std::string_view name) {
    return ts_node_is_null(node)
               ? node
               : ts_node_child_by_field_id(node, field_id(ts_node_language(node), name));
}

/// What the grammar calls `node`; empty of null.
inline std::string_view type_of(TSNode node) {
    return ts_node_is_null(node) ? std::string_view{} : std::string_view(ts_node_type(node));
}

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_NODE_PARTS_HPP
