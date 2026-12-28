// C++ declarations that are no definition rows but decide what a name means:
// using statements, namespace aliases, the names that hide others, macros and
// `#if` regions, argument types (FileFacts::cpp). One walk over the tree.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_SCOPES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_SCOPES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/prose.hpp"
#include "analysis/parse/prefix_macros.hpp"

#include <tree_sitter/api.h>

#include <memory_resource>
#include <span>
#include <stop_token>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Fills the C++ facts of `facts`, whose definitions and references are final,
/// marks namespace-scope `static` definitions file-local, and drops `read`
/// references to a local variable (nothing in the workspace to find). `macros`: those the
/// parser was not shown (parse/prefix_macros.hpp). `prose` finds the file's on the way, if it is
/// there. False when `stop` was requested before the end.
bool cpp_scopes_into(FileFacts& facts, TSNode root, std::string_view source,
                     std::span<const parse::MacroSpan> macros, ProseFinder* prose,
                     const std::stop_token& stop, std::pmr::memory_resource* scratch);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_SCOPES_HPP
