// What a language contributes to extraction. The language's plugin fills it
// (rules_from_plugin.hpp), so nothing in extraction knows where a rule came
// from.
//
// Query capture vocabulary, shared by tags.scm and `facts_query`:
//   @definition.<kind> + @name [+ @doc] [+ @qualifier]
//                                         kind: see DefKind (to_string names);
//                                         @qualifier: an explicit owner (Go
//                                         receiver, Rust impl type, C++ Foo::);
//                                         a second one is joined after it; one
//                                         that starts with the separator
//                                         (Ruby `::Foo`) is from the root;
//                                         @qualifier.absolute: not under the
//                                         enclosing definition (Elixir
//                                         `defimpl Proto, for: T` is Proto.T);
//                                         @qualifier.targets: one definition
//                                         per element of a qualifier list.
//                                         @qualifier.prefix: before the
//                                         enclosing definition's qualified
//                                         name, not after it (`defimpl Proto`
//                                         inside `defmodule A.T` is Proto.A.T)
//   @doc.attribute [+ @doc]              a statement before a definition that is its doc
//                                         (Elixir's `@doc ".."`), or one that may stand
//                                         between the two (`@spec`). A comment needs no
//                                         capture: the one right above is the doc
//   @definition.module.section + @name   unbracketed module; includes following
//                                         siblings until the next module header
//   @definition.<kind> + @name.path       a name spelled as a path (C++17
//                                         `namespace a::b {`): one definition
//                                         per segment (its named leaves), each
//                                         nested in the one before
//   @definition.<kind> + @name + @name.arguments   what tells this definition
//                                         from others of its name ends its
//                                         qualified name (a C++ specialization,
//                                         `formatter<int>`)
//   @definition.<kind> + @name.declarator a C or C++ declarator of any shape:
//                                         the one name it declares
//                                         (`*(*copy)(int)`); a function's gives
//                                         no definition
//   @definition.<kind>.member + @name     written in a function, owned by the
//                                         class around it (a PHP promoted
//                                         parameter, Ruby's `@radius = 1`): the
//                                         first per qualified name is kept, and
//                                         references in it stay the function's
//   @definition.<kind>.until + @name      a definition only up to the file's first
//                                         @definition.until (PHP: a `define` after
//                                         a `namespace` statement is none)
//   @definition.skip                      no definition is at this node, whatever
//                                         else captures one (JavaScript's `const {
//                                         a } = require("x")`: `a` is an import)
//   @reference.skip                       a region whose names are no uses (an
//                                         Elixir `@spec`)
//   @reference.skip.unowned               the same, but for a reference with a
//                                         @qualifier: `@type t :: %User{age: n}`
//                                         names the key `age`
//   @scope.pattern                        a region that takes a value apart: a
//                                         @reference.write in it is a read
//                                         (Elixir `%User{name: n} = u`)
//   @binding + @binding.type              the local declared at this name holds a
//                                         value of that type (Elixir `%User{} = u`):
//                                         Refs::receiver_type of what has it as its
//                                         @qualifier
//   #set! reference.receiver "x"          the receiver of the pattern's reference,
//                                         where no node spells it
//   @reference.inherit.unnamed            what has the base has no name (Ruby's
//                                         `Class.new { include M }`): no
//                                         definition is credited with it
//   @reference.inherit.guarded            a base the class may not have: an
//                                         `include` in its body that is no
//                                         statement of it (an arm, a loop, a
//                                         block); in a method, no class's
//   @reference.inherit.singleton          a base of the singleton class of the
//                                         class around, credited to no
//                                         definition (Ruby's `extend M`,
//                                         `self.extend M`): Refs::mixin
//   @reference.inherit.singleton.guarded  one the body may not run (Ruby's
//                                         `extend M if x`)
//   @reference.association + @name        a class named by a rule of a framework, in
//                                         snake case (Rails' `belongs_to :bar` is of
//                                         a `Bar`), or as a string (`"Foo::Bar"`)
//   @reference.association.many + @name   the same of several (`has_many :bars`): of
//                                         one by the `associations.singular` table
//   @reference.write.also                 a second use of the name, beside the one
//                                         another pattern reports (Ruby's
//                                         `x.level += 1` calls `level`, then
//                                         `level=`)
//   @reference.read.key, @reference.write.key   a key of an object that is taken
//                                         apart (`const { load } = deps`) or made
//                                         (`{ load: x }`), beside any other use of
//                                         the name there: a member of what Tier 3
//                                         says the object is, or no reference
//                                         (kObjectOfKey)
//   @reference.call on `super`, `this` or `base`   the keyword that runs a constructor
//                                         of the base, or of the class (`super(1)`); on
//                                         the arguments of a class's head (`class Sub :
//                                         Base(1)`), of the base. Refs::receiver says
//                                         which, and how many it is given
//                                         (kBaseConstructor, kOwnConstructor)
//   @reference.local                      a use that means a local variable of
//                                         that name when the `locals` query
//                                         shows one in a function around it: no
//                                         reference then (`const run = x; run()`)
//   @reference.path                       a path of Rust's: the value it names, and a
//                                         capital before that as a type
//                                         (rust_path_refs.hpp)
//   @reference.tokens                     a Rust token tree (a macro's arguments,
//                                         a rule's right side): the uses in it are
//                                         read from its tokens (rust_tokens.hpp)
//   @definition.<kind> + @receiver        an extension (modifier::receiver), called
//                                         on a value of the one type named there
//                                         (Defs::receiver); @receiver.unnamed on
//                                         any node: one no single name spells
//                                         (generic, a path)
//   @definition.<kind> + @receiver.interface
//                                         what the block around it implements, `Size` of
//                                         `defimpl Size, for: List`: it answers for that
//                                         one's of its name (Defs::receiver), no extension
//   @reference.inherit + @qualifier       the base belongs to the named type of
//                                         this file (a Swift extension's)
//   @reference.<context> + @qualifier     any other context: the receiver no
//                                         `.` spells (C# `new Item { Id = 1 }`
//                                         writes Item's `Id`); a qualifier that
//                                         is no name is an expression's (`?`)
//   @import.prefix + @import.source       a group's shared part: `A.{B, C}` is
//                                         `A.B` and `A.C`, joined by the text
//                                         before the brace; with no brace the
//                                         source follows it (PHP `__DIR__ .`)
//   @reference.parameter_read             a bare return of a local Python parameter
//   @parameter + @parameter.list          a declared parameter's name and its
//                                         list (FileFacts::params, not a
//                                         definition); @parameter.collector: a
//                                         splat, never bound by a keyword
//                                         `#strip! @name "^:"`: the name of
//                                         `:realm` is `realm` (text and range);
//                                         `":\\s$"` cuts the end (Elixir `age: `)
//   @definition.method.setter + @name     the method an assignment calls:
//                                         named @name plus the language's
//                                         `setter_suffix` (`attr_writer :realm`)
//   @definition.method.delegated + @name  a method that a call makes, which calls one of
//                                         another object: `delegate :total, to: :cart`
//                                         (ruby_delegates.hpp). It is the owner of a
//                                         reference to that one, at the same place
//   @definition.section.title + @name     a part of a program with a title (`task :sweep do`):
//                                         found by it, and no owner of what is written in it
//   @definition.method.static + @name     a method of the class itself that no word of
//                                         its own says is one (Rails' `scope :open`)
//   @definition.implicit                  on a definition's name, beside the pattern that has
//                                         the definition: code runs it without writing that
//                                         (an operator, Lua's `__index`). modifier::implicit
//   @reference.<context> + @name          context: see RefContext; tags.scm
//                                         aliases: class, implementation, send
//   @file.package                        the declared package path
//   @file.class                          a string: the class other languages of the
//                                         family see the file's top in, where the file
//                                         names it (Kotlin's `@file:JvmName("Util")`)
//   @name.elsewhere + @name.here          a string: what they call the definition named
//                                         there, where it says so (`@JvmName("other")`)
//   @import + @import.source + @import.name   one statement, its spec, bound names, or for
//                                         each child with a source of its own
//                                         (Python's `import a, b`) one import;
//                                         `#strip! @import.name` cuts the front
//                                         (Elixir's `alias A.B` binds `B`)
//   @import.name + @name                  a name an import gives, and the one its module has for
//                                         it: Solidity's `import {Till as Box}`
//   @import.part                          a part of a statement: with @import, its
//                                         names are the statement's; with
//                                         @import.name, a name it has. Where the statement
//                                         has several, each is one import
//   @import.names                         the list that the names stand in, beside the
//                                         list of the modules, each an @import.part: one
//                                         has the name at its place (Lua's
//                                         `local a, b = require("a"), require("b")`)
//   @import.wildcard                      the statement imports `spec.*` (Kotlin,
//                                         Java `a.b.*`: no node spells the star
//                                         with the path)
//   @import.reexport                      in place of @import: the statement
//                                         re-exports (`export * from`); its
//                                         names are exported, not bound. Without a source: what
//                                         others know the file's own names by, `open` of
//                                         `export { make as open }`, `return` of the `return Till`
//                                         that ends a file of Lua
//   @import.relative                      beside @import: the source is a path from the
//                                         file's own directory, whatever roots the language
//                                         has (Ruby's `require_relative`): Imports::kRelative
//   @import.project                       beside @import: the statement holds in
//                                         every file of the project (C# `global
//                                         using`, at a Rust crate's root `extern
//                                         crate`): Imports::project_wide
//   @test | @test.suite [+ @name]         a test or a test group
//   @test.named [+ @name]                 in place of @test, and over one on the
//                                         same node: only its name says so, and it
//                                         is one where its file's path agrees
//   @test + @test.title...                the test is a definition, a `function` named by
//                                         its titles joined by `.`, in place of any other
//                                         at its node (gtest's `TEST(Till, Opens)` is
//                                         `Till.Opens`). A @test at no definition, whose
//                                         @name is its title, is one by itself
//                                         (`it("opens", ...)`). TestKind::titled
//   @test + @test.fixture                 the type whose members the body of the test has
//                                         as its own: it is a member function of a class
//                                         derived from it (gtest's `TEST_F(Till, Opens)`).
//                                         Defs::receiver
//   @provider [+ @provider.name]          a function whose result a framework hands to who
//                                         names it: by its own name, or by the string a
//                                         pattern captures (pytest's `@fixture(name="till")`)
//   @provider.everywhere                  the same, to every test that sees it, whether it
//                                         names it or not (`autouse=True`)
//   @reference.provided + @name           names such a function where no code calls it: a
//                                         parameter of a test, `usefixtures("till")`. One in
//                                         a decorator is the decorated definition's.
//                                         kProvided
//   @reference.provided.not               a string with the names, comma separated, that
//                                         something else hands to the definition it decorates
//                                         (`parametrize("till,cash", ...)`) and to all in that;
//                                         where it decorates none, to all in the class or the
//                                         file around it (`pytestmark`)
//   @scope.file                           a region whose definitions are seen
//                                         by this file alone (C++ anonymous
//                                         namespace, `static` function):
//                                         Visibility::file
//   @scope.global                         a region whose definitions every file
//                                         sees without an import (TypeScript
//                                         `declare global`): Visibility::global
//   @scope.other_self                     a block whose `self` is not the class
//                                         around it (Ruby's `Class.new { }`,
//                                         `x.instance_eval { }`): a guarded
//                                         base taken in it is no enclosing
//                                         class's
//   @scope.receiver + @scope.receiver.callee   a block that may run on an object of its
//                                         own, on which its bare names are looked for
//                                         first: the type of the last parameter of the
//                                         function called there says whose (Kotlin's
//                                         `fun box(block: Box.() -> Unit)`)
//   @scope.receiver + @scope.receiver.type     the same of a named type: the body of
//                                         `object : Port { }`, of `fun Port.open()`
//   @definition.route + @route.<part>     a route and what it is made of
//                                         (docs/plugins/authoring.md, Routes);
//                                         parts: route_captures
//   @literal.<kind>                       a string worth linking; kind: one of
//                                         plugin::literal_kind_names
// Captures starting with `_` are predicate helpers. A `definition.`,
// `reference.` or `literal.` capture with an unknown suffix is a ConfigError
// when the language is first used.
#ifndef ULSP_ANALYSIS_EXTRACT_RULES_HPP
#define ULSP_ANALYSIS_EXTRACT_RULES_HPP

