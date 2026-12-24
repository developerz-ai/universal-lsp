// Which variables of a solved file have a type that nothing proves (doubts.cpp).
//
// Unification gives all it equates one type, so a value nothing here types takes that of
// what it stands beside: after `x = far.make(); x = Repo()` both would be a `Repo`, and
// `far.make()` may give anything. A doubt goes from a value to what holds it, never back.
#ifndef ULSP_ANALYSIS_TYPES_DOUBTS_HPP
#define ULSP_ANALYSIS_TYPES_DOUBTS_HPP

#include "analysis/support/strings.hpp"
#include "analysis/types/term.hpp"

#include <cstdint>
#include <utility>
#include <vector>

namespace ulsp::analysis::types {

class Solver;

/// A member that no declaration types: any code that has the object may write it.
struct OpenMember {
    TermId slot = kNoId;
    /// Whose it is; kNoId: a module's or a table's, of no class.
    Sym klass = kNoId;
    Sym name = kNoId;
};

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
    /// What the lists written out hold: `[Repo()]`. Anything, once the list is `handed` on:
    /// `xs.append(x)`, `fill(xs)`.
    FlatSet<VarId> elements;
    std::vector<TermId> handed;
    /// By VarId, once Solver::find_doubts() ran: empty before, no doubt is known.
    std::vector<bool> found;

    /// `members` is kept: such a language, but for TypeScript, which checks what is written;
    /// and Ruby, whose `@api` the class opened again in another file writes too.
    bool open_members = false;
    std::vector<OpenMember> members;
    FlatMap<Sym, std::vector<TermId>> slots; // of `members`, by name
    /// By VarId, once find_rests() ran: the bit `i % 64` for the member `i` its type rests on.
    std::vector<std::uint64_t> rests;

    void open_member(TermId slot, Sym klass, Sym name) {
        if (open_members && opened_.insert(slot).second) {
            members.push_back({.slot = slot, .klass = klass, .name = name});
            slots[name].push_back(slot);
        }
    }

private:
    FlatSet<TermId> opened_;
};

/// After find_doubts(): marks every variable whose type rests on an open member (rests.cpp).
/// `mangles`: a class's `__api` is another name in every class (Python).
void find_rests(Solver& solver, bool mangles);

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_DOUBTS_HPP
