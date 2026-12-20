// FileFacts: everything one file says about itself, extracted without looking
// at any other file. A pure function of (bytes, language: grammar + rules) —
// which is what lets facts_cache key it by content hash and extractor version.
//
// Layout is struct-of-arrays: one column per field, row i of every column in a
// table is one entity. Strings live once in `strings` and are referenced by
// StrRef; identical names are interned during extraction.
//
// Definitions are in document order (start asc, enclosing before enclosed), so
// `defs.parent` — the outline tree — always points backwards.
#ifndef ULSP_ANALYSIS_EXTRACT_FILE_FACTS_HPP
#define ULSP_ANALYSIS_EXTRACT_FILE_FACTS_HPP

#include "analysis/extract/skip_policy.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/support/on_demand.hpp"
#include "engine/core/error.hpp"

#include <cstdint>
#include <limits>
#include <memory_resource>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract {

inline constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

struct StrRef {
    std::uint32_t offset = 0;
    std::uint32_t length = 0;
};

/// Byte span [begin, end) in the file. begin == end: absent.
struct Span {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;

    bool empty() const noexcept { return begin == end; }

    friend constexpr bool operator==(Span, Span) noexcept = default;
};

/// A span plus its 0-based line/column start and end (columns in bytes —
/// the internal encoding; UTF-16 exists only at the wire).
struct Range {
    Span bytes;
    std::uint32_t start_line = 0;
    std::uint32_t start_col = 0;
    std::uint32_t end_line = 0;
    std::uint32_t end_col = 0;
};

/// How to read a Tier 3 type hint (types/annotate.hpp).
enum class TypeVia : std::uint8_t {
    none,
    /// The text names a type as the file spells it: `Store`.
    type,
    /// The text names a callee this file does not define: the type is what
    /// that function returns (its `Defs::type`, wherever it resolves).
    call_result,
    /// The text is a path through types from other files (types::FileTypes::
    /// foreign_path): `Repo find()` is what `find` of `Repo` returns, and
    /// `Repo . build()` what `build` of the class itself does. C++: an
    /// expression (src/extract/cpp_types.hpp) of what the member is called on.
    member_path,
};

/// The step of a member path that is the class itself, not an instance.
inline constexpr std::string_view kClassItself = ".";
/// The receiver of a Java `case NAME:` when the type switched over is not told: NAME is
/// a member of some enum, or a constant in view.
inline constexpr std::string_view kCaseLabel = "?case";
/// The receiver type of a member whose owner the type does not decide: a C++ `#if`
/// gives the value two, a Kotlin `T?` may take an extension instead.
inline constexpr std::string_view kUndecided = "?";
/// The `Defs::type` of a method that returns the object it is called on.
inline constexpr std::string_view kSelfType = "self";

struct Defs {
    std::vector<DefKind> kind;
    std::vector<StrRef> name;
    std::vector<StrRef> qualified_name;
    std::vector<Range> range;
    std::vector<Range> name_range;
    std::vector<Span> signature;
    std::vector<Span> doc;
    std::vector<Visibility> visibility;
    std::vector<std::uint16_t> modifiers;
    /// Enclosing definition, or kNone at top level.
    std::vector<std::uint32_t> parent;
    /// Declaration order among definitions sharing qualified name and kind (ADR 0009).
    std::vector<std::uint32_t> ordinal;
    /// Tier 3: a function's return type, a field's or variable's type, as a
    /// nominal name the file spells, a path through other files' members
    /// (TypeVia::member_path's), or kSelfType; empty when unknown.
    std::vector<StrRef> type;
    /// Erased Java static method parameters. Absent for other languages.
    std::vector<StrRef> static_parameters;
    /// Rust: the block an item of a function is written in, which alone sees it
    /// (`fn run() { { fn g() {} } g(); }` calls no `g` of its own). Empty for an item
    /// in no block; absent when every one is.
    std::vector<Span> block;

    std::size_t size() const noexcept { return kind.size(); }
};

