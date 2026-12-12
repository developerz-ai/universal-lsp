// Lexical type bindings (lexical_hints.hpp) for every reference that has one:
// `x = new Foo()`, `x: Foo`, `Foo x`, `x Foo`, `self.repo = repo`. They type
// receivers without Tier 3 (resolve/receivers), and degrade to no binding,
// never to a wrong one.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_BINDINGS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_BINDINGS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/rules.hpp"
#include "interner.hpp"

#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Appends the bindings of `f`'s references to `f.bindings`; `source` is the
/// file's text, `rules` its language's receiver rules.
void bindings_into(FileFacts& f, std::string_view source, const ReceiverRules& rules,
                   Interner& intern);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_BINDINGS_HPP
