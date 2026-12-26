// Per-definition attributes read off the tree around a tags.scm match:
// signature span, visibility, modifiers. Grammar-generic; the language only
// contributes the keyword table and wrapper node types (ExtractionRules).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_DEF_ATTRIBUTES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_DEF_ATTRIBUTES_HPP

#include "analysis/extract/file_facts.hpp"

#include <memory_resource>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

class Interner;

/// Elixir field owners: literal modules or unmodified struct-pattern parameters.
void elixir_receiver_types(FileFacts& facts, std::span<const TSNode> defs,
                           std::span<const TSNode> refs, std::string_view source, Interner& intern);

/// The head of a definition: from its start to its body (`body` field, or the
/// body of its `value`) or to a comment between name and body, trailing
/// whitespace trimmed. A definition without a body: its first line.
Span signature_span(TSNode def, TSNode name, std::string_view source);

struct HeadAttributes {
    Visibility visibility = Visibility::unspecified;
    std::uint16_t modifiers = 0;
};

/// A section definition's range: from its header to the next header of the
/// same type, or to the end of its parent.
Range section_range(TSNode node);

/// Keywords among the tokens before the name (and before the definition in
/// any wrapper parent), then the rules' name-spelling convention.
HeadAttributes head_attributes(TSNode def, TSNode name, std::string_view source,
                               const ExtractionRules& rules);

/// Refs::mixin of the base `name` of a Ruby class. `extended`: of its singleton class.
std::uint8_t ruby_mixin(TSNode name, std::string_view source, bool extended);
/// `C`, a constant, of `C.include(name)`, `C.prepend(name)`, `C.extend(name)` and
/// `C.send(:include, name)`; a null node for any other call.
TSNode ruby_mixed_into(TSNode name, std::string_view source);

/// `"x"`, `'x'`, `` `x` ``, `<x>`, `"""x"""` -> `x`; anything else unchanged.
std::string_view unquote(std::string_view text);

/// `skip`: bytes left out at the front, all on its first line. `keep`: bytes
/// of the node to keep after `skip` (a keyword key's identifier before `:`);
/// zero keeps to the node's end.
Range range_of(TSNode node, std::uint32_t skip = 0, std::uint32_t keep = 0,
               std::string_view source = {});

/// `visibility` for every definition inside one of the `@scope.*` regions.
/// `defs` is in document order; `scopes` is sorted and merged in place, so
/// the match is one walk over both, not a scan of the regions per definition.
void mark_scopes(std::pmr::vector<Span>& scopes, Visibility visibility, Defs& defs);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_DEF_ATTRIBUTES_HPP
