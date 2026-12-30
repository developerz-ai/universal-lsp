// What tells the arguments of a TypeScript call apart, for the resolver to choose between the
// signatures of what is called (PassedArguments).
#ifndef ULSP_ANALYSIS_SRC_TYPES_ARGUMENTS_HPP
#define ULSP_ANALYSIS_SRC_TYPES_ARGUMENTS_HPP

#include "analysis/types/passed.hpp"
#include "analysis/types/solver.hpp"
#include "analysis/types/term.hpp"

#include <tree_sitter/api.h>

#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::types::detail {

/// The arguments of `call`, a mark for each that its text tells, and else its type: one of `types`,
/// or anything where those are not read yet (none given). nullopt: `make(...all)`, `make<Row>()`,
/// a template behind a name, and more of them than signatures are told apart by.
std::optional<PassedArguments::Arguments> passed_arguments(TSNode call, std::string_view source,
                                                           std::span<const TermId> types);

/// A value of the type `given`, which a call that passes `passed` gives, or takes. Which it is of
/// two such calls the constraint that gives it says.
TermId called_as(Solver& solver, TermId given, std::optional<PassedArguments::Arguments> passed,
                 const Provenance& why);

/// The type that TypeScript's `function` says it returns, as it is written; empty where it says
/// none, and what it returns is told by its signatures, if it has any.
std::string_view returned(TSNode function, std::string_view source);

/// The names that several of `members` have, one right after another, which give different types.
std::vector<std::string_view> several_signatures(std::span<const TSNode> members,
                                                 std::string_view source);

} // namespace ulsp::analysis::types::detail

#endif // ULSP_ANALYSIS_SRC_TYPES_ARGUMENTS_HPP
