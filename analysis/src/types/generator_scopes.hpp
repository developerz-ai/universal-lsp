// What the generator's walk keeps of the names, functions and classes around it.
#ifndef ULSP_ANALYSIS_SRC_TYPES_GENERATOR_SCOPES_HPP
#define ULSP_ANALYSIS_SRC_TYPES_GENERATOR_SCOPES_HPP

#include "analysis/extract/type_hints.hpp"
#include "analysis/types/infer.hpp"
#include "provided.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::types::detail {

/// How a value is read of what holds it, for constraints that have a kind of their own.
using extract::kAwaitStep;
using extract::kIndexStep;
inline constexpr std::string_view kLoopStep = "'for";

/// What the function is called with that is argument `place` of `method`.
inline std::string passed_step(std::string_view method, std::size_t place) {
    const auto named = extract::kPassedTo + std::string(method);
    return place == 1 ? named : named + ":" + std::to_string(place);
}

/// The variable that is the type of `member` of `klass`.
TermId slot(Solver& solver, Sym klass, Sym member, bool is_static);

struct Binding {
    TermId type = 0;
    bool annotated = false;
    std::optional<Scheme> scheme;
    /// A declared function's arity, in Checks::functions, or kNoId.
    std::uint32_t arity = kNoId;
    /// A class or a constant: seen from an isolated body too.
    bool constant = false;
    /// Called, it may be something else of the same name: a function
    /// beside the class (Kotlin), its companion's `invoke`.
    bool overloaded = false;
    /// Several functions are declared so in the scope, in TypeScript several signatures that give
    /// different types: which one a call means, and what it gives, the resolver says.
    bool several = false;
    /// Where the name of the last of those stands; TypeScript's are the file's.
    std::uint32_t declared = kNoId;
    /// Read, so in Doubts::handed.
    bool handed = false;
    /// A function that is declared further down (TypeScript): its arity is not read yet.
    bool hoisted = false;
    /// A function of a scope in a TypeScript file: where it is first called with something whose
    /// type its parameter says. The name means it there (Expected::parameter_of).
    std::uint32_t called = kNoId;
    /// The type its first signature says it gives, as it is written; empty: none.
    std::string_view gives{};
    /// Python: where the first statement ends that declares it, a class or a function of the
    /// block; 0 of anything else.
    std::uint32_t ends = 0;
    /// Python: the class of which it is an attribute, for the statements of its body. Each reads it
    /// anew, as `Till.size` is read elsewhere: what holds the value of one is not one with it.
    TermId attribute_of = kNoId;
    /// What a read gives where that is not this variable: of Python's `self`, and of a name with a
    /// written type in TypeScript (as_written). Whatever else a name or a list is given that held
    /// it says nothing of it.
    TermId copied = kNoId;

    TermId read() const noexcept { return copied != kNoId ? copied : type; }

    /// A function by declaration, and no variable that may hold one.
    bool function() const noexcept { return arity != kNoId || overloaded || hoisted; }
};

/// Binding::copied of a name whose type is written: a class or an interface, one that may be null.
inline TermId as_written(const TypeStore& store, TermId annotated) {
    const auto kind = annotated == kNoId ? TermKind::unknown : store.term(annotated).kind;
    return kind == TermKind::nominal || kind == TermKind::union_ ? annotated : kNoId;
}

struct Scope {
    StringMap<Binding> names;
    StringMap<Sym> nominals;
    /// A type parameter: a variable, or unknown when bounded.
    StringMap<TermId> type_params;
    /// `type A = B`: A's type once read; unknown for a generic alias,
    /// and while being read (`type A = A`).
    StringMap<TermId> aliases;
    /// Aliases declared here and not read yet: their type node, read on
    /// first use so an alias may name one declared after it.
    StringMap<TSNode> pending_aliases;
    /// Python: a class hoisted unknown that binds its name last, keyed to
    /// its statement's byte: the name is that class from the statement on.
    StringMap<std::uint32_t> rebinds;
    /// Python: the classes that a class's body declares, wherever in it. An annotation above one of
    /// them means it from 3.14 on, and what is around the class before that.
    FlatSet<std::string_view> below;
    /// Names given a value before they are declared here: by `from lib import api` above
    /// `api = Api()`, by a function that says `global api`.
    FlatSet<std::string_view> elsewhere;
    /// Python: the names it says are of a scope around it (`global`, `nonlocal`).
    FlatSet<std::string_view> outer;
    /// Python: the names that an import binds here.
    FlatSet<std::string_view> imported;
    /// Python: what anything else gives a name, before an import does. None is no value: nothing
    /// is read of it.
    FlatMap<std::string_view, std::vector<TermId>> given;
    /// Where its own begin in Generator::variables_.
    std::size_t variables = 0;
    /// The local names around it are not seen from inside.
    bool isolated = false;
    /// A function's, with its parameters, and that of Go's receiver: its body is the next one.
    bool function = false;
    /// A TypeScript namespace's, which has its `var`s as a function has.
    bool space = false;
    /// A class's, holding its members' names, and where those begin.
    bool members = false;
    std::uint32_t begins = kNoId;
    /// The head of its function or class is being read, which is not in it: Python's defaults,
    /// annotations and bases.
    bool head = false;
    /// `self` is another object here: no member around it is meant.
    bool rebound = false;
    /// The instance of a class with a base, whose methods read its members
    /// by name: what it inherits hides the members of a class around it.
    TermId inherits = kNoId;
};

