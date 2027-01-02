// Lexical hints read off the source bytes around a reference: the receiver a
// member access hangs off, and the type a local name was bound to. They feed
// P1.5 receiver typing (resolve/receivers) without Tier 3: `x = new Foo()`,
// `x: Foo`, `Foo x` and `x Foo` (Go) are visible in a few bytes of text.
//
// Hints are just that, and they degrade to unknown, never to a wrong type: a
// binding comes only from a declaration's own type or a constructor-shaped
// initializer, never from a call's name, a constant or a member chain. The
// resolver still only acts on one that resolves to a class-like definition.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_LEXICAL_HINTS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_LEXICAL_HINTS_HPP

#include "global_paths.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Which member-access spellings a language has beyond `.`, `?.` and `::`.
struct MemberSyntax {
    /// `obj->m` (C, C++); elsewhere `->` is a return-type arrow.
    bool arrow = false;
    /// `obj:m` (Lua method calls).
    bool colon = false;
    /// `a::b` is of `a` (joins_a_path, code_words.hpp).
    bool colons = true;
    /// `Foo(...).m`: calling a type constructs it (Python, Kotlin, Swift).
    bool type_call = false;
    /// `Acme\area()` (PHP), `\area()` from the global namespace.
    bool backslash = false;
    /// `@lib.mark`: a decorator, whose `@` is no part of the name as in Ruby's `@repo`.
    bool decorator = false;
    /// `::f()`, `::a::g()` from the global namespace.
    GlobalPath global = GlobalPath::none;
    /// `self` is a name like any other (C): `self->dims.side` is of `self->dims`, not of `dims`.
    bool plain_self = false;
    /// `r#type::f()` (Rust): of a module or type, which has its name with the `r#`. Of a variable
    /// the bindings have it without.
    bool escape = false;
};

/// Which constructor-shaped initializers a language has beyond `new Foo(`.
/// The type in each must look like one by the language's naming rule:
/// capitalized, not ALL_CAPS (a constant).
struct ConstructionSyntax {
    /// `Foo(...)`: calling a type constructs it (Python).
    bool type_call = false;
    /// `Foo{...}` struct / composite literals (Go, Rust, C++).
    bool literal = false;
    /// ...with any type name, not only a capitalized one (Go's unexported types).
    bool any_case_literal = false;
    /// `Foo.new`, `Foo::new(`, `Foo:new(` (Ruby, Rust, Lua).
    bool new_method = false;
};

/// Receiver of a member access: what the name `name` is a member of.
struct Receiver {
    /// `obj` in `obj.m`, `obj?.m`, `Mod::m`, plus the spellings in `syntax`.
    /// A chain is spelled whole: `a.b` in `a.b.m`, `a::b` in `a::b::m` (but
    /// `repo` in `this.repo.m`), a leading `\` of PHP's included. `"?"` when the receiver is an
    /// expression (`f().m`, `a[0].m`); empty when the name is not a member access at all.
    std::string_view text;
    /// Spelled `Mod::m`, or a chain of capitalized names (`Geo.Circle.m`): a
    /// path qualifier, not a value.
    bool path = false;
    /// `new Foo().m`: `text` is what it is made of.
    bool made = false;
};

Receiver receiver_before(std::string_view source, TSNode name, MemberSyntax syntax);

/// The type constructed into a name ending at `end`: `x = new Foo(`, and the
/// shapes `syntax` enables: `x = Foo(`, `x := &Foo{`, `x = Foo.new`,
/// `x = Foo::new(`. Empty for anything else — a function call, a member
/// chain (`os.Getenv(`), a constant (`ENV[`), a keyword (`match y {`).
std::string_view constructed_type_after(std::string_view source, std::uint32_t end,
                                        ConstructionSyntax syntax);

/// The name a construction expression starting at `at` is assigned to:
/// `s = new Store(`, `const s = Store(`, `let c = Circle::new(`, `c := &Circle{`.
/// Empty behind an annotation (`x: Base = ...`): the annotation is not a name.
std::string_view assigned_name_before(std::string_view source, std::uint32_t at);

/// A plain identifier assigned into a name ending at `end`: `self.repo = repo`.
std::string_view assigned_ident_after(std::string_view source, std::uint32_t end);

/// The name annotated with a type starting at `at`: `x: Foo`, `x?: Foo`,
/// `x: &mut Foo`. Empty otherwise.
std::string_view annotated_name_before(std::string_view source, std::uint32_t at);

/// Whether the type ending at `end` is one of several: `Foo | Bar`. `Foo | null`
/// is still a `Foo`.
bool union_type(std::string_view source, std::uint32_t end);

/// The name declared with a type ending at `end` (Java, C, C++): `Foo x,`,
/// `Foo* x)`, `List<Foo> x =`. Empty otherwise.
std::string_view declared_name_after(std::string_view source, std::uint32_t end);

/// Go's `name Type` / `name *Type` in a parameter list, field or `var`.
std::string_view go_declared_name_before(std::string_view source, std::uint32_t at);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_LEXICAL_HINTS_HPP
