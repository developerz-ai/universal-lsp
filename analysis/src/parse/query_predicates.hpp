// The predicates and directives tree-sitter leaves to its host, evaluated on
// one match's captures (query_runner.cpp reads them from the query). Internal
// to analysis/src/parse.
#ifndef ULSP_ANALYSIS_SRC_PARSE_QUERY_PREDICATES_HPP
#define ULSP_ANALYSIS_SRC_PARSE_QUERY_PREDICATES_HPP

#include "analysis/parse/query_runner.hpp"
#include "analysis/support/strings.hpp"

#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::parse::detail {

/// What #has-ancestor? has found out in one run over one tree. A climb from a node ends at the
/// first one that a climb before it went by: the names of a sum of N terms are up to N levels
/// down, and each climbed to the top.
class Ancestors {
public:
    /// Whether `node` is somewhere in a node of `types`, which are one predicate's.
    bool among(TSNode node, const TextSet& types);

private:
    /// By node (TSNode::id): whether it is one of the types, or in one.
    using Known = FlatMap<const void*, bool>;

    std::vector<std::pair<const TextSet*, Known>> by_types_; // of a query's few predicates
    std::vector<const void*> climbed_;                       // by the climb under way
};

/// The match's captures pass `p`; `locals` answers #is? local, `ancestors` #has-ancestor?.
bool satisfies(const Predicate& p, std::span<const Capture> captures, std::string_view source,
               const LocalsIndex* locals, Ancestors& ancestors);

/// #select-adjacent! @doc @anchor: keep only the run of @doc nodes that ends on
/// the line before (or the line of) the anchor, each at most one line from the next.
void select_adjacent(const Predicate& p, std::vector<Capture>& captures);

} // namespace ulsp::analysis::parse::detail

#endif // ULSP_ANALYSIS_SRC_PARSE_QUERY_PREDICATES_HPP