/// Which scopes code sees, asked of each from the inside out: in Python nothing in a class's body
/// but its own statements sees the names that the body binds, no method, lambda, comprehension or
/// class.
class Seen {
public:
    explicit Seen(const TypeRules& rules) : python_(rules.style == Style::python) {}

    bool operator()(const Scope& scope) {
        const bool hidden = python_ && inside_ && scope.members;
        inside_ = inside_ || !scope.head;
        return !hidden;
    }

private:
    bool python_;
    bool inside_ = false;
};

/// The class that `name` is where it is declared in a scope that code sees.
inline std::optional<Sym> nominal_seen(const std::vector<Scope>& scopes, const TypeRules& rules,
                                       std::string_view name) {
    Seen seen(rules);
    for (auto scope = scopes.rbegin(); scope != scopes.rend(); ++scope) {
        const auto known = scope->nominals.find(name);
        if (seen(*scope) && known != scope->nominals.end()) {
            return known->second;
        }
    }
    return std::nullopt;
}

/// Go: the variable of the block `scopes` end in that `name := ..` gives a value, which keeps its
/// type. A receiver, a parameter and a result are of the body's block. Null: it makes a new one.
inline const Binding* of_block(const std::vector<Scope>& scopes, std::string_view name) {
    for (auto scope = scopes.rbegin(); scope != scopes.rend(); ++scope) {
        if (const auto known = scope->names.find(name); known != scope->names.end()) {
            return &known->second;
        }
        if (const auto around = std::next(scope); around == scopes.rend() || !around->function) {
            break;
        }
    }
    return nullptr;
}

/// Python: whether code at `at` runs before the module declares `name`, and below a star: what it
/// finds there is the star's. The body of a function runs later, and its head where it stands:
/// `def go(till=Till()):`.
inline bool of_star(std::span<const Scope> scopes, const Binding& name, std::uint32_t at) {
    return at < name.ends && scopes.front().imported.contains("*") &&
           std::ranges::none_of(scopes, [](const Scope& s) { return s.function && !s.head; });
}

struct Fn {
    TermId result = 0;
    bool annotated = false;
    bool adopt_promise = false;
    bool ignore_returns = false;
    /// Something in it returns a value.
    bool gives = false;
    /// What a script's returns, whose type nobody wrote, and where the first is.
    std::vector<TermId> returned{};
    TSNode returned_at{};
    /// Where it is defined: its body runs no earlier.
    std::uint32_t defined_at = 0;
    /// A generator whose value a framework hands on (Generator::hands_on): the type of what it
    /// yields, else kNoId.
    TermId yielded = kNoId;
};

/// A name every write agrees on (values.cpp).
struct Slot {
    TermId type = 0;
    std::vector<TermId> values;
    Provenance why;
};

/// The class whose body is being read (self_calls.cpp).
struct Body {
    Sym klass = 0;
    /// `self` in its instance methods; unknown in a mixin.
    TermId self = 0;
};

/// assigned_names() of a block, read when a name of it is first asked for.
struct Assigned {
    TSNode block{};
    std::optional<StringMap<std::uint32_t>> names = std::nullopt;
};

/// One name of a declaration that holds several side by side.
struct Declarator {
    TSNode whole{}; // the child in the `name` field
    TSNode name{};  // what the rest of the `name` path selects in it
    TSNode note{};
    TSNode value{};
};

/// When code may run, as bytes of the file: a statement outside any
/// function as it is read; a function's body at any point from its
/// definition on, maybe while the file still loads.
struct Runs {
    std::uint32_t from = 0;
    std::uint32_t to = 0;
};

/// What a C declarator declares (declarators.cpp).
struct Declared {
    TSNode name{};
    /// What the name has: the declaration's type, made what `d` says.
    TermId type = kNoId;
    TSNode value{};
    /// The innermost function declarator's parameters (`f` in `int
    /// (*f(void))(int)`), and the type it gives; null, kNoId: none.
    TSNode parameters{};
    TermId result = kNoId;
    bool function = false; // not a variable holding one, `(*cb)(void)`
};

/// A child, with the field it is in (nullptr: none).
struct Child {
    TSNode node{};
    const char* field = nullptr;
};

} // namespace ulsp::analysis::types::detail

#endif // ULSP_ANALYSIS_SRC_TYPES_GENERATOR_SCOPES_HPP
