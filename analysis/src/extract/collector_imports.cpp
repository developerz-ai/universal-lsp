// The import rows of a file: one per statement, its spec and bound names
// gathered from every match on it.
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
    for (auto up = ts_node_parent(node); !ts_node_is_null(up); up = ts_node_parent(up)) {
        if (std::ranges::find(blocks, ts_node_type(up)) != blocks.end()) {
            return ts_node_end_byte(up);
        }
    }
    return kNone;
}

} // namespace

// `Shop.{Item, Price}`, `Acme\Shapes\{Circle}`: the prefix every clause of a
// group shares, joined to each as the text before the brace joins them.
// `__DIR__ . '/x.php'` has no brace: the source follows as it is.
std::string Collector::import_spec(TSNode prefix, TSNode source) const {
    std::string spec(unquote(parse::node_text(source, source_)));
    if (ts_node_is_null(prefix)) {
        return spec;
    }
    const auto end = ts_node_end_byte(prefix);
    const auto between = source_.substr(end, ts_node_start_byte(source) - end);
    const auto brace = between.find('{');
    std::string joint(brace == std::string_view::npos ? std::string_view{}
                                                      : between.substr(0, brace));
    std::erase_if(joint, [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; });
    return std::string(parse::node_text(prefix, source_)) + joint + spec;
}

void Collector::add_imports(FileFacts& f, Interner& intern) {
    std::ranges::stable_sort(imports_, {},
                             [](const RawImportPiece& p) { return span_key(p.statement); });
    for (std::size_t i = 0; i < imports_.size();) {
        const auto key = span_key(imports_[i].statement);
        std::string spec;
        bool reexport = false;
        bool wildcard = false;
        const auto first = static_cast<std::uint32_t>(f.imports.bound_names.size());
        std::pmr::unordered_set<std::uint64_t> seen(scratch_);
        for (; i < imports_.size() && span_key(imports_[i].statement) == key; ++i) {
            const auto& p = imports_[i];
            reexport = reexport || p.reexport;
            wildcard = wildcard || p.wildcard;
            if (spec.empty() && !ts_node_is_null(p.source)) {
                spec = import_spec(p.prefix, p.source);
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
