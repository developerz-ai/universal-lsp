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

#include "analysis/extract/arity.hpp"
#include "analysis/extract/cpp_facts.hpp"
#include "analysis/extract/skip_policy.hpp"
#include "analysis/extract/text_ref.hpp"
#include "analysis/extract/type_hints.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/support/on_demand.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <cstdint>
#include <memory_resource>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract {

struct Defs {
    std::vector<DefKind> kind;
    std::vector<StrRef> name;
    std::vector<StrRef> qualified_name;
    std::vector<Range> range;
    std::vector<Range> name_range;
    std::vector<Span> signature;
    std::vector<Span> doc;
    std::vector<Visibility> visibility;
    std::vector<Modifiers> modifiers;
    /// Enclosing definition, or kNone at top level.
    std::vector<std::uint32_t> parent;
    /// Declaration order among definitions sharing qualified name and kind (ADR 0009).
    std::vector<std::uint32_t> ordinal;
    /// Tier 3: a function's return type, a field's or variable's type, as a
    /// nominal name the file spells, a path through other files' members
    /// (TypeVia::member_path's), or kSelfType; empty when unknown.
    std::vector<StrRef> type;
    /// What tells a definition from another of its name by how it is called. A method's
    /// parameter types as spelled, `(int,String)`: Java (erased), C#, Kotlin, Swift with its
    /// labels and defaults (kAccepts), Go with its results behind them. In Swift and Kotlin of a
    /// function too, there of an alias its function type: `(suspend Box.()->Unit)`. Of a Rust
    /// method how it takes `self`,
    /// `(&self)`, of a macro what it makes of its items (extract/rust_macro_names.hpp). Of a C#
    /// `partial` type what it is given, `(K,V)`. Java, C#, Kotlin, Scala: of a constructor how many
    /// arguments it takes (`1-2`, `1-` with no most), of a type the same of the one its head
    /// declares, of a Java enum's constant how many it passes. In Elixir and Erlang, of a function
    /// how many it takes. Empty when that is not plainly said; absent when it is for all.
    std::vector<StrRef> parameters;
    /// Rust, C, C++: the block an item of a function is written in, which alone sees it
    /// (`fn run() { { fn g() {} } g(); }` calls no `g` of its own). TypeScript, JavaScript: the
    /// same of a callback's, which no definition is around, or one of several in a value, and
    /// itself where that is a value with a name of its own (`later(function open() {})`). Empty
    /// for an item in no block but the function's body; absent when every one is.
    std::vector<Span> block;
    /// An extension's receiver (modifier::receiver) as its file spells it, when one name
    /// does (`Store` of `fun Store.m()`, `this Store s`). The file a Rust module's
    /// `#[path]` names (modifier::relocated). The trait whose `impl` has a Rust item, `Load`
    /// of `impl Load for Store`; the protocol whose `defimpl` has an Elixir function. The type
    /// whose members a test's body has as its own (`@test.fixture`: `Till` of gtest's
    /// `TEST_F(Till, Opens)`). The object of a script's function (given_to). Else empty, or absent.
    std::vector<StrRef> receiver;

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
    /// `receiver_via` says; empty / none otherwise. On a base with no enclosing definition:
    /// the Ruby constant `C.prepend(M)` gives it to, via none. On a bare call in Ruby what the
    /// blocks around it are given to, `each draw`, via none (extract/ruby_rebinds.hpp). On an
    /// association what the model calls it, `cart` or `lines[]` (kSeveral), via none.
    std::vector<StrRef> receiver_type;
    std::vector<TypeVia> receiver_via;
    /// 1 for a base the class may not have: an `include` its body runs under a condition (Ruby
    /// `include M if x`, `@reference.inherit.guarded`), or one of its singleton class (`extend M if
    /// x`, `@reference.inherit.singleton.guarded`). C++: one that names a parameter of a template
    /// around the class (`struct D : B<T>`), in which a bare name is not looked up.
    std::vector<std::uint8_t> guarded;
    /// How the class around has a base (`Mixin`), with kMixinListed on it where the same call
    /// names another module after it. A base of the singleton class of the class around is credited
    /// to no definition (Ruby `extend M`, `self.extend M` in its body,
    /// `@reference.inherit.singleton`); `other.extend M` is none, being not that class's. Of a call
    /// in Elixir and Erlang the arguments and one (passed()), in C# and Kotlin the types it writes
    /// (kTypesWritten). Of a read behind_colons() and checked_against(), in Python and of a type
    /// kReadThere, kReadLate, elsewhere of one heads_own_block(). Of a base base_is_value().
    std::vector<std::uint8_t> mixin;

