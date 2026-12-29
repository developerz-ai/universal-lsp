#include "csharp_records.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

namespace ulsp::analysis::extract::detail {
namespace {

bool is(TSNode node, std::string_view type) {
    return std::string_view(ts_node_type(node)) == type;
}

/// `fn(child)` for each named child of `node` of type `type`.
template <class Fn>
void each_child(TSNode node, std::string_view type, Fn&& fn) {
    for (const TSNode child : parse::named_children(node)) {
        if (is(child, type)) {
            fn(child);
        }
    }
}

} // namespace

const CsharpRecords::Record& CsharpRecords::record(TSNode node, std::string_view source) {
    if (tree_ != node.tree) {
        tree_ = node.tree;
        records_.clear();
    }
    const auto [at, fresh] =
        records_.try_emplace(node.id, Record{.declared = std::pmr::unordered_set<std::string_view>(
                                                 records_.get_allocator().resource())});
    if (!fresh) {
        return at->second;
    }
    auto& out = at->second;
    const auto add = [&](TSNode named) {
        if (const auto name = parse::field(named, "name"); !ts_node_is_null(name)) {
            out.declared.insert(parse::node_text(name, source));
        }
    };
    each_child(node, "declaration_list", [&](TSNode body) {
        each_child(body, "property_declaration", add);
        each_child(body, "field_declaration", [&](TSNode field) {
            each_child(field, "variable_declaration",
                       [&](TSNode v) { each_child(v, "variable_declarator", add); });
        });
    });
    // `: Base(...)` names a base class: an interface takes no arguments. A bare
    // `: Base` may be either; it stays the record's own (a known limit).
    each_child(node, "base_list", [&](TSNode bases) {
        each_child(bases, "primary_constructor_base_type", [&](TSNode) { out.based = true; });
    });
    return out;
}

RecordParameter CsharpRecords::classify(TSNode def, TSNode name, std::string_view source) {
    if (!is(def, "parameter")) {
        return RecordParameter::none;
    }
    const auto node = parse::parent_of(parse::parent_of(def));
    if (ts_node_is_null(node) || !is(node, "record_declaration")) {
        return RecordParameter::none;
    }
    const auto& r = record(node, source);
    if (r.declared.contains(parse::node_text(name, source))) {
        return RecordParameter::elsewhere;
    }
    return r.based ? RecordParameter::handed : RecordParameter::property;
}

} // namespace ulsp::analysis::extract::detail
