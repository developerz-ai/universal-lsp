// Calls of TypeScript functions that another file has, and functions of this one that have several
// signatures (PassedArguments).
#ifndef ULSP_ANALYSIS_SRC_TYPES_ARGUMENTS_HPP
#define ULSP_ANALYSIS_SRC_TYPES_ARGUMENTS_HPP

#include "analysis/types/class_info.hpp"
#include "analysis/types/solver.hpp"
#include "analysis/types/term.hpp"

#include <tree_sitter/api.h>

#include <span>
#include <string_view>

namespace ulsp::analysis::types::detail {

/// A value of the type `given`, which `call` gives, or takes; `types` are those of its arguments,
/// none where they are not read yet. Which it is of two such calls the constraint says that gives
/// it. In a file that is not TypeScript `given` itself.
TermId called_as(Solver& solver, TermId given, TSNode call, std::span<const TermId> types,
                 const Provenance& why);

/// The type that TypeScript's `function` says it returns, as it is written; empty where it says
/// none, and what it returns is told by its signatures, if it has any.
std::string_view returned(TSNode function, std::string_view source);

/// Notes in `klass` the names that several of its `members` have, one right after another and all
/// of an object or all of the class, which give different types.
void note_signatures(TypeStore& store, ClassInfo& klass, std::span<const TSNode> members,
                     std::string_view source);

} // namespace ulsp::analysis::types::detail

#endif // ULSP_ANALYSIS_SRC_TYPES_ARGUMENTS_HPP