    Mixin mixed(std::uint32_t row) const {
        return static_cast<Mixin>(mixin[row] & ~(kMixinListed | kBaseValue));
    }

    /// Of a base of TypeScript or JavaScript: `B` of `class A extends B`, no type but a value.
    bool base_is_value(std::uint32_t row) const { return (mixin[row] & kBaseValue) != 0; }

    /// Of a read there, by the same mark: `B` of `desk instanceof B`.
    bool checked_against(std::uint32_t row) const {
        return context[row] == RefContext::read && (mixin[row] & kBaseValue) != 0;
    }

    /// `include A, B`: A stands before B, where two calls have it the other way round.
    bool mixin_listed(std::uint32_t row) const { return (mixin[row] & kMixinListed) != 0; }

    /// How many arguments call `row` passes, of a language where that says which function of the
    /// name is meant (named_by_arity); nullopt where it is not told. Not to be asked of one that
    /// has kTypesWritten there: up to 254 are told, so no bit is left to tell the two apart.
    std::optional<std::uint8_t> passed(std::uint32_t row) const {
        const auto of = mixin[row];
        const bool told = context[row] == RefContext::call && of != 0;
        return told ? std::optional(static_cast<std::uint8_t>(of - 1)) : std::nullopt;
    }

    /// Whether read `row` of Java or Kotlin is the name in `this::size`, `Till::size` or `::size`.
    bool behind_colons(std::uint32_t row) const {
        return context[row] == RefContext::read && mixin[row] != 0;
    }

    std::size_t size() const noexcept { return context.size(); }
};

/// Parameter declarations (Python): what a call's keyword label can bind, and what a read inside
/// the function is bound by. Deliberately not definitions: a definition costs a symbol row, a graph
/// node and search postings, and django declares ~44k parameters (docs/engine/performance.md).
struct Params {
    /// The declaring function or method's definition row.
    std::vector<std::uint32_t> owner;
    std::vector<StrRef> name;
    std::vector<Span> span; // the name's bytes
    /// kByLabel when a keyword label can bind it: not positional-only, not a collector. kCalledOn
    /// of `cls` where it is what its method is called on (python_cls.hpp).
    std::vector<std::uint8_t> keyword;
    static constexpr std::uint8_t kByLabel = 1, kCalledOn = 2;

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

/// In Imports::exported_names: no export of the module, all of it.
inline constexpr std::string_view kWholeModule = "*";

struct Imports {
    /// The module spec as written, quotes removed: "./util", "std::io", "os.path".
    std::vector<StrRef> spec;
    /// The statement; of `import a, b` and `const a = require("a"), b = require("b")`, which are
    /// a row for each module, the part that names this one.
    std::vector<Range> range;
    /// Bound names of import i: bound_names[first_bound[i] .. first_bound[i] + bound_count[i]).
    std::vector<std::uint32_t> first_bound;
    std::vector<std::uint32_t> bound_count;
    std::vector<StrRef> bound_names;
    /// Per bound name, what the module calls it (`f` of `import { f as run }`, `g`
    /// of `import { g }`, `default` of `import { default as h }`), kWholeModule for the
    /// module itself (`import * as ns`, `export * as ns from`). Empty for an unnamed
    /// default import (`import d from`: kDefault), for `const ns = require()`, or when `spec`
    /// says it: Python and ECMAScript only, and `C` of Solidity's `import {C as K}`.
    std::vector<StrRef> exported_names;
    /// 1 when the statement re-exports what it names (`export * from`,
    /// `export { a } from`): part of the file's export surface, not a binding.
    std::vector<std::uint8_t> reexport;
    /// kConditional when an attribute may leave the statement out of the build (Rust
    /// `#[cfg(..)] use a::f;`): what it binds may be another's in some builds. kGiven when a
    /// macro is given it (FileFacts::given), which may too. kCalled of ECMAScript's
    /// `import("bun")`: a call or a type, no statement. kDefault of its `import d from "bun"`: a
    /// name with none in `exported_names` is the module's default. kRelative of a path from no root
    /// (Ruby's `require_relative`). kInBlock of Lua's `require "more"` that binds no name and
    /// is no statement of the file's own, but in a function, an `if` or another expression: it may
    /// never run, and `visible` is the whole file.
    std::vector<std::uint8_t> conditional;
    static constexpr std::uint8_t kConditional = 1, kGiven = 2, kCalled = 4;
    static constexpr std::uint8_t kDefault = 8, kRelative = 16, kInBlock = 32;
    /// The module a restricted re-export shows its names in, as a Rust path: `super` for
    /// `pub(super) use`, `crate::a` for `pub(in crate::a) use`. Empty for any other statement.
    std::vector<StrRef> restriction;
    /// Where the statement is visible: the block, function body or class it is
    /// in (extract/import_scopes.cpp). Empty: the whole file, or a namespace's
    /// (C#, PHP), which the resolver reads from the definitions. What it binds
    /// is visible where bound_visible says.
    std::vector<Span> visible;
    /// Per bound name, where it is visible: the statement's `visible`, but for a Python name that
    /// the function around declares `global` (the whole file) or `nonlocal` (the function outside).
    std::vector<Span> bound_visible;
    /// 1 when the statement holds in every file of the project (C# `global using`).
    std::vector<std::uint8_t> project_wide;

