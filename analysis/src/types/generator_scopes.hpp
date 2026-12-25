// What the generator's walk keeps of the names, functions and classes around it.
#ifndef ULSP_ANALYSIS_SRC_TYPES_GENERATOR_SCOPES_HPP
#define ULSP_ANALYSIS_SRC_TYPES_GENERATOR_SCOPES_HPP

#include "provided.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace ulsp::analysis::types::detail {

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
    /// Read, so in Doubts::handed.
    bool handed = false;
};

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
    /// Names given a value before they are declared here: by `from lib import api` above
    /// `api = Api()`, by a function that says `global api`.
    FlatSet<std::string_view> elsewhere;
    /// Python: the names it says are of a scope around it (`global`, `nonlocal`).
    FlatSet<std::string_view> outer;
    /// Where its own begin in Generator::variables_.
    std::size_t variables = 0;
    /// The local names around it are not seen from inside.
    bool isolated = false;
    /// A function's, with its parameters: its body is the next one.
    bool function = false;
    /// A class's, holding its members' names.
    bool members = false;
    /// `self` is another object here: no member around it is meant.
    bool rebound = false;
    /// The instance of a class with a base, whose methods read its members
    /// by name: what it inherits hides the members of a class around it.
    TermId inherits = kNoId;
};

struct Fn {
    TermId result = 0;
    bool annotated = false;
    bool adopt_promise = false;
    bool ignore_returns = false;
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

} // namespace ulsp::analysis::types::detail

#endif // ULSP_ANALYSIS_SRC_TYPES_GENERATOR_SCOPES_HPP
