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
#include "engine/core/error.hpp"

#include <cstdint>
#include <limits>
#include <memory_resource>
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
    /// foreign_path): `Repo find()` is what `find` of `Repo` returns.
    member_path,
};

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
    /// nominal name the file spells; empty when unknown.
    std::vector<StrRef> type;
    /// Definition rows eligible to receive a named argument, sorted.
    std::vector<std::uint32_t> keyword_parameters;
    /// Erased Java static method parameters. Absent for other languages.
    std::vector<StrRef> static_parameters;

    std::size_t size() const noexcept { return kind.size(); }
};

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

    std::size_t size() const noexcept { return context.size(); }
};

/// Lexical type bindings for receiver typing (P1.5): `x = new Foo()`, `x: Foo`,
/// `Foo x`. `type` is the type's name as written, unresolved.
struct Bindings {
    std::vector<StrRef> name;
    std::vector<StrRef> type;
    /// Where the name is visible: the enclosing definition (a class for
    /// `self.x = ...` fields), or kNone at top level.
    std::vector<std::uint32_t> scope;

    std::size_t size() const noexcept { return name.size(); }
};

struct Imports {
    /// The module spec as written, quotes removed: "./util", "std::io", "os.path".
    std::vector<StrRef> spec;
    std::vector<Range> range;
    /// Bound names of import i: bound_names[first_bound[i] .. first_bound[i] + bound_count[i]).
    std::vector<std::uint32_t> first_bound;
    std::vector<std::uint32_t> bound_count;
    std::vector<StrRef> bound_names;
    /// 1 when the statement re-exports what it names (`export * from`,
    /// `export { a } from`): part of the file's export surface, not a binding.
    std::vector<std::uint8_t> reexport;

    std::size_t size() const noexcept { return spec.size(); }
};

/// A C++ using-directive as written. Its lexical container is recorded by
/// byte span, including anonymous namespaces and compound statements.
struct NamespaceDirectives {
    std::vector<StrRef> name;
    std::vector<Span> statement;
    std::vector<Span> scope;
    /// Reference rows eligible for the single-directive same-file lookup.
    std::vector<std::uint32_t> signature_types;

    std::size_t size() const noexcept { return name.size(); }
};

/// C++ namespace alias: namespace fs = std::filesystem;
struct NamespaceAlias {
    std::vector<StrRef> alias_name;       // The alias name (e.g., "fs")
    std::vector<StrRef> target_namespace; // The target namespace (e.g., "std::filesystem")
    std::vector<Span> range;

    std::size_t size() const noexcept { return alias_name.size(); }
};

/// C++ inline namespace: inline namespace v1 { ... }
struct InlineNamespace {
    std::vector<StrRef> namespace_name; // The containing namespace (e.g., "a")
    std::vector<StrRef> inline_keyword; // The "inline" keyword (always "inline")
    std::vector<Span> range;

    std::size_t size() const noexcept { return namespace_name.size(); }
};

/// C++ using-enum declaration: using enum E;
struct UsingEnum {
    std::vector<StrRef> enum_name; // The enum name (e.g., "base::E")
    std::vector<Span> range;
    std::vector<std::uint32_t> scope_def; // The class/enum scope this appears in

    std::size_t size() const noexcept { return enum_name.size(); }
};

/// C++ class-scope using declaration: using Base::f;
struct ClassScopeUsingDecl {
    std::vector<StrRef> target_name; // The target being brought in (e.g., "Base::f")
    std::vector<Span> range;
    std::vector<std::uint32_t> scope_def; // The class scope this appears in

    std::size_t size() const noexcept { return target_name.size(); }
};

/// C++ block-scope using directive/declaration (in functions, lambdas, etc.)
struct BlockScopeUsing {
    std::vector<Span> scope;        // The block scope [begin, end)
    std::vector<StrRef> name_space; // The namespace being used (e.g., "outer")
    std::vector<Span> statement;
    std::vector<std::uint8_t> is_declaration; // 1 = using declaration, 0 = using directive

    std::size_t size() const noexcept { return scope.size(); }
};

/// Plugin-declared string literals (`@literal.<label>`): routes, env vars, table names.
struct Literals {
    std::vector<StrRef> label;
    /// The literal's content, quotes removed.
    std::vector<StrRef> value;
    std::vector<Range> range;

    std::size_t size() const noexcept { return label.size(); }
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
    Imports imports;
    NamespaceDirectives namespace_directives;
    NamespaceAlias namespace_aliases;
    InlineNamespace inline_namespaces;
    UsingEnum using_enums;
    ClassScopeUsingDecl class_scope_using;
    BlockScopeUsing block_scope_usings;
    Literals literals;
    TestMarkers tests;
    Bindings bindings;
    /// A query hit its match limit: some facts are missing.
    bool partial = false;
    /// The tree contains ERROR or MISSING nodes.
    bool syntax_errors = false;
    /// Not parsed at all; `skip` says why.
    bool unparsed = false;
    SkipReason skip = SkipReason::none;

    std::string_view str(StrRef ref) const {
        return std::string_view(strings).substr(ref.offset, ref.length);
    }

    std::string_view static_parameters(std::uint32_t def) const {
        return defs.static_parameters.empty() ? std::string_view{}
                                              : str(defs.static_parameters[def]);
    }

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
