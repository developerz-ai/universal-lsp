// Per-definition attributes read off the tree around a tags.scm match:
// signature span, visibility, modifiers. Grammar-generic; the language only
// contributes the keyword table and wrapper node types (ExtractionRules).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_DEF_ATTRIBUTES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_DEF_ATTRIBUTES_HPP

#include "analysis/extract/file_facts.hpp"

#include <memory_resource>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// The head of a definition: from its start to its body (`body` field, or the
/// body of its `value`) or to a comment between name and body, trailing
/// whitespace trimmed. A definition without a body: its first line.
Span signature_span(TSNode def, TSNode name, std::string_view source);

struct HeadAttributes {
    Visibility visibility = Visibility::unspecified;
    std::uint16_t modifiers = 0;
};

/// Keywords among the tokens before the name (and before the definition in
/// any wrapper parent), then the rules' name-spelling convention.
HeadAttributes head_attributes(TSNode def, TSNode name, std::string_view source,
                               const ExtractionRules& rules);

/// `"x"`, `'x'`, `` `x` ``, `<x>`, `"""x"""` -> `x`; anything else unchanged.
std::string_view unquote(std::string_view text);

Range range_of(TSNode node);

/// The node a statement is written in, past preprocessor wrappers (`#if`
/// around a statement is not its block).
TSNode enclosing_block(TSNode statement);

/// Visibility::file for every definition inside a `@scope.file` region.
/// `defs` is in document order; `scopes` is sorted and merged in place, so
/// the match is one walk over both, not a scan of the regions per definition.
void mark_file_scopes(std::pmr::vector<Span>& scopes, Defs& defs);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_DEF_ATTRIBUTES_HPP
