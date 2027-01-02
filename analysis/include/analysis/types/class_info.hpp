// What the solver keeps of a class and of a generalized type, and what it must know of the
// language (solver.hpp).
#ifndef ULSP_ANALYSIS_TYPES_CLASS_INFO_HPP
#define ULSP_ANALYSIS_TYPES_CLASS_INFO_HPP

#include "analysis/support/strings.hpp"
#include "analysis/types/term.hpp"

#include <vector>

namespace ulsp::analysis::types {

/// A generalized type: `body` with `quantified` roots replaced afresh at
/// every use.
struct Scheme {
    TermId body = 0;
    std::vector<VarId> quantified;
};

/// A nominal class the file declares (a TS class, a Lua metatable class).
struct ClassInfo {
    /// Instance members, each a level-0 variable.
    FlatMap<Sym, TermId> members;
    FlatMap<Sym, TermId> statics;
    /// Base class names as the file spells them; searched depth-first,
    /// at most kMaxBaseDepth deep.
    std::vector<Sym> bases;
    /// Each base as applied (`Holder<boolean>`, over this class's
    /// parameters), or kNoId when it takes no arguments.
    std::vector<TermId> base_types;
    /// Lua: the class table, whose fields are the shared methods.
    TermId table = kNoId;
    /// Ruby: the class it inherits `new` from, when this file declares it.
    Sym superclass = kNoId;
    /// Ruby: it inherits from a class of another file, whose `new` may be its own.
    bool superclass_elsewhere = false;
    /// Ruby: it inherits from what a constant holds (`class Child < Alias`):
    /// which class, and whose `new`, is not known while the class is read.
    bool superclass_unknown = false;
    /// Ruby: its body hands a class or module to a call the rules do not
    /// describe (`extend Factory`), or to an ancestor call in `class << self`:
    /// the class itself may have that one's `new`. The resolver says.
    bool singleton_elsewhere = false;
    /// Python: what makes its instances, when they are not made the usual way.
    Sym metaclass = kNoId;
    /// Type parameters, in order: a member read through `C<A, B>` sees them
    /// replaced by A and B. Unknown for a bounded one.
    std::vector<TermId> params;
    /// TypeScript: the methods of an object with a parameter that is no one place of a call
    /// (`...rest`, `this`).
    FlatSet<Sym> uncounted;
    /// The names that several of its methods have, where which one a call means, and so what it
    /// gives, the resolver says. Java, C#, Kotlin, Swift: every such name. TypeScript: one whose
    /// signatures give different types.
    FlatSet<Sym> several;
    /// TypeScript: the same of the class itself, whose `static get()` is no signature of the
    /// `get()` that an object has. In the other languages a call may mean either, and `several` has
    /// both.
    FlatSet<Sym> several_statics;

    /// TypeScript: whether the class itself, or an object of it, has several of `method`.
    bool has_several(Sym method, bool is_static) const {
        return (is_static ? several_statics : several).contains(method);
    }

    /// Python: the members that its objects alone are given, `self.api = Api()`: read of the class
    /// itself, `api` is what a base has.
    FlatSet<Sym> of_objects;
};

inline constexpr int kMaxBaseDepth = 8;

/// What the waiting constraints need to know about the language.
struct Builtins {
    /// The array nominal (`Array` in TS): `element` reads its argument.
    Sym array = kNoId;
    /// The promise nominal (`Promise` in TS): `await_` reads its argument.
    Sym promise = kNoId;
    /// `null`, `undefined`, `nil`: dropped from a union before a member read.
    std::vector<TermId> nullish;
    /// JavaScript recursively unwraps promises and accepts plain values.
    bool javascript_await = false;
    bool python_mro = false;
    /// What gives `self` gives the object that it is called on or read of, which may be of a class
    /// below: Python, TypeScript, JavaScript.
    bool own_self = false;
    /// What a call gives is a copy (Solver::give): Python, TypeScript, JavaScript, Lua.
    bool copies = false;
    /// `a?.b` is null too whatever `a` is (C#, Kotlin): the language types
    /// it so. Elsewhere only where `a` may be null (TypeScript, PHP).
    bool safe_calls_nullable = false;
    Sym then = kNoId;
    /// Go's `chan T` and `map[K]V` (kGoChannel, kGoMap).
    Sym channel = kNoId, map = kNoId;
    /// A member the file does not show is looked for in other files: always, or (TypeScript)
    /// where a class has a base that is not here.
    bool open_classes = false, open_bases = false;
    /// A class lists its members (TypeScript): a write adds none (Solver::adds_member).
    bool closed_classes = false;
    /// The arguments pick between a member and the standard scope function
    /// of that name (Kotlin `a.apply { }`), and a read does not compare them.
    bool overloads = false;
    /// The method that makes an instance of a class (Ruby `new`), or kNoId.
    Sym constructor = kNoId;
    /// The plugin lists library types that hand on an argument (TypeRules::wrappers).
    bool wrappers = false;
    /// A name that the file does not bind may be of a value, whose element is read (`rows[0]` of
    /// an import): TypeScript, JavaScript. Elsewhere it is of a class.
    bool names_values = false;
};

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_CLASS_INFO_HPP
