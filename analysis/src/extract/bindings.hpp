// Lexical type bindings (lexical_hints.hpp) for every reference that has one:
// `x = new Foo()`, `x: Foo`, `Foo x`, `x Foo`, `self.repo = repo`. They type
// receivers without Tier 3 (resolve/receivers), and degrade to no binding,
// never to a wrong one.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_BINDINGS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_BINDINGS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/rules.hpp"
#include "interner.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// Appends the bindings of `f`'s references to `f.bindings`; `source` is the
/// file's text, `rules` its language's receiver rules.
/// `members`: definition rows written in a function and owned by its class
/// (`@definition.<kind>.member`), ascending: what they bind is the class's.
/// `names`: the name node of each reference; `receivers_at`: where each one's
/// receiver is spelled, as the reference was read (never searched for again:
/// a search per call is quadratic on a long line).
/// Returns the reference row each binding was read from.
std::vector<std::uint32_t>
bindings_into(FileFacts& f, std::string_view source, const ReceiverRules& rules,
              std::span<const std::uint32_t> members, std::span<const TSNode> names,
              std::span<const std::uint32_t> receivers_at, Interner& intern);

/// Where the name `name` declares holds below `outer`, by its language's own rules: a
/// Java pattern where its match is proven, a JavaScript `var` in its whole function.
/// Empty when it declares nothing there.
Span binding_region(TSNode outer, TSNode name);

/// Fills Bindings::region. `defs` and `refs`: the node of each definition and
/// the name of each reference; `made_by`: what bindings_into returned.
void limit_bindings(FileFacts& f, std::span<const TSNode> defs, std::span<const TSNode> refs,
                    std::span<const std::uint32_t> made_by);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_BINDINGS_HPP
