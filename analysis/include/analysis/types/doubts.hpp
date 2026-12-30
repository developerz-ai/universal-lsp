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

enum class Style : std::uint8_t; // rules.hpp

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
    /// TypeScript's `held;`: anything too, where nothing in the file writes it.
    FlatSet<VarId> bare;
    /// The members that are written. A constructor's write is often solved before the declaration
    /// behind it is read.
    FlatSet<VarId> written;
    /// TypeScript's `held: Row;`, not read yet: what is written to it waits for its type.
    FlatSet<VarId> below;
    /// Members with a type of their own: a value written there does not change it.
    FlatSet<VarId> declared;
    /// The language writes the type of a function (TypeScript), which says what its
    /// parameters are given: `const f: (r: Repo) => void = (r) => r.find()`.
    bool declared_functions = false;
    /// A parameter -> the variable of the other function it met first, or kNoId for a type.
    FlatMap<VarId, VarId> wanted;
    /// The type parameters that the file declares, and the roots of what is one: `T` is another
    /// type for each caller, so no value in the body says which.
    FlatSet<VarId> type_parameters;
    /// A polymorphic function as one use sees it -> as it was generalized.
    FlatMap<TermId, TermId> generalized;
    /// What the lists written out hold: `[Repo()]`. Anything, once the list is `handed` on:
    /// `xs.append(x)`, `fill(xs)`.
    FlatSet<VarId> elements;
    std::vector<TermId> handed;
    /// The element of a list that a function gives -> of the list that one call has of it.
    std::vector<std::pair<TermId, TermId>> parts;
    static constexpr std::uint8_t kDoubtful = 1;
    static constexpr std::uint8_t kRead = 2; // the walk that marks them has asked for it
    /// By VarId, once Solver::find_doubts() ran: empty before, no doubt is known.
    std::vector<std::uint8_t> found;
    /// The roots of what is `self` or another object of its class (Solver::wider), as of then.
    FlatSet<VarId> widened;

    /// `members` is kept: such a language, but for TypeScript, which checks what is written;
    /// and Ruby, whose `@api` the class opened again in another file writes too.
    bool open_members = false;
    std::vector<OpenMember> members;
    /// The constraints that read a member of a table written out: `{ api: new Api() }`.
    std::vector<std::uint32_t> entries;
    /// Python: names that an import binds -> what else the same scope gives them, kNoId where
    /// that is no value of a type.
    FlatMap<Sym, std::vector<TermId>> beside_import;
    /// By VarId, as `found`: the bit `i % 64` for the member `i` its type rests on.
    std::vector<std::uint64_t> rests;

    bool doubtful(const Term& t) const {
        return t.kind == TermKind::var && t.name < found.size() && (found[t.name] & kDoubtful) != 0;
    }

    void open_member(TermId slot, Sym klass, Sym name) {
        if (open_members && opened_.insert(slot).second) {
            members.push_back({.slot = slot, .klass = klass, .name = name});
        }
    }

private:
    FlatSet<TermId> opened_;
};

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_DOUBTS_HPP
