// Lexical hints read off the source bytes around a reference: the receiver a
// member access hangs off, and the type a local name was bound to. They feed
// P1.5 receiver typing (resolve/receivers) without Tier 3: `x = new Foo()`,
// `x: Foo`, `Foo x` and `x Foo` (Go) are visible in a few bytes of text.
//
// Hints are just that. The resolver only acts on one when the named type
// resolves to a class-like definition, so a misread costs a missing edge,
// never a wrong one.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_LEXICAL_HINTS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_LEXICAL_HINTS_HPP

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Which member-access spellings a language has beyond `.`, `?.` and `::`.
struct MemberSyntax {
    /// `obj->m` (C, C++); elsewhere `->` is a return-type arrow.
    bool arrow = false;
    /// `obj:m` (Lua method calls).
    bool colon = false;
};

/// Receiver of a member access whose name starts at `at`: `obj` in `obj.m`,
/// `obj?.m`, `Mod::m`, plus the spellings in `syntax`. `"?"`
/// when the receiver is an expression (`f().m`, `a[0].m`); empty when the name
/// is not a member access at all.
std::string_view receiver_before(std::string_view source, std::uint32_t at, MemberSyntax syntax);

/// The type constructed into a name ending at `end`: `x = new Foo(`,
/// `x = Foo(`, `x := &Foo{`, `x = Foo.new`, `x = Foo::new(`. Empty otherwise.
std::string_view constructed_type_after(std::string_view source, std::uint32_t end);

/// The name a construction expression starting at `at` is assigned to:
/// `s = new Store(`, `const s = Store(`, `let c = Circle::new(`, `c := &Circle{`.
std::string_view assigned_name_before(std::string_view source, std::uint32_t at);

/// A plain identifier assigned into a name ending at `end`: `self.repo = repo`.
std::string_view assigned_ident_after(std::string_view source, std::uint32_t end);

/// The name annotated with a type starting at `at`: `x: Foo`, `x?: Foo`,
/// `x: &mut Foo`. Empty otherwise.
std::string_view annotated_name_before(std::string_view source, std::uint32_t at);

/// The name declared with a type ending at `end` (Java, C, C++): `Foo x,`,
/// `Foo* x)`, `List<Foo> x =`. Empty otherwise.
std::string_view declared_name_after(std::string_view source, std::uint32_t end);

/// Go's `name Type` / `name *Type` in a parameter list, field or `var`.
std::string_view go_declared_name_before(std::string_view source, std::uint32_t at);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_LEXICAL_HINTS_HPP
