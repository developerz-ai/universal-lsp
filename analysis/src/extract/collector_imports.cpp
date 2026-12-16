// The import rows of a file: one per statement, its spec and bound names
// gathered from every match on it.
#include "analysis/parse/parent_cache.hpp"
#include "collector.hpp"
#include "def_attributes.hpp"
#include "interner.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <unordered_set>

namespace ulsp::analysis::extract::detail {
namespace {

/// Where the Elixir block `node` is in ends; kNone at the top level.
std::uint32_t block_end(TSNode node) {
    constexpr std::array<std::string_view, 6> blocks{"do_block",     "else_block",  "after_block",
                                                     "rescue_block", "catch_block", "stab_clause"};
    for (auto up = parse::parent_of(node); !ts_node_is_null(up); up = parse::parent_of(up)) {
        if (std::ranges::find(blocks, ts_node_type(up)) != blocks.end()) {
            return ts_node_end_byte(up);
        }
    }
    return kNone;
}

/// What joins `prefix` to the brace of the group `source` is in: the tokens
/// between them, comments left out. Empty with no brace.
std::string group_joint(std::string_view text, TSNode prefix, TSNode source) {
    const auto end = ts_node_end_byte(prefix);
    const auto brace = [](TSNode node) {
        const auto first = ts_node_child(node, 0);
        return std::string_view(ts_node_type(node)) == "{" ||
               (!ts_node_is_null(first) && std::string_view(ts_node_type(first)) == "{");
    };
    auto around = parse::parent_of(source);
    while (!ts_node_is_null(around) && ts_node_start_byte(around) >= end) {
        around = parse::parent_of(around);
    }
    std::string joint;
    for (std::uint32_t i = 0; i < ts_node_child_count(around); ++i) {
        const auto child = ts_node_child(around, i);
        if (ts_node_start_byte(child) < end || ts_node_is_extra(child)) {
            continue;
        }
        if (brace(child)) {
            return joint;
        }
        if (ts_node_end_byte(child) > ts_node_start_byte(source)) {
            break;
        }
        joint += parse::node_text(child, text);
    }
    return {};
}

} // namespace

// `Shop.{Item, Price}`, `Acme\Shapes\{Circle}`: the prefix every clause of a
// group shares, joined to each as the tokens before the brace join them.
// `__DIR__ . '/x.php'` has no brace: the source follows as it is.
std::string Collector::import_spec(TSNode prefix, TSNode source) const {
    std::string spec(unquote(parse::node_text(source, source_)));
    if (ts_node_is_null(prefix)) {
        return spec;
    }
    return std::string(parse::node_text(prefix, source_)) + group_joint(source_, prefix, source) +
           spec;
}

void Collector::add_imports(FileFacts& f, Interner& intern) {
    std::ranges::stable_sort(imports_, {},
                             [](const RawImportPiece& p) { return span_key(p.statement); });
    for (std::size_t i = 0; i < imports_.size();) {
        const auto key = span_key(imports_[i].statement);
        std::string spec;
        bool reexport = false;
        bool wildcard = false;
        bool angled = false;
        const auto first = static_cast<std::uint32_t>(f.imports.bound_names.size());
        std::pmr::unordered_set<std::uint64_t> seen(scratch_);
        for (; i < imports_.size() && span_key(imports_[i].statement) == key; ++i) {
            const auto& p = imports_[i];
            reexport = reexport || p.reexport;
            wildcard = wildcard || p.wildcard;
            if (spec.empty() && !ts_node_is_null(p.source)) {
                spec = import_spec(p.prefix, p.source);
                angled = std::string_view(ts_node_type(p.source)) == "system_lib_string";
            }
            if (!ts_node_is_null(p.name) && seen.insert(span_key(p.name)).second) {
                f.imports.bound_names.push_back(
                    intern(parse::node_text(p.name, source_).substr(p.name_at)));
            }
        }
        const auto statement = imports_[i - 1].statement;
        if (std::string_view(ts_node_type(statement)) == "import_declaration") {
            for (std::uint32_t c = 0; c < ts_node_child_count(statement); ++c) {
                if (std::string_view(ts_node_type(ts_node_child(statement, c))) == "static") {
                    spec.insert(0, "static ");
                    break;
                }
            }
        }
        if (std::string_view(ts_node_type(statement)) == "import_alias") {
            spec.insert(0, "namespace ");
        }
        if (angled) {
            f.cpp.edit().angled.push_back(static_cast<std::uint32_t>(f.imports.spec.size()));
        }
        f.imports.spec.push_back(intern(wildcard ? spec + ".*" : spec));
        f.imports.reexport.push_back(reexport ? 1 : 0);
        f.imports.visible_until.push_back(f.language == "elixir" ? block_end(statement) : kNone);
        f.imports.range.push_back(range_of(statement));
        f.imports.first_bound.push_back(first);
        f.imports.bound_count.push_back(static_cast<std::uint32_t>(f.imports.bound_names.size()) -
                                        first);
    }
}

} // namespace ulsp::analysis::extract::detail