#include "analysis/extract/query_text.hpp"
#include "analysis/parse/query_runner.hpp"
#include "engine/plugin/compile_rules.hpp"
#include "engine/plugin/contract.hpp"
#include "engine/plugin/definition_kinds.hpp"
#include "engine/plugin/elsewhere.hpp"

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace ulsp::analysis::extract {

/// The kinds of a definition: the plugin API's list is the only one.
using DefKind = plugin::DefinitionKind;

/// `package`: visible in the package it is declared in (Swift `package`).
/// `file`: visible in its own file only (internal linkage), set by a
/// `@scope.file` capture; `global`: in every file without an import, set by
/// `@scope.global`. Neither comes from a keyword rule.
enum class Visibility : std::uint8_t {
    unspecified,
    public_,
    protected_,
    private_,
    internal,
    package,
    file,
    global
};

using plugin::Modifiers;

/// Modifier bits on a definition.
namespace modifier {
inline constexpr Modifiers static_ = Modifiers{1} << 0U;
inline constexpr Modifiers async_ = Modifiers{1} << 1U;
inline constexpr Modifiers abstract_ = Modifiers{1} << 2U;
inline constexpr Modifiers const_ = Modifiers{1} << 3U;
inline constexpr Modifiers exported = Modifiers{1} << 4U;
inline constexpr Modifiers override_ = Modifiers{1} << 5U;
inline constexpr Modifiers virtual_ = Modifiers{1} << 6U;
inline constexpr Modifiers final_ = Modifiers{1} << 7U;
inline constexpr Modifiers readonly_ = Modifiers{1} << 8U;
/// One part of several, each of which says so: C# `partial`, Kotlin `expect` and `actual`.
inline constexpr Modifiers partial = Modifiers{1} << 9U;
/// A method that a read calls: `get size()`, Python's `@property`. The type is the member's.
inline constexpr Modifiers getter = Modifiers{1} << 10U;
/// The ones a plugin keyword can name: the bits below this many.
inline constexpr unsigned count = 11;
/// Built only under a condition the build decides (Rust `#[cfg(...)]`): extraction
/// sets it from the item's attributes, no keyword does.
inline constexpr Modifiers conditional = Modifiers{1} << count;
/// A Rust module whose file a `#[path = ".."]` names (on it, or applied by a
/// `cfg_attr`): not the file its name and place would make it. Defs::receiver has the
/// path, where the attribute says it plainly.
inline constexpr Modifiers relocated = Modifiers{1} << (count + 1U);
/// An extension, called on a value of another type: Kotlin `fun C.apply()`, `fun <T>
/// Box<T>.size()`, C# `static void M(this C c)`, a Dart `extension on C` or Scala 3
/// `extension (c: C)` member. Set by @receiver; Defs::receiver names the type. Ruby: a
/// method in a block that runs on what no name tells (`Class.new do def f; end end`).
inline constexpr Modifiers receiver = Modifiers{1} << (count + 2U);
/// A Rust `macro_rules!` that writes no item into the block that calls it, as its rules
/// say: what else is in the block stays certain (extract/rust_macro_items.hpp).
inline constexpr Modifiers inert = Modifiers{1} << (count + 3U);
/// A parameter of a C# record with a base class (`record Item(int Id) : Base(Id)`):
/// the record's property unless a base has an accessible instance member of its
/// name. The resolver decides, binding `Base` as C# does; extraction sets it.
/// In Python an attribute that a class with a base assigns without a type: the base's, where
/// the body of that declares it. In Lua and Luau what the file puts into a table under its own
/// name (extract/lua_handed.hpp).
inline constexpr Modifiers handed = Modifiers{1} << (count + 4U);
/// A C struct, union or enum a `typedef` names too: `typedef struct node { ... } node;`,
/// `typedef struct { ... } pair;`. Without it, only `struct node` means it.
inline constexpr Modifiers typedef_ = Modifiers{1} << (count + 5U);
/// A Rust item a macro is given (FileFacts::given): whether it is built, and where, is the
/// macro's to say. The resolver asks its rules. In Python a class that a decorator is given, which
/// may make its constructor: `@dataclass`.
inline constexpr Modifiers given = Modifiers{1} << (count + 6U);
/// A Ruby method that runs a block it is given on another object than the block is written in
/// (extract/ruby_rebinds.hpp): `draw` of `routes.draw do ... end`.
inline constexpr Modifiers rebinds = Modifiers{1} << (count + 7U);
/// A PHP trait: its methods are those of the classes that use it, before what they inherit.
inline constexpr Modifiers mixin = Modifiers{1} << (count + 8U);
/// The program runs it without writing its name: an operator, a conversion, a destructor, Kotlin's
/// `operator fun`, Lua's `__index` (@definition.implicit). That nothing names it says
/// nothing of whether it is used, and the language finds it by its name.
inline constexpr Modifiers implicit = Modifiers{1} << (count + 9U);
/// A Kotlin extension of some values of its receiver's type alone: `fun List<Id>.cancel()`,
/// which a `List<Int>` has not; not `fun <T> List<T>.half()`.
inline constexpr Modifiers narrowed = Modifiers{1} << (count + 10U);
/// The place of the last of them: the next one goes behind it, and into the names
/// (vocabulary.cpp), which are checked against this.
inline constexpr unsigned last = count + 10U;
static_assert(last < std::numeric_limits<Modifiers>::digits, "widen plugin::Modifiers");
} // namespace modifier

/// A token in a definition's head (before its name) that sets visibility or modifiers.
struct KeywordRule {
    std::string token;
    Visibility visibility = Visibility::unspecified;
    Modifiers modifiers = 0;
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

/// What a bare name its file neither declares nor imports can mean in another
/// file; plugin::unseen_names_names says what each one is.
enum class UnseenNames : std::uint8_t {
    candidates,
    workspace,
    linker,
    module,
    es_module,
    package,
    namespace_
};

/// Which definitions code of any other language may use by their bare name;
/// plugin::foreign_names_names says what each one is.
enum class ForeignNames : std::uint8_t { none, linked, global };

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
    /// The methods of a type that run when an instance is made; "@type": the one
    /// named as its type. No extraction reads them: questions do.
    std::vector<std::string> constructors;
    /// What a library calls by name on a type that names no base for it. The same.
    std::vector<plugin::Contract> contracts;
    /// `#` of `Publish#call`, where `Publish.call` is another method; empty: no such notation.
    /// No extraction reads it: questions do.
    std::string instance_separator;
    DeclarationOrder declarations = DeclarationOrder::none;
    /// A bare `m()` inside a class may call the class's own `m`.
    bool implicit_self = false;
    /// A directory's files share one namespace (Go, JVM packages).
    bool directory_package = false;
    /// A value's member (`x.f`, `x->f`) is never a free function (C, C++).
    bool members_only = false;
    /// `x.f()` calls the function that the field `f` holds, where the type has no such method.
    bool callable_fields = false;
    UnseenNames unseen_names = UnseenNames::candidates;
    /// No extraction reads it: questions do.
    ForeignNames foreign_names = ForeignNames::none;
    /// What every file sees of the language and its runtime (`JSON`, `Array`): what a member is
    /// read of there is nothing of the workspace, unless something here declares the name.
    std::vector<std::string> globals;
    /// The `types` table's key: a name has a type only when every value given
    /// to it has that type (types::TypeRules::agreeing_writes).
    bool agreeing_writes = false;
    /// The languages that see each other's definitions have one (parse::Language::family);
    /// empty: this one alone. Neither says anything of what a file's facts are.
    std::string family;
    plugin::Elsewhere elsewhere;
};

/// Which definitions another file opens again (plugin.lua `reopened`). No extraction reads
/// them: questions do (engine/src/index/reopened.hpp).
struct ReopenedRules {
    std::vector<DefKind> kinds;
    /// Two that define a method of one name, or name two bases, are not one.
    bool apart_by_method = false;
    bool apart_by_base = false;
    /// Names of the files that mark a package, or how they end (`*.gemspec`).
    std::vector<std::string> package_files;
    /// A package below another is one of its own, not a part of the outer one.
    bool nested_packages = true;
};

struct ExtractionRules {
    /// Definitions and references; empty: the grammar's own tags.scm.
    QueryText tags_query;
    /// Extra patterns in the vocabulary above, run after tags.scm.
    QueryText facts_query;
    /// A locals query; backs `#is? local` / `#is-not? local` in tags and facts,
    /// and runs only when one of them uses it.
    QueryText locals_query;
    /// An injections query; regions in a registered language are extracted too.
    QueryText injections_query;
    /// Joins nested definition names into a qualified name.
    std::string qualifier = ".";
    /// The same between a `module` and what it holds (PHP `\`); empty: `qualifier`.
    std::string module_qualifier;

    /// What joins a definition of kind `owner` and one in it.
    const std::string& joint(DefKind owner) const {
        return owner == DefKind::module && !module_qualifier.empty() ? module_qualifier : qualifier;
    }

    /// `x.level = v` calls the method `level` plus this (Ruby `=`); empty: an
    /// assignment calls nothing.
    std::string setter_suffix;
    /// `[Audit]` may name the type `Audit` plus this (C# `Attribute`); empty: a decorator names
    /// what it writes.
    std::string attribute_suffix;
    std::vector<KeywordRule> keywords;
    /// Parent node types whose head tokens belong to the definition they wrap
    /// (`export_statement`, `decorated_definition`).
    std::vector<std::string> wrappers;
    /// Node types that stand beside a definition, before it, and are of its head (`annotation`).
    std::vector<std::string> annotations;
    /// Base names of the files whose `@provider`s every file of their directory and below it
    /// is handed (`conftest.py`); of any other file, those that import them.
    std::vector<std::string> provider_files;
    NameVisibility name_visibility = NameVisibility::none;
    ReceiverRules receivers;
    /// The `associations` table's: what `@reference.association.many` names, for one.
    std::vector<plugin::SingularEnding> singular;
    /// The `runs` table: which call is one of another method, too (kRun).
    std::vector<plugin::RunRule> runs;
    ReopenedRules reopened;
    std::uint32_t match_limit = parse::kDefaultMatchLimit;
};

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_RULES_HPP