/// C++ `void Owner::name() {}`, at file scope or in a namespace around its
/// owner, which may be a class or a namespace.
inline bool cpp_out_of_line(const Defs& defs, std::uint32_t def) {
    const auto parent = defs.parent[def];
    return defs.kind[def] == DefKind::method &&
           (parent == kNone || defs.kind[parent] == DefKind::module);
}

struct Refs {
    std::vector<RefContext> context;
    std::vector<StrRef> name;
    std::vector<Range> range;
    /// Innermost definition containing the reference, or kNone.
    std::vector<std::uint32_t> enclosing;
    /// Reference rows naming a keyword argument, sorted.
    std::vector<std::uint32_t> keyword_labels;
    /// The owning call reference per label, or kNone when the callee is unknown.
    std::vector<std::uint32_t> keyword_calls;
    /// Null for an ordinary reference; otherwise the call row or kNone.
    const std::uint32_t* keyword_owner(std::uint32_t ref) const noexcept;
    /// What a member access hangs off (`obj` in `obj.m()`, `Mod` in `Mod::m`),
    /// read lexically; `?` for an expression receiver, empty for none.
    std::vector<StrRef> receiver;
    /// 1 when the receiver is a path qualifier (`Mod::m`, `Type::m`), not a
    /// value: it names where `m` lives, so an unresolved one is unknown, never
    /// "any type with an m".
    std::vector<std::uint8_t> receiver_is_path;
    /// Tier 3: the receiver's type when the type engine proved it, read as
    /// `receiver_via` says; empty / none otherwise.
    std::vector<StrRef> receiver_type;
    std::vector<TypeVia> receiver_via;
    /// 1 for a base the class may not have: an `include` its body runs under a
    /// condition (Ruby `include M if x`, `@reference.inherit.guarded`), or one of
    /// its singleton class (`extend M if x`, `@reference.inherit.singleton.guarded`).
    std::vector<std::uint8_t> guarded;
    /// 1 for a base of the singleton class of the class around, credited to no
    /// definition (Ruby `extend M`, `self.extend M` in its body,
    /// `@reference.inherit.singleton`). 0 for any other: `other.extend M` is not
    /// that class's.
    std::vector<std::uint8_t> singleton;

    std::size_t size() const noexcept { return context.size(); }
};

/// Parameter declarations (Python): what a call's keyword label can bind, and
/// what a read inside the function is bound by. Deliberately not definitions:
/// a definition costs a symbol row, a graph node and search postings, and
/// django declares ~44k parameters (docs/engine/performance.md).
struct Params {
    /// The declaring function or method's definition row.
    std::vector<std::uint32_t> owner;
    std::vector<StrRef> name;
    /// The name's bytes.
    std::vector<Span> span;
    /// 1 when a keyword label can bind it: not positional-only, not a collector.
    std::vector<std::uint8_t> keyword;

    std::size_t size() const noexcept { return owner.size(); }
};

/// Lexical type bindings for receiver typing (P1.5): `x = new Foo()`, `x: Foo`,
/// `Foo x`. `type` is the type's name as written, unresolved.
struct Bindings {
    std::vector<StrRef> name;
    std::vector<StrRef> type;
    /// Where the name is visible: the enclosing definition (a class for
    /// `self.x = ...` fields), or kNone at top level.
    std::vector<std::uint32_t> scope;
    /// C++: byte offset of the type's name, the place it is looked up from.
    /// Absent for other languages.
    std::vector<std::uint32_t> at;
    /// The closure or block that declares the name, empty when all of `scope`
    /// sees it. Absent when that is so for every binding.
    std::vector<Span> region;

    std::size_t size() const noexcept { return name.size(); }
};

/// The binding a name has at one place (FileFacts::binding_at).
struct VisibleBinding {
    /// The row in Bindings; empty also when one block gives the name two types,
    /// or when the one there has none.
    std::optional<std::uint32_t> row;
    /// Some binding of the name is visible there, whichever it is.
    bool visible = false;
};

