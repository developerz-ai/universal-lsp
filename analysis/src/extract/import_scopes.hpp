// Where an import's names are visible, and what the module calls them
// (Imports::visible, Imports::exported_names).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_IMPORT_SCOPES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_IMPORT_SCOPES_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <string_view>

namespace ulsp::analysis::extract::detail {

/// The block, function body or class `statement`'s names stay in; empty for the
/// whole file, `end` kNone for the rest of it. `source` is the file's text.
Span visible_span(TSNode statement, std::string_view language, std::string_view source);

/// What the module calls the name bound at `name`; empty when nothing here says.
std::string_view exported_name(TSNode name, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_IMPORT_SCOPES_HPP
