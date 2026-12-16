// Declared type parameters (`class Box<T>`, `func F[T any]`): inside their
// declaration the name is no type of the workspace, whatever has it there.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_TYPE_PARAMETERS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_TYPE_PARAMETERS_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <memory_resource>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

struct TypeParameter {
    std::string_view name; // a view into the source
    Span scope;            // the declaration that has it
};

/// What `lists` declare: every node of one tree of `language` that
/// parse::Queries::type_parameters() patterns match, in document order.
std::pmr::vector<TypeParameter> declared_type_parameters(std::span<const TSNode> lists,
                                                         std::string_view language,
                                                         std::string_view source,
                                                         std::pmr::memory_resource* scratch);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_TYPE_PARAMETERS_HPP
