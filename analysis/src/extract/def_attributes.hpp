// Per-definition attributes read off the tree around a tags.scm match:
// signature span, visibility, modifiers. Grammar-generic; the language only
// contributes the keyword table and wrapper node types (ExtractionRules).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_DEF_ATTRIBUTES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_DEF_ATTRIBUTES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/prefix_macros.hpp"

#include <memory_resource>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// The head of a definition: from its start to its body (`body` field, or the
/// body of its `value`) or to a comment between name and body, trailing
/// whitespace trimmed. A definition without a body: its first line.
Span signature_span(TSNode def, TSNode name, std::string_view source);

struct HeadAttributes {
    Visibility visibility = Visibility::unspecified;
    Modifiers modifiers = 0;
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
/// The same of a base in the other languages: what a PHP class says `use Loggable;` of in its
/// body, a Dart class `with Loggable`, and a Java class `implements Loggable`.
std::uint8_t mixed_in(std::string_view language, TSNode name);
/// modifier::abstract_ of what a class or trait asks for and does not write, without a word for
/// it: Scala's `def open(): Unit` and `val size: Int`, Dart's `void open();`.
Modifiers asked_for(std::string_view language, TSNode def);
/// kBaseValue of `name` in TypeScript or JavaScript where a class `extends` it, which is a value;
/// nothing of one it `implements`, nor of an interface's. The same of a read by `instanceof`, where
/// the file has one: `checks`.
std::uint8_t script_mark(TSNode name, RefContext context, bool checks);
/// `C`, a constant, of `C.include(name)`, `C.prepend(name)`, `C.extend(name)` and
/// `C.send(:include, name)`; a null node for any other call.
TSNode ruby_mixed_into(TSNode name, std::string_view source);

/// `"x"`, `'x'`, `` `x` ``, `<x>`, `"""x"""` -> `x`; anything else unchanged.
std::string_view unquote(std::string_view text);

Range range_of(TSNode node);
/// What `cut` leaves of `node`; what it takes off the front is on its first line.
Range range_of(TSNode node, std::string_view source, parse::Cut cut);
/// `API void f();` starts at its `API`, which the tree has not: only what is on its line,
/// or on the one before, is its own.
void with_macros(Range& at, std::span<const parse::MacroSpan> macros, std::string_view source);

/// `visibility` for every definition inside one of the `@scope.*` regions.
/// `defs` is in document order; `scopes` is sorted and merged in place, so
/// the match is one walk over both, not a scan of the regions per definition.
void mark_scopes(std::pmr::vector<Span>& scopes, Visibility visibility, Defs& defs);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_DEF_ATTRIBUTES_HPP
