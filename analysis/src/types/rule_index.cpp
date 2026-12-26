#include "analysis/types/rule_index.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/types/rules.hpp"
#include "engine/core/error.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string_view>
#include <utility>

namespace ulsp::analysis::types {
namespace {

/// Constructions so far, process-wide: what RuleIndex::built() reads.
std::atomic<std::uint64_t>& constructions() noexcept {
    static std::atomic<std::uint64_t> count{0};
    return count;
}

RuleIndex::Binds binds_named(std::string_view type) {
    using Binds = RuleIndex::Binds;
    if (type == "global_statement" || type == "nonlocal_statement") {
        return Binds::scope;
    }
    if (type.starts_with("import")) {
        return Binds::imports;
    }
    if (type == "case_pattern" || type == "union_pattern" || type == "keyword_pattern") {
        return Binds::alone;
    }
    return type == "splat_pattern" || type == "as_pattern" ? Binds::last : Binds::none;
}

} // namespace

RuleIndex::RuleIndex(TypeRules rules, const TSLanguage* language)
    : rules_(std::move(rules)), language_(language) {
    if (language_ == nullptr) {
        throw core::InvariantError("types::RuleIndex", "type rules indexed against no grammar",
                                   "pass the language's TSLanguage (Grammar::language)");
    }
    for (const auto& r : rules_.nodes) {
        by_node_[r.node].push_back(&r);
        instance_parameters_ = instance_parameters_ || (r.role == Role::parameter && r.method);
        property_parameters_ =
            property_parameters_ || (r.role == Role::parameter && !r.property.empty());
        declarator_rows_ =
            declarator_rows_ || (r.role == Role::binding && !r.names.empty() && r.values.empty());
        wrapping_declarators_ = wrapping_declarators_ || r.role == Role::declarator;
        patterns_ = patterns_ || r.role == Role::pattern;
    }
    for (const auto& w : rules_.wrappers) {
        for (const auto& entry : w.passes) {
            const auto [name, place] = extract::passed_to(entry);
            passes_[std::string(name)] |= 1U << place;
        }
    }
    const auto symbols = ts_language_symbol_count(language_);
    by_symbol_.reserve(symbols);
    for (std::uint32_t s = 0; s < symbols; ++s) {
        const auto* type = ts_language_symbol_name(language_, static_cast<TSSymbol>(s));
        by_symbol_.push_back(rows_named(type));
        if (rules_.style == Style::python) {
            binds_.push_back(binds_named(type));
        }
    }
    const auto fields = ts_language_field_count(language_);
    for (std::uint32_t f = 1; f <= fields; ++f) { // field ids start at 1
        const auto id = static_cast<TSFieldId>(f);
        fields_.emplace(ts_language_field_name_for_id(language_, id), id);
    }
    constructions().fetch_add(1, std::memory_order_relaxed);
}

RuleIndex::~RuleIndex() = default;

std::uint64_t RuleIndex::built() noexcept {
    return constructions().load(std::memory_order_relaxed);
}

RuleIndex::Rows RuleIndex::rows_named(std::string_view type) const {
    const auto it = by_node_.find(type);
    if (it == by_node_.end()) {
        return {};
    }
    const auto& rows = it->second;
    const auto annotation = std::ranges::find(rows, Role::annotation, &NodeRule::role);
    const auto outside =
        std::ranges::find_if(rows, [](const NodeRule* r) { return r->role != Role::annotation; });
    // Only an annotation row: outside an annotation the node is not read,
    // and it is no expression (TypeScript's type nodes).
    return {.outside = outside == rows.end() ? rows.front() : *outside,
            .annotation = annotation == rows.end() ? nullptr : *annotation};
}

RuleIndex::Rows RuleIndex::rows(TSNode n) const {
    if (ts_node_is_null(n)) {
        return {};
    }
    const auto symbol = ts_node_symbol(n);
    // An ERROR node's symbol is no index into the grammar's.
    return symbol < by_symbol_.size() ? by_symbol_[symbol] : rows_named(ts_node_type(n));
}

RuleIndex::Binds RuleIndex::binds(TSNode n) const {
    if (binds_.empty() || ts_node_is_null(n)) {
        return Binds::none;
    }
    const auto symbol = ts_node_symbol(n);
    return symbol < binds_.size() ? binds_[symbol] : Binds::none; // an ERROR node's is past them
}

} // namespace ulsp::analysis::types
