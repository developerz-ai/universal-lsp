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
#include "analysis/support/strings.hpp"
#include "imports.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <numeric>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::Span;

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
    FileId id;
    Workspace* ws = nullptr;
    /// Interned family (imports::family): which files' definitions it sees.
    Sid family = 0;
    Sid package = 0;
    /// The language's qualified-name separator ("." or "::").
    std::string sep = ".";
    /// A bare name inside a class body can mean a member (Java, C++, Ruby).
    bool implicit_self = false;
    /// The directory's files share one namespace (Go, JVM packages).
    bool directory_package = false;
    /// A value's member (`x.f`, `x->f`) is never a free function (C, C++).
    bool members_only = false;
    /// A C/C++ header: no translation unit of its own, so its internal-linkage
    /// definitions belong to whoever includes it (never file-local).
    bool header = false;
    /// Shared with whoever extracted them (the engine's records): one copy.
    std::shared_ptr<const FactsSource> source;

    /// Facts available to other files, including inheritance (FactsSource).
    const extract::FileFacts& surface() const { return source->surface(); }

    bool is_static(std::uint32_t row) const {
        return (surface().defs.modifiers[row] & extract::modifier::static_) != 0;
    }

    bool declares_import(std::string_view spec, std::uint32_t row) const {
        const auto& f = surface();
        spec = spec.starts_with("static ") ? spec.substr(7) : spec;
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
    /// Every definition, by name: local-scope lookup.
    Index by_name;
    /// Top-level definitions, by name: the module's export table.
    Index exports;
    /// Some import statement re-exports (`export * from`): exports is not all.
    bool reexports = false;
    /// Binding name -> rows of facts.bindings.
    Index bindings;
    /// Owning declaration -> inheritance references in declared order.
    Index bases;

    /// Per import statement, filled when the file is resolved.
    std::vector<ImportResolution> imports;
    /// Bound name (written or implicit) -> import rows.
    Index imports_by_name;
    // C# and PHP aliases are scoped by their namespace declaration.
    std::vector<std::uint32_t> import_scopes;
    std::vector<std::uint32_t> wildcard_imports;
    std::vector<std::string> import_stems;

    /// Names the last resolution consulted, sorted: the reverse index's input.
    std::vector<Sid> consulted;
    std::vector<ResolvedEdge> edges;
    std::vector<KeywordTarget> keyword_targets;
    std::uint32_t parked = 0;
    std::uint32_t over_cap = 0;
    std::uint32_t external = 0;

    // C++ namespace constructs
    /// Namespace aliases: namespace fs = std::filesystem;
    std::vector<Sid> namespace_alias_name;
    std::vector<Sid> namespace_alias_target;
    std::vector<Span> namespace_alias_range;

    /// Inline namespaces: inline namespace v1 { }
    std::vector<Sid> inline_namespace_name;
    std::vector<Sid> inline_namespace_inline_keyword;
    std::vector<Span> inline_namespace_range;

    /// Using enum: using enum E;
    std::vector<Sid> using_enum_name;
    std::vector<Span> using_enum_range;
    std::vector<std::uint32_t> using_enum_scope;

    /// Class-scope using declaration: using Base::f;
    std::vector<Sid> class_using_target;
    std::vector<Span> class_using_range;
    std::vector<std::uint32_t> class_using_scope;

    /// Block-scope using directive/declaration
    std::vector<Span> block_using_scope;
    std::vector<Sid> block_using_namespace;
    std::vector<Span> block_using_statement;
    std::vector<std::uint8_t> block_using_is_decl;

    // C++ include graph for transitive using directive propagation
    bool is_tu_root = false;
    std::vector<FileId> includes;
    std::vector<FileId> included_by;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_FILE_RECORD_HPP