struct Imports {
    /// The module spec as written, quotes removed: "./util", "std::io", "os.path".
    std::vector<StrRef> spec;
    std::vector<Range> range;
    /// Bound names of import i: bound_names[first_bound[i] .. first_bound[i] + bound_count[i]).
    std::vector<std::uint32_t> first_bound;
    std::vector<std::uint32_t> bound_count;
    std::vector<StrRef> bound_names;
    /// Per bound name, what the module calls it (`f` of `import { f as run }`, `g`
    /// of `import { g }`, `default` of `import { default as h }`). Empty when the name
    /// is the module itself (`import * as ns`), an unnamed default import (`import d
    /// from`), or when `spec` says it: Python and ECMAScript only.
    std::vector<StrRef> exported_names;
    /// 1 when the statement re-exports what it names (`export * from`,
    /// `export { a } from`): part of the file's export surface, not a binding.
    std::vector<std::uint8_t> reexport;
    /// 1 when an attribute may leave the statement out of the build (Rust
    /// `#[cfg(..)] use a::f;`): what it binds may be another's in some builds.
    std::vector<std::uint8_t> conditional;
    /// The module a restricted re-export shows its names in, as a Rust path:
    /// `super` for `pub(super) use`, `crate::a` for `pub(in crate::a) use`. Empty
    /// for any other statement, `pub(self) use` too (a private one).
    std::vector<StrRef> restriction;
    /// Where the statement is visible: the block, function body or class it is
    /// in (extract/import_scopes.cpp). Empty: the whole file, or a namespace's
    /// (C#, PHP), which the resolver reads from the definitions. What it binds
    /// is visible where bound_visible says.
    std::vector<Span> visible;
    /// Per bound name, where it is visible: the statement's `visible`, but for a
    /// Python name declared `global` (the whole file) or `nonlocal` (the
    /// function around) in the function the statement is in.
    std::vector<Span> bound_visible;

    std::size_t size() const noexcept { return spec.size(); }
};

/// The C++ scope a declaration sits in. Preprocessor branches and linkage
/// specifications are transparent: neither is a scope.
enum class CppScope : std::uint8_t {
    file,
    /// A named namespace: the same scope wherever it is reopened.
    space,
    anonymous,
    /// A class body.
    type,
    /// Function, lambda, statement, template parameters.
    block,
};

/// C++ using-directives as written, with the scope each one sits in.
struct NamespaceDirectives {
    std::vector<StrRef> name;
    std::vector<Span> statement;
    std::vector<Span> scope;
    std::vector<CppScope> scope_kind;

    std::size_t size() const noexcept { return name.size(); }
};

/// A C++ namespace alias as written (`namespace fs = lib;`). The target is the
/// spelled path, resolved where the alias is declared, never where it is used.
struct NamespaceAliases {
    std::vector<StrRef> name;
    std::vector<StrRef> target;
    std::vector<Span> statement;
    std::vector<Span> scope;
    std::vector<CppScope> scope_kind;

    std::size_t size() const noexcept { return name.size(); }
};

/// `using a::f;` and `using enum E;`. An unscoped `enum E { red };` counts as
/// the latter: it declares its enumerators in the scope around it.
struct UsingDeclarations {
    std::vector<StrRef> path;
    std::vector<Span> statement;
    std::vector<Span> scope;
    std::vector<CppScope> scope_kind;
    /// 1: every enumerator of the enum `path`; 0: the name `path` ends in.
    std::vector<std::uint8_t> enumerators;

    std::size_t size() const noexcept { return path.size(); }
};

/// Names C++ declares that are no definition row (type aliases, variables,
/// fields, parameters): they hide a same-named definition further out. A block
/// scope's are kept only when a reference binds to them.
struct HiddenNames {
    std::vector<StrRef> name;
    /// Where the name becomes visible.
    std::vector<std::uint32_t> at;
    std::vector<Span> scope;
    std::vector<CppScope> scope_kind;
    /// A field's type as src/extract/cpp_types.hpp spells it; `=` with the type
    /// an alias outside functions stands for, alone for a template parameter and
    /// an alias that is not told; empty for the other names.
    std::vector<StrRef> type;