    std::size_t size() const noexcept { return spec.size(); }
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

/// Rust: the calls of a macro that are given items, `cfg_net! { pub fn connect() {} }`, where
/// an item may stand. What they hold is defined in the file as its other items are; those the
/// macro is given itself have modifier::given (an `impl` has, its methods have not), and so
/// has what an `extern` block holds, for that is the module's. What the macro makes of them its
/// rules say (rust_hands_on), and it may be another file's. In document order.
struct GivenItems {
    /// Between the brackets of the call.
    std::vector<Span> text;
    /// The macro as written: `cfg_net`, `loom::thread_local`.
    std::vector<StrRef> macro;
    /// The call this one is an item of, or kNone.
    std::vector<std::uint32_t> outer;

    std::size_t size() const noexcept { return text.size(); }

    /// The innermost call around byte `at`, or kNone.
    std::uint32_t around(std::uint32_t at) const;
};

struct TestMarkers {
    std::vector<TestKind> kind;
    std::vector<StrRef> name;
    std::vector<Range> range;
    /// The definition the marker is on, or kNone (e.g. `it("…", () => …)`).
    std::vector<std::uint32_t> def;

    std::size_t size() const noexcept { return kind.size(); }
};

/// The language of files that are read, not run: all the code in one is examples.
inline constexpr std::string_view kDocument = "markdown";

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
    /// These, `routes` and `code_spans` too: empty, and one pointer wide, for the files that have
    /// none, which are most. A daemon holds the facts of each file, and a column is 24 bytes.
    OnDemand<NamespaceDirectives> namespace_directives;
    OnDemand<NamespaceAliases> namespace_aliases;
    OnDemand<CppFacts> cpp;
    OnDemand<Arity> arity;
    Literals literals;
    TestMarkers tests;
    OnDemand<Routes> routes;
    Bindings bindings;
    OnDemand<CodeSpans> code_spans;
    /// Rust: the blocks that call a macro where an item may stand, which may write any
    /// item into them (rust_attributes.hpp), sorted; one row per block and name. A call among
    /// the items of a module is a row of its own, an empty span where it begins.
    std::vector<Span> macro_blocks;
    /// The name of the macro called, when it may write no item: a standard one's
    /// (`println`), or a bare one's given no word that declares one; empty for any other.
    std::vector<StrRef> macro_names;
    OnDemand<GivenItems> given;
    /// The code a file shows and does not run, in document order, and its language: each fence
    /// of Markdown in a language ulsp reads, and each program that code quotes in a string
    /// (`#set! injection.apart`). A name of one is nothing in another's. Those of one program
    /// share one string, and no other has it: quoted_at() tells programs apart by its place.
    std::vector<Span> snippets;
    std::vector<StrRef> snippet_languages;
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

    /// Imports and exports nothing. In TypeScript and JavaScript such a file is a script, and
    /// what it declares every file sees; any other is a module. What a `declare module "bun" { }`
    /// or a namespace of it imports and exports is that one's, and `import("bun")` is a call.
    bool is_script() const;

    /// The `declare module "bun" { }` of TypeScript that `def` is, or stands in: no name of the
    /// file, but of the module that an import calls so. kNone for none.
    std::uint32_t ambient_module(std::uint32_t def) const;

