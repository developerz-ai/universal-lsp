#pragma once

#include <tree_sitter/api.h>

#include <string_view>

namespace ulsp::analysis::extract::detail {

// Preprocessor branches do not introduce a C++ scope.
inline bool cpp_file_scope(TSNode node) {
    auto parent = ts_node_parent(node);
    while (!ts_node_is_null(parent) &&
           std::string_view(ts_node_type(parent)).starts_with("preproc_")) {
        parent = ts_node_parent(parent);
    }
    return !ts_node_is_null(parent) &&
           (std::string_view(ts_node_type(parent)) == "translation_unit" ||
            (std::string_view(ts_node_type(parent)) == "declaration_list" &&
             std::string_view(ts_node_type(ts_node_parent(parent))) == "namespace_definition"));
}

} // namespace ulsp::analysis::extract::detail