    std::size_t size() const noexcept { return name.size(); }
};

/// In CppArity: a parameter list that takes any number of further arguments.
inline constexpr std::uint8_t kAnyArity = 255;
/// In CppArity: an `#if` decides which parameters there are.
inline constexpr std::uint32_t kUnknownParameters = 0;

/// What else tells a declaration of a C++ function from another.
namespace cpp_shape {
/// Defined here, not only declared.
inline constexpr std::uint8_t body = 1;
/// C: `static`. A C++ one is Visibility::file.
inline constexpr std::uint8_t internal = 2;
} // namespace cpp_shape

/// How many arguments calls pass and functions take. A row the syntax does not
/// settle (a pack, an error between the parentheses) is absent: unknown.
struct CppArity {
    /// Call reference rows, sorted, and the arguments each passes.
    std::vector<std::uint32_t> call;
    std::vector<std::uint8_t> passed;
    /// Function and method definition rows, sorted, and the arguments each
    /// needs and takes; `most` is kAnyArity for `...` and parameter packs.
    std::vector<std::uint32_t> function;
    std::vector<std::uint8_t> least;
    std::vector<std::uint8_t> most;
    /// A hash of the parameter types as spelled, and of a member's `const`, `&`
    /// and a template's head (no parameter names) and result: two functions of one name with other
    /// ones are overloads, or one spelled two ways.
    std::vector<std::uint32_t> parameters;
    /// cpp_shape bits.
    std::vector<std::uint8_t> shape;
};

/// What C++ name lookup needs of a file beyond its definitions and references.
struct CppFacts {
    UsingDeclarations usings;
    HiddenNames hidden;
    /// Macros the file defines (not its include guard), and where.
    std::vector<StrRef> macro;
    std::vector<std::uint32_t> macro_at;
    /// Every `#if`, `#elif` and `#else` branch, nested ones too, by where it
    /// begins; the include guard's excepted. Branches of one `#if` touch, and
    /// its `#endif` is in none.
    std::vector<Span> conditionals;
    /// A hash of what has to hold for each of them, as spelled: two `#if A` of
    /// one translation unit are both read, or neither.
    std::vector<std::uint32_t> condition;
    /// Definition rows of inline namespaces, sorted.
    std::vector<std::uint32_t> inline_namespaces;
    /// Argument-dependent lookup: (call reference row, a class-typed
    /// argument's type as spelled), sorted by row; `?` for an argument whose
    /// type the file does not show.
    std::vector<std::uint32_t> argument_call;
    std::vector<StrRef> argument_type;
    CppArity arity;
    /// Rows of the `#include <...>`s among the imports, sorted; the others are
    /// quoted.
    std::vector<std::uint32_t> angled;
    /// `#pragma once` or an include guard: a second #include adds nothing.
    bool include_once = false;
};

/// Plugin-declared string literals (`@literal.<label>`): routes, env vars, table names.
struct Literals {
    std::vector<StrRef> label;
    /// The literal's content, quotes removed.
    std::vector<StrRef> value;
    std::vector<Range> range;

    std::size_t size() const noexcept { return label.size(); }
};

/// Inline code spans of a Markdown file's prose, table cells included, in
/// document order: what a doc names. Absent for other languages.
struct CodeSpans {
    /// Without the backticks, trimmed, line ends as spaces.
    std::vector<StrRef> text;
    /// 0-based.
    std::vector<std::uint32_t> line;
    /// The nearest heading above (`## Title`), empty before the first.
    std::vector<StrRef> section;

    std::size_t size() const noexcept { return text.size(); }
};

/// Routes whose handler no reference names: the definition a route decorates,
/// or an action spelled as a controller and a word (`users#show`).
struct Routes {
    /// The route's definition row.
    std::vector<std::uint32_t> def;
    /// The definition it decorates, or kNone.
    std::vector<std::uint32_t> handler;
    /// Else a type, as the language spells it (Ruby `::UsersController`), and
    /// its method; no method: the type itself serves.
    std::vector<StrRef> controller;
    std::vector<StrRef> action;
    /// 1 when the source names both; 0: a naming convention made them.
    std::vector<std::uint8_t> exact;

