// What a language contributes to extraction. The language's plugin fills it
// (rules_from_plugin.hpp), so nothing in extraction knows where a rule came
// from.
//
// Query capture vocabulary, shared by tags.scm and `facts_query`:
//   @definition.<kind> + @name [+ @doc] [+ @qualifier]
//                                         kind: see DefKind (to_string names);
//                                         @qualifier: an explicit owner (Go
//                                         receiver, Rust impl type, C++ Foo::);
//                                         a second one is joined after it;
//                                         @qualifier.absolute: not under the
//                                         enclosing definition (Elixir
//                                         `defimpl Proto, for: T` is Proto.T);
//                                         @qualifier.targets: one definition
//                                         per element of a qualifier list.
//                                         @qualifier.prefix: before the
//                                         enclosing definition's qualified
//                                         name, not after it (`defimpl Proto`
//                                         inside `defmodule A.T` is Proto.A.T)
//   @definition.module.section + @name   unbracketed module; includes following
//                                         siblings until the next module header
//   @definition.<kind> + @name.path       a name spelled as a path (C++17
//                                         `namespace a::b {`): one definition
//                                         per segment (its named leaves), each
//                                         nested in the one before
//   @reference.parameter_read             a bare return of a local Python parameter
//   @reference.<context> + @name          context: see RefContext; tags.scm
//                                         aliases: class, implementation, send
//   @file.package                        the declared package path
//   @import + @import.source + @import.name   one statement, its spec, bound names
//   @import.wildcard                      the statement imports `spec.*` (Kotlin,
//                                         Java `a.b.*`: no node spells the star
//                                         with the path)
//   @import.namespace                     a namespace using-directive, not a file
//   @import.reexport                      in place of @import: the statement
//                                         re-exports (`export * from`); its
//                                         names are exported, not bound
//   @test | @test.suite [+ @name]         a test or a test group
//   @scope.file                           a region whose definitions are seen
//                                         by this file alone (C++ anonymous
//                                         namespace, `static` function):
//                                         Visibility::file
//   @literal.<kind>                       a string worth linking; kind: one of
//                                         plugin::literal_kind_names
// Captures starting with `_` are predicate helpers. A `definition.`,
// `reference.` or `literal.` capture with an unknown suffix is a ConfigError
// when the language is first used.
#ifndef ULSP_ANALYSIS_EXTRACT_RULES_HPP
#define ULSP_ANALYSIS_EXTRACT_RULES_HPP

#include "analysis/parse/query_runner.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ulsp::analysis::extract {

/// `file`: visible in its own file only (internal linkage); set by a
/// `@scope.file` capture, never by a keyword rule.
enum class Visibility : std::uint8_t { unspecified, public_, protected_, private_, internal, file };

/// Modifier bits on a definition.
namespace modifier {
inline constexpr std::uint16_t static_ = 1U << 0U;
inline constexpr std::uint16_t async_ = 1U << 1U;
inline constexpr std::uint16_t abstract_ = 1U << 2U;
inline constexpr std::uint16_t const_ = 1U << 3U;
inline constexpr std::uint16_t exported = 1U << 4U;
inline constexpr std::uint16_t override_ = 1U << 5U;
inline constexpr std::uint16_t virtual_ = 1U << 6U;
inline constexpr std::uint16_t final_ = 1U << 7U;
inline constexpr std::uint16_t readonly_ = 1U << 8U;
inline constexpr std::uint16_t count = 9;
} // namespace modifier

/// A token in a definition's head (before its name) that sets visibility or modifiers.
struct KeywordRule {
    std::string token;
    Visibility visibility = Visibility::unspecified;
    std::uint16_t modifiers = 0;
};

/// Visibility implied by the spelling of the name itself.
enum class NameVisibility : std::uint8_t {
    none,
    /// Go: `Exported` is public, `local` is private.
    capitalized_is_public,
    /// Python: `_private` is private, everything else unspecified.
    underscore_is_private,
};

/// How a typed declaration is spelled beyond `x: Foo`.
enum class DeclarationOrder : std::uint8_t {
    none,
    /// `Foo x` (Java, C#, C, C++).
    type_name,
    /// `x Foo` (Go).
    name_type,
};

/// P1.5 receiver rules: the spellings lexical hints read to type `x` in
/// `x.m()` without Tier 3 (extract/lexical_hints, resolve/receivers).
struct ReceiverRules {
    /// `obj->m` (C, C++, PHP).
    bool arrow = false;
    /// `obj:m` (Lua).
    bool colon = false;
    /// Constructions beyond `new Foo(`: `Foo(...)`, `Foo{...}` (any type
    /// name with any_case_literal), `Foo.new` / `Foo::new(`.
    bool type_call = false;
    bool literal = false;
    bool any_case_literal = false;
    bool new_method = false;
    DeclarationOrder declarations = DeclarationOrder::none;
    /// A bare `m()` inside a class may call the class's own `m`.
    bool implicit_self = false;
    /// A directory's files share one namespace (Go, JVM packages).
    bool directory_package = false;
    /// A value's member (`x.f`, `x->f`) is never a free function (C, C++).
    bool members_only = false;
};

struct ExtractionRules {
    /// Definitions and references; empty: the grammar's own tags.scm.
    std::string tags_query;
    /// Extra patterns in the vocabulary above, run after tags.scm.
    std::string facts_query;
    /// A locals query; backs `#is? local` / `#is-not? local` in tags and facts,
    /// and runs only when one of them uses it.
    std::string locals_query;
    /// An injections query; regions in a registered language are extracted too.
    std::string injections_query;
    /// Joins nested definition names into a qualified name.
    std::string qualifier = ".";
    std::vector<KeywordRule> keywords;
    /// Parent node types whose head tokens belong to the definition they wrap
    /// (`export_statement`, `decorated_definition`).
    std::vector<std::string> wrappers;
    NameVisibility name_visibility = NameVisibility::none;
    ReceiverRules receivers;
    std::uint32_t match_limit = parse::kDefaultMatchLimit;

    /// C++ namespace alias query capture names
    std::string namespace_alias_name = "namespace_alias.name";
    std::string namespace_alias_target = "namespace_alias.target";

    /// C++ inline namespace query capture names
    std::string inline_namespace_name = "inline_namespace.name";
    std::string inline_namespace_inline_name = "inline_namespace.inline_name";

    /// C++ using-enum query capture name
    std::string using_enum_target = "using_enum.target";

    /// C++ class-scope using declaration query capture name
    std::string class_using_target = "class_using.target";

    /// C++ block-scope using query capture names
    std::string block_using_scope = "block_using.scope";
    std::string block_using_namespace = "block_using.namespace";
    std::string block_using_is_decl = "block_using.is_decl";
};

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_RULES_HPP
