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
#include "imports.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <numeric>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
/// its allocation per name, in every file — the resolver's largest table.
class Index {
public:
    Index() = default;

    /// From (name, row) pairs in ascending row order.
    explicit Index(std::vector<std::pair<Sid, std::uint32_t>> pairs) {
        std::ranges::stable_sort(pairs, {}, &std::pair<Sid, std::uint32_t>::first);
        keys_.reserve(pairs.size());
        rows_.reserve(pairs.size());
        for (const auto& [key, row] : pairs) {
            keys_.push_back(key);
            rows_.push_back(row);
        }
    }

    /// The rows of `key`, ascending; empty when it has none.
    std::span<const std::uint32_t> find(Sid key) const {
        const auto [first, last] = std::ranges::equal_range(keys_, key);
        return {rows_.data() + (first - keys_.begin()), static_cast<std::size_t>(last - first)};
    }

    /// Calls `fn(name)` once per distinct name.
    template <class Fn>
    void for_each_name(Fn&& fn) const {
        for (std::size_t i = 0; i < keys_.size(); ++i) {
            if (i == 0 || keys_[i] != keys_[i - 1]) {
                fn(keys_[i]);
            }
        }
    }

private:
    std::vector<Sid> keys_;
    std::vector<std::uint32_t> rows_;
};

struct FileRecord {
    bool live = false;
    std::string language;
    /// Interned family (imports::family): which files' definitions it sees.
    Sid family = 0;
    Sid package = 0;
    /// The language's qualified-name separator ("." or "::"). Into its rules
    /// (records.cpp `rules_of`), like `setter_suffix`.
    std::string_view sep = ".";
    /// `x.level = v` calls `level` plus this; empty: an assignment calls nothing.
    std::string_view setter_suffix;
    /// A bare name inside a class body can mean a member (Java, C++, Ruby).
    bool implicit_self = false;
    /// The directory's files share one namespace (Go, JVM packages).
    bool directory_package = false;
    /// A value's member (`x.f`, `x->f`) is never a free function (C, C++).
    bool members_only = false;
    /// What a bare name nothing here shows can mean elsewhere.
    extract::UnseenNames unseen_names = extract::UnseenNames::candidates;
    /// ECMAScript with no import and no export: its names are everyone's.
    bool script = false;
    /// A C/C++ header: no translation unit of its own, so its internal-linkage
    /// definitions belong to whoever includes it (Lookup::reachable).
    bool header = false;
    /// Shared with whoever extracted them (the engine's records): one copy.
    std::shared_ptr<const FactsSource> source;

    /// Facts available to other files, including inheritance (FactsSource).
    const extract::FileFacts& surface() const { return source->surface(); }

    bool is_static(std::uint32_t row) const {
        return (surface().defs.modifiers[row] & extract::modifier::static_) != 0;
    }

    /// Built only under an `#[cfg]`: what it hides may be meant instead.
    bool rust_conditional(std::uint32_t row) const {
        return (surface().defs.modifiers[row] & extract::modifier::conditional) != 0;
    }

    bool rust_relocated(std::uint32_t row) const {
        return (surface().defs.modifiers[row] & extract::modifier::relocated) != 0;
    }

    /// Its `#[path]` names the file of its name (modifier::beside).
    bool rust_beside(std::uint32_t row) const {
        return (surface().defs.modifiers[row] & extract::modifier::beside) != 0;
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
            if (spec.starts_with('\\')) {
                spec.remove_prefix(1);
            }
            auto qualified = f.str(f.defs.qualified_name[row]);
            for (auto separator = qualified.find("::"); separator != std::string_view::npos;
                 separator = qualified.find("::")) {
                if (!spec.starts_with(qualified.substr(0, separator)) || spec.size() <= separator ||
                    spec[separator] != '\\') {
                    return false;
                }
                spec.remove_prefix(separator + 1);
                qualified.remove_prefix(separator + 2);
            }
            return qualified == spec;
        }
        if (!f.package.empty()) {
            if (!spec.starts_with(f.package) || spec.size() <= f.package.size() ||
                spec[f.package.size()] != '.') {
                return false;
            }
            spec.remove_prefix(f.package.size() + 1);
        }
        return f.str(f.defs.qualified_name[row]) == spec;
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
    /// Every definition, by name: local-scope lookup.
    Index by_name;
    /// Top-level definitions, by name: the module's export table.
    Index exports;
    /// Rust: every definition by its qualified name (`a::b::f`), which a path asks for.
    Index rust_qualified;

    /// Rust: each block of FileFacts::macro_blocks once, by where it begins, with the
    /// standard macros it calls (every other call makes it opaque whatever the names
    /// say).
    struct MacroBlock {
        extract::Span span;
        bool opaque = false;
        std::vector<Sid> standard;
    };

    std::vector<MacroBlock> macro_blocks;
    /// Some import statement re-exports (`export * from`): exports is not all.
    bool reexports = false;
    /// Binding name -> rows of facts.bindings, by scope (the one index whose rows are
    /// not ascending).
    Index bindings;
    /// Owning declaration -> inheritance references in declared order.
    Index bases;
    /// Ruby: the definition around a base of its singleton class (Refs::singleton:
    /// `extend M` in a class's body) -> those references in declared order.
    Index extends;
    /// Ruby: what its classes inherit or include, name -> reference row. One
    /// with no enclosing definition has an includer nobody can name.
    std::vector<std::pair<Sid, std::uint32_t>> mixins;

    /// C++ only: the owners of its using statements, aliases, hidden names.
    OnDemand<CppOwners> cpp_owners;

    /// Per import statement, filled when the file is resolved.
    std::vector<ImportResolution> imports;
    /// Bound name (written or implicit) -> import rows.
    Index imports_by_name;
    /// Bound name -> import rows by where they are visible; empty when the whole
    /// file sees every import.
    ScopedRows<Sid> scoped_imports;
    // C# and PHP aliases are scoped by their namespace declaration.
    std::vector<std::uint32_t> import_scopes;
    std::vector<std::uint32_t> wildcard_imports;
    /// Kotlin: the packages a star import (`import p.*`) shows, sorted.
    std::vector<Sid> star_packages;
    std::vector<std::string> import_stems;

    /// Names the last resolution consulted, sorted: the reverse index's input.
    std::vector<Sid> consulted;
    std::vector<ResolvedEdge> edges;
    std::vector<KeywordTarget> keyword_targets;
    std::uint32_t parked = 0;
    std::uint32_t over_cap = 0;
    std::uint32_t external = 0;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_FILE_RECORD_HPP
