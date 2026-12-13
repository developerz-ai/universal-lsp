// C++ declarations that are no definition rows but decide what a name means:
// using statements, namespace aliases, the names that hide others, macros and
// `#if` regions, argument types (FileFacts::cpp). One walk over the tree.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_SCOPES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_SCOPES_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <memory_resource>
#include <stop_token>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Fills the C++ facts of `facts`, whose definitions and references are final,
/// marks namespace-scope `static` definitions file-local, and drops `read`
/// references to a local variable (nothing in the workspace to find).
/// False when `stop` was requested before the end.
bool cpp_scopes_into(FileFacts& facts, TSNode root, std::string_view source,
                     const std::stop_token& stop, std::pmr::memory_resource* scratch);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_SCOPES_HPP
