// Which variables of a solved file have a type that nothing proves (doubts.cpp).
//
// Unification gives all it equates one type, so a value nothing here types takes that of
// what it stands beside: after `x = far.make(); x = Repo()` both would be a `Repo`, and
// `far.make()` may give anything. A doubt goes from a value to what holds it, never back.
#ifndef ULSP_ANALYSIS_TYPES_DOUBTS_HPP
#define ULSP_ANALYSIS_TYPES_DOUBTS_HPP

#include "analysis/support/strings.hpp"
#include "analysis/types/term.hpp"

#include <utility>
#include <vector>

namespace ulsp::analysis::types {

struct Doubts {
    /// A name, a parameter and a member with no declared type hold anything (Python,
    /// JavaScript, Lua, TypeScript's implicit `any`): `open` and `declared` are asked.
    bool dynamic = false;
    /// Per constraint: what its result was equated with, the slot for a member's write.
    /// kNoId where nothing said what the result is.
    std::vector<TermId> told;
    /// Parameters a call may give anything, whatever the calls of this file give.
    std::vector<VarId> open;
    /// Members with a type of their own: a value written there does not change it.
    FlatSet<VarId> declared;
    /// The language writes the type of a function (TypeScript), which says what its
    /// parameters are given: `const f: (r: Repo) => void = (r) => r.find()`.
    bool declared_functions = false;
    /// A parameter -> the variable of the other function it met first, or kNoId for a type.
    FlatMap<VarId, VarId> wanted;
    /// A polymorphic function as one use sees it -> as it was generalized.
    FlatMap<TermId, TermId> generalized;
    /// By VarId, once Solver::find_doubts() ran: empty before, no doubt is known.
    std::vector<bool> found;
};

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_DOUBTS_HPP