    std::size_t size() const noexcept { return def.size(); }
};

struct TestMarkers {
    std::vector<TestKind> kind;
    std::vector<StrRef> name;
    std::vector<Range> range;
    /// The definition the marker is on, or kNone (e.g. `it("…", () => …)`).
    std::vector<std::uint32_t> def;

    std::size_t size() const noexcept { return kind.size(); }
};

struct FileFacts {
    std::string language;
    std::string package;
    std::string strings;
    Defs defs;
    Refs refs;
    /// In document order, so `owner` is non-decreasing (a nested function's
    /// parameters follow its parent's).
    Params params;
    Imports imports;
    NamespaceDirectives namespace_directives;
    NamespaceAliases namespace_aliases;
    /// Empty, and one pointer wide, for every other language.
    OnDemand<CppFacts> cpp;
    Literals literals;
    TestMarkers tests;
    Routes routes;
    Bindings bindings;
    CodeSpans code_spans;
    /// Rust: the blocks that call a macro where an item may stand, which may write any
    /// item into them (rust_attributes.hpp), sorted; one row per block and name.
    std::vector<Span> macro_blocks;
    /// The name of the macro called, when it may be a standard one that writes no item
    /// (`println`); empty for any other.
    std::vector<StrRef> macro_names;
    /// A query hit its match limit, or a bound on what a file may give (its
    /// routes) cut it: some facts are missing.
    bool partial = false;
    /// The tree contains ERROR or MISSING nodes.
    bool syntax_errors = false;
    /// Not parsed at all; `skip` says why.
    bool unparsed = false;
    /// C++: a directive the extractor cannot read through (a digraph or
    /// spliced directive, an include path that is a macro). What the file
    /// declares, or what it includes, is then not certain.
    bool cpp_preproc_sensitive = false;
    SkipReason skip = SkipReason::none;

    std::string_view str(StrRef ref) const {
        return std::string_view(strings).substr(ref.offset, ref.length);
    }

    /// Defs::block of `def`: empty when the whole of its parent sees it.
    Span block_of(std::uint32_t def) const { return defs.block.empty() ? Span{} : defs.block[def]; }

    std::string_view static_parameters(std::uint32_t def) const {
        return defs.static_parameters.empty() ? std::string_view{}
                                              : str(defs.static_parameters[def]);
    }

    /// The parameter `owner` declares named `name`, or kNone.
    std::uint32_t parameter(std::uint32_t owner, std::string_view name) const noexcept;

    /// Which of `rows`, the bindings of one name, is seen at byte `offset` in
    /// definition `enclosing` (or kNone): the innermost scope's, and in one
    /// function the innermost block's or closure's.
    VisibleBinding binding_at(std::span<const std::uint32_t> rows, std::uint32_t enclosing,
                              std::uint32_t offset) const;

    /// Heap bytes held (capacity, not size): what a cache charges for this entry.
    std::size_t memory_bytes() const noexcept;
};

struct ExtractContext {
    /// Resolves injected languages; injections are skipped when null.
    const parse::LanguageRegistry* registry = nullptr;
    std::stop_token stop;
    /// Scratch for the job (normally the job's ArenaScope); must outlive the call.
    std::pmr::memory_resource* scratch = std::pmr::get_default_resource();
    SkipPolicy skip;
};

/// Parses `bytes` and extracts. Skipped input (skip_policy) yields an
/// `unparsed` FileFacts with its reason. Fails with `Cancelled` on stop.
core::Result<FileFacts> extract_file_facts(const parse::Language& language, std::string_view bytes,
                                           const ExtractContext& context);

/// Extracts from a tree the caller already holds (an interactive document).
core::Result<FileFacts> extract_from_tree(const parse::Language& language, const TSTree* tree,
                                          std::string_view bytes, const ExtractContext& context);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_FILE_FACTS_HPP
