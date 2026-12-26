// The predicates and directives tree-sitter leaves to its host, evaluated on
// one match's captures (query_runner.cpp reads them from the query). Internal
// to analysis/src/parse.
#ifndef ULSP_ANALYSIS_SRC_PARSE_QUERY_PREDICATES_HPP
#define ULSP_ANALYSIS_SRC_PARSE_QUERY_PREDICATES_HPP

#include "analysis/parse/query_runner.hpp"

#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse::detail {

/// The match's captures pass `p`; `locals` answers #is? local.
bool satisfies(const Predicate& p, std::span<const Capture> captures, std::string_view source,
               const LocalsIndex* locals);

/// #select-adjacent! @doc @anchor: keep only the run of @doc nodes that ends on
/// the line before (or the line of) the anchor, each at most one line from the next.
void select_adjacent(const Predicate& p, std::vector<Capture>& captures);

/// Ruby's constant spelling of an underscored name: `bar` -> `Bar`,
/// `admin/user` -> `Admin::User`. Used as a text transform, never as a filter.
std::string camelize(std::string_view text);

} // namespace ulsp::analysis::parse::detail

#endif // ULSP_ANALYSIS_SRC_PARSE_QUERY_PREDICATES_HPP