    /// What an `export default` of TypeScript and JavaScript declares where it stands, ascending:
    /// of `export default function open() {}` a module hands out its default, and no `open`.
    std::vector<std::uint32_t> declared_defaults() const;

    /// Defs::block of `def`: empty when the whole of its parent sees it.
    Span block_of(std::uint32_t def) const { return defs.block.empty() ? Span{} : defs.block[def]; }

    /// The name that reference `ref` writes: `Till` of PHP's `B\Till`, which is one reference.
    std::string_view written(std::uint32_t ref) const {
        const auto name = str(refs.name[ref]);
        return language == "php" ? name.substr(name.rfind('\\') + 1) : name; // npos + 1 is 0
    }

    /// Defs::receiver of `def`: empty when it names none.
    std::string_view receiver_of(std::uint32_t def) const {
        return defs.receiver.empty() ? std::string_view{} : str(defs.receiver[def]);
    }

    /// Defs::parameters of `def`, whichever it says; empty when it is not told.
    std::string_view called_with(std::uint32_t def) const {
        return defs.parameters.empty() ? std::string_view{} : str(defs.parameters[def]);
    }

    /// The types of a method's parameters, in brackets, without what they accept (kAccepts).
    std::string_view parameters_of(std::uint32_t def) const {
        const auto said = called_with(def);
        return said.starts_with('(') ? said.substr(0, said.find(kAccepts)) : std::string_view{};
    }

    /// How many arguments a constructor takes, or an enum's constant passes; in the languages of
    /// named_by_arity() a function.
    std::string_view arguments_of(std::uint32_t def) const {
        const auto said = called_with(def);
        return said.starts_with('(') || said.starts_with(kAccepts) ? std::string_view{} : said;
    }

    /// The language of what is at byte `at`: its snippet's, or the file's own.
    std::string_view language_at(std::uint32_t at) const;

    /// Which program quoted in a string of this one (`<<~RUBY` in a test) byte `at` is in; kNone
    /// in the file's own code, and in a document, whose snippets are all the code it has.
    std::uint32_t quoted_at(std::uint32_t at) const;
    /// The text of that program around `at`; empty where quoted_at() has none.
    Span quote_around(std::uint32_t at) const;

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

/// The innermost definition around byte `at`, or kNone, by the parents: behind a member that stands
/// in a method (`self.x = x`) it is the class. DefinitionsAround tells of any place.
std::uint32_t definition_at(const FileFacts& facts, std::uint32_t at);

/// The least and the most arguments a function takes.
struct Takes {
    unsigned least = 0;
    unsigned most = 0;
};

/// How many `def` takes, where that is part of its name (named_by_arity); nullopt where the
/// file does not say it plainly, and for what is no function.
std::optional<Takes> takes_of(const FileFacts& facts, std::uint32_t def);

/// Declared in a class body (a C++ `virtual f() = 0;` is a function there).
bool in_class(const FileFacts& facts, std::uint32_t def);
/// The definitions that are tests by their titles (TestKind::titled), sorted.
std::vector<std::uint32_t> titled_tests(const FileFacts& facts);

/// A method, a field or a type's constant: reached through a receiver or an
/// implicit one. No Ruby constant, which every scope around it shows, and no
/// enum's member: a bare name reaches one in C, in a Java `case`, in OCaml.
bool is_member(const FileFacts& facts, std::uint32_t def);

struct DefExtents; // extract/def_extents.hpp

struct ExtractContext {
    /// Resolves injected languages; injections are skipped when null.
    const parse::LanguageRegistry* registry = nullptr;
    std::stop_token stop;
    /// Scratch for the job (normally the job's ArenaScope); must outlive the call.
    std::pmr::memory_resource* scratch = std::pmr::get_default_resource();
    SkipPolicy skip;
    /// Where to put the words of the file's code (extract/code_words.hpp); null: nowhere.
    /// Left as it is for a file that is not parsed.
    std::string* words = nullptr;
    /// The same for where its prose is (extract/prose.hpp). Not of a page, nor of Rust.
    std::string* prose = nullptr;
    /// Where to put what belongs to each definition; null: nowhere. An edit asks for definitions
    /// alone: `type` columns stay empty, but for DefExtents::types.
    DefExtents* extents = nullptr;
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
