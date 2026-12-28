// Everything the resolver keeps per file: the facts, their names interned,
// and the per-file lookup tables (definitions by name, the module's export
// table, bindings, imports by bound name). Built once per upsert; lookups
// never scan a column.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_FILE_RECORD_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_FILE_RECORD_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/rules.hpp"
#include "analysis/resolve/facts_source.hpp"
#include "analysis/resolve/types.hpp"
#include "analysis/support/on_demand.hpp"
#include "analysis/support/scoped_rows.hpp"
#include "analysis/support/strings.hpp"
#include "cpp_names.hpp"
#include "engine/plugin/elsewhere.hpp"
#include "imports.hpp"
#include "member_writes.hpp"
#include "packed_edges.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::types {
struct TypeRules;
} // namespace ulsp::analysis::types

namespace ulsp::analysis::resolve {

/// PHP's names of functions and namespaces are one in any case: the key they are
/// found by. ASCII alone, as PHP folds them.
inline std::string php_folded(std::string_view name) {
    std::string out(name);
    std::ranges::transform(out, out.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return out;
}

/// Name -> rows, as two parallel arrays sorted by name (rows ascending within
/// a name): 8 bytes a row. A hash map of vectors paid a bucket, a vector and
/// its allocation per name, in every file — the resolver's largest table. Every
/// file has nine of these and most are empty: 24 bytes then, where vectors are 48.
template <class Row>
class RowsOf {
public:
    RowsOf() = default;

    /// From (name, row) pairs in ascending row order.
    explicit RowsOf(std::vector<std::pair<Sid, Row>> pairs) : size_(pairs.size()) {
        if (pairs.empty()) {
            return;
        }
        std::ranges::stable_sort(pairs, {}, &std::pair<Sid, Row>::first);
        keys_ = std::make_unique<Sid[]>(size_);
        rows_ = std::make_unique<Row[]>(size_);
        std::ranges::transform(pairs, keys_.get(), &std::pair<Sid, Row>::first);
        std::ranges::transform(pairs, rows_.get(), &std::pair<Sid, Row>::second);
    }

    /// The rows of `key`, ascending; empty when it has none.
    std::span<const Row> find(Sid key) const {
        const auto [first, last] = std::ranges::equal_range(keys(), key);
        return {rows_.get() + (first - keys().begin()), static_cast<std::size_t>(last - first)};
    }

    /// Calls `fn(name)` once per distinct name.
    template <class Fn>
    void for_each_name(Fn&& fn) const {
        for (std::size_t i = 0; i < size_; ++i) {
            if (i == 0 || keys_[i] != keys_[i - 1]) {
                fn(keys_[i]);
            }
        }
    }

private:
    std::span<const Sid> keys() const { return {keys_.get(), size_}; }

    std::unique_ptr<Sid[]> keys_;
    std::unique_ptr<Row[]> rows_;
    std::size_t size_ = 0;
};

using Index = RowsOf<std::uint32_t>;
static_assert(sizeof(Index) == 24);

/// An inheritance reference of a file, by its row in the *surface* (FileRecord::base). The
/// facts being resolved number it otherwise, where the surface came out of the cache: a type
/// of its own, so that a row of the one does not compile as a row of the other.
enum class BaseRow : std::uint32_t {};

/// What one says (extract::Refs).
struct BaseRef {
    std::string_view name;
    std::string_view receiver;
    /// `C` of Ruby's `C.prepend(M)`, where no definition is around it; else empty.
    std::string_view into;
    std::uint32_t begin = 0;
    std::uint32_t enclosing = extract::kNone;
    bool guarded = false;
    extract::Mixin mixin = extract::Mixin::none;
    bool listed = false;
};

/// What resolving a file told: the part of a record that its facts do not say. A save that
/// only moves text keeps it, and nothing else (Resolver::upsert): every other table holds
/// rows or places of the facts, and of the next facts those are others.
struct Resolved {
    /// None of it is what a cache saved any more (Saved::resolution).
    bool anew = false;
    /// Per import statement.
    std::vector<ImportResolution> imports;
    std::vector<std::string> import_stems;
    /// Names the last resolution consulted, sorted: the reverse index's input.
    std::vector<Sid> consulted;
    PackedEdges edges;
    std::vector<KeywordTarget> keyword_targets;
    std::uint32_t parked = 0;
    std::uint32_t over_cap = 0;
    std::uint32_t external = 0;
};

struct FileRecord : Resolved {
    bool live = false;
    std::string language;
    /// Interned family (parse::Language::family): which files' definitions it sees.
    Sid family = 0;
    Sid package = 0;
    /// The class the others of its family see what it declares outside its types in
    /// (shared_packages.hpp).
    std::optional<Sid> file_class;
    /// Of its language's rules, never null.
    const plugin::Elsewhere* elsewhere = nullptr;
    /// The language's qualified-name separator ("." or "::"). Into its rules
    /// (records.cpp `rules_of`), like `setter_suffix`.
    std::string_view sep = ".";
    /// Between a module and what it holds: `sep`, but for PHP's `\`.
    std::string_view module_sep = ".";
    /// `x.level = v` calls `level` plus this; empty: an assignment calls nothing.
    std::string_view setter_suffix;
    /// A bare name inside a class body can mean a member (Java, C++, Ruby).
    bool implicit_self = false;
    /// The directory's files share one namespace (Go, JVM packages).
    bool directory_package = false;
    /// A value's member (`x.f`, `x->f`) is never a free function (C, C++).
    bool members_only = false;
    /// `x.f()` may call the function a field holds.
    bool callable_fields = false;
    /// Into its rules, as `sep` is: the names of the language's own (`JSON`).
    std::span<const std::string> globals;
    /// A constructor has its class's name (Java, C#, C++, Dart).
    bool constructors_as_type = false;
    /// What a bare name nothing here shows can mean elsewhere.
    extract::UnseenNames unseen_names = extract::UnseenNames::candidates;
    /// Its type rules (Tier 3), into its language; null: it has none.
    const types::TypeRules* type_rules = nullptr;
    /// ECMAScript with no import and no export: its names are everyone's.
    bool script = false;
    /// A C/C++ header: no translation unit of its own, so its internal-linkage
    /// definitions belong to whoever includes it (Lookup::reachable).
    bool header = false;
    /// Shared with whoever extracted them (the engine's records): one copy.
    std::shared_ptr<const FactsSource> source;

    /// Facts available to other files, including inheritance (FactsSource).
    const extract::FileFacts& surface() const { return source->surface(); }

    BaseRef base(BaseRow at) const {
        const auto& refs = surface().refs;
        const auto row = static_cast<std::uint32_t>(at);
        return {.name = surface().str(refs.name[row]),
                .receiver = surface().str(refs.receiver[row]),
                .into = refs.enclosing[row] == extract::kNone
                            ? surface().str(refs.receiver_type[row])
                            : std::string_view{},
                .begin = refs.range[row].bytes.begin,
                .enclosing = refs.enclosing[row],
                .guarded = refs.guarded[row] != 0,
                .mixin = refs.mixed(row),
                .listed = refs.mixin_listed(row)};
    }

    /// The rows called `name` that stand where `def` does: in its quoted program, or in none.
    std::span<const std::uint32_t> named_beside(std::uint32_t def, Sid name) const {
        return (is_quoted(def) ? *quoted : by_name).find(name);
    }

    /// No other file can name `def`.
    bool is_confined(std::uint32_t def) const { return std::ranges::binary_search(*confined, def); }

    bool is_quoted(std::uint32_t def) const {
        return quoted.allocated() &&
               surface().quoted_at(surface().defs.name_range[def].bytes.begin) != extract::kNone;
    }

    bool is_static(std::uint32_t row) const {
        return (surface().defs.modifiers[row] & extract::modifier::static_) != 0;
    }

    /// Built only under an `#[cfg]`, or as a macro it is given to says (RustPaths::conditional
    /// asks which): what it hides may be meant instead.
    bool rust_conditional(std::uint32_t row) const {
        namespace m = extract::modifier;
        return (surface().defs.modifiers[row] & (m::conditional | m::given)) != 0;
    }

    /// A `#[macro_export]` macro, or a `#[macro_use]` module: shown outside it.
    bool rust_exported(std::uint32_t row) const {
        return (surface().defs.modifiers[row] & extract::modifier::exported) != 0;
    }

    bool rust_relocated(std::uint32_t row) const {
        return (surface().defs.modifiers[row] & extract::modifier::relocated) != 0;
    }

    /// The file its `#[path]` names, as written; empty where that is not told.
    std::string_view rust_path_of(std::uint32_t row) const {
        return rust_relocated(row) ? surface().receiver_of(row) : std::string_view{};
    }

    /// Reference `row` of `full` is `x.level = v`, a call of the setter.
    bool calls_setter(const extract::FileFacts& full, std::uint32_t row) const {
        return !setter_suffix.empty() && full.refs.context[row] == extract::RefContext::write &&
               !full.str(full.refs.receiver[row]).empty();
    }

    bool declares_import(std::string_view spec, std::uint32_t row) const {
        const auto& f = surface();
        spec = spec.starts_with("static ") ? spec.substr(7) : spec;
        if (language == "php" && spec.starts_with(detail::kPhpFunction)) {
            return php_folded(f.str(f.defs.qualified_name[row])) ==
                   php_folded(detail::php_qualified(spec.substr(detail::kPhpFunction.size())));
        }
        if (language == "php") {
            spec.remove_prefix(spec.starts_with(detail::kPhpConst) ? detail::kPhpConst.size() : 0);
            if (spec.starts_with('\\')) {
                spec.remove_prefix(1);
            }
            return f.str(f.defs.qualified_name[row]) == spec;
        }
        if (!f.package.empty()) {
            if (!spec.starts_with(f.package) || spec.size() <= f.package.size() ||
                spec[f.package.size()] != '.') {
                return false;
            }
            spec.remove_prefix(f.package.size() + 1);
        }
        // `import shop.Url.Companion.of`: what a companion has is its class's here.
        constexpr std::string_view kCompanion = ".Companion.";
        if (const auto at = language == "kotlin" ? spec.find(kCompanion) : std::string_view::npos;
            at != std::string_view::npos) {
            const auto name = f.str(f.defs.qualified_name[row]);
            return name.starts_with(spec.substr(0, at)) &&
                   name.substr(at) == spec.substr(at + kCompanion.size() - 1);
        }
        // `import shop.put` of `fun Box.put()`: an extension is imported without its receiver.
        const bool extension = language == "kotlin" && f.defs.parent[row] == extract::kNone &&
                               (f.defs.modifiers[row] & extract::modifier::receiver) != 0;
        return f.str(extension ? f.defs.name[row] : f.defs.qualified_name[row]) == spec;
    }

    std::vector<Sid> def_name;
    std::vector<Sid> def_qname;
    std::vector<Sid> def_type;

    /// PHP functions whose name or qualified name has a capital, by their
    /// php_folded() ones: indexed under both, in by_name and in Workspace::names.
    struct Folded {
        std::uint32_t def;
        Sid name;
        Sid qname;
    };

    std::vector<Folded> folded;

    /// A definition row and what it is asked for by beside its name: what a framework hands its
    /// result under (`@fixture(name="till")`), kEverywhere where it asks nobody.
    std::vector<std::pair<std::uint32_t, Sid>> provided_as;
    /// Every definition, by name: local-scope lookup. Not those of `quoted`.
    Index by_name;
    /// The definitions of the programs quoted in strings of the file (FileFacts::quoted_at):
    /// no name of another program means one, so they are in no other table.
    OnDemand<Index> quoted;
    /// extract::confined() of it.
    OnDemand<std::vector<std::uint32_t>> confined;
    /// Top-level definitions, by name: the module's export table.
    Index exports;
    /// Rust: every definition by its qualified name (`a::b::f`), which a path asks for.
    Index rust_qualified;

    /// Rust: each block of FileFacts::macro_blocks once, by where it begins, with the
    /// macros it calls that may write no item (every other call makes it opaque whatever
    /// the names say).
    struct MacroBlock {
        extract::Span span;
        bool opaque = false;
        std::vector<Sid> calls;
    };

    std::vector<MacroBlock> macro_blocks;

    /// Rust: a macro called among the items of a module, where, and its name where it may write
    /// none. Not the calls of FileFacts::given.
    struct ItemCall {
        std::uint32_t at = 0;
        std::optional<Sid> macro;
    };

    std::vector<ItemCall> rust_item_calls;
    /// Rust: the `#[macro_use]` modules.
    std::vector<std::uint32_t> rust_macro_modules;
    /// Rust: the modules of the file itself whose `#[path]` says which file they are.
    std::vector<std::uint32_t> rust_moved;
    /// Name -> the places of Imports::bound_names that bind it, of any import.
    Index bound;
    /// The imports that hand on every name of their module (`export * from`).
    std::vector<std::uint32_t> star_exports;
    /// ECMAScript: names an export clause gives what is not `exports`' of that name, a
    /// definition called otherwise or an import -> rows of facts.namespace_aliases.
    Index exported_as;
    /// Some statement hands on what is another's (`export * from`), or by another name:
    /// exports is not all.
    bool reexports = false;
    /// Binding name -> rows of facts.bindings, by scope (the one index whose rows are
    /// not ascending).
    Index bindings;
    /// Owning declaration -> inheritance references in declared order.
    RowsOf<BaseRow> bases;
    /// Ruby: the definition around a base of its singleton class (Refs::mixin:
    /// `extend M` in a class's body) -> those references in declared order.
    RowsOf<BaseRow> extends;
    /// Ruby, Python, PHP: what its classes inherit or include, by its last name -> reference
    /// row. One with no enclosing definition has an includer nobody can name.
    std::vector<std::pair<Sid, BaseRow>> mixins;
    /// Ruby: the same rows by the last name of the class or module that has each, for its
    /// other bodies: a class is opened again in any file, `C.prepend(M)` anywhere.
    std::vector<std::pair<Sid, BaseRow>> mixed_into;

    /// A language whose members no declaration types: those the file writes, and the bases
    /// of its classes (member_writes.hpp); and speech_of() it.
    std::vector<MemberWrite> member_writes;
    std::vector<ClassBase> class_bases;
    Sid speech = 0;

    /// C++ only: the owners of its using statements, aliases, hidden names.
    OnDemand<CppOwners> cpp_owners;

    // Of `imports` and the facts (index_imports), once the file is resolved.
    /// Bound name (written or implicit) -> import rows.
    Index imports_by_name;
    /// Bound name -> import rows by where they are visible; empty when the whole
    /// file sees every import.
    ScopedRows<Sid> scoped_imports;
    // C# and PHP aliases are scoped by their namespace declaration.
    std::vector<std::uint32_t> import_scopes;
    /// Of the same two: only_namespace() of it.
    std::optional<std::uint32_t> only_namespace;
    std::vector<std::uint32_t> wildcard_imports;
    /// Kotlin: the packages a star import (`import p.*`) shows, sorted.
    std::vector<Sid> star_packages;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_FILE_RECORD_HPP
