#ifndef ULSP_ANALYSIS_SRC_EXTRACT_KEYWORD_OWNER_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_KEYWORD_OWNER_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/query_runner.hpp"
#include "interner.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <memory_resource>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::analysis::extract::detail {

inline bool is_keyword_parameter(TSNode name,
                                 std::pmr::unordered_map<std::uint32_t, std::uint32_t>& cutoffs) {
    auto parameters = ts_node_parent(name);
    if (ts_node_is_null(parameters)) {
        return false;
    }
    const std::string_view wrapper = ts_node_type(parameters);
    if (wrapper == "typed_parameter" || wrapper == "default_parameter" ||
        wrapper == "typed_default_parameter") {
        parameters = ts_node_parent(parameters);
    }
    if (ts_node_is_null(parameters)) {
        return false;
    }
    const std::string_view list = ts_node_type(parameters);
    if (list != "parameters") {
        return false; // splat collectors cannot bind a keyword by their local name
    }
    auto [cutoff, inserted] = cutoffs.try_emplace(ts_node_start_byte(parameters), 0);
    if (inserted) {
        for (auto child = ts_node_named_child(parameters, 0); !ts_node_is_null(child);
             child = ts_node_next_named_sibling(child)) {
            if (std::string_view(ts_node_type(child)) == "positional_separator") {
                cutoff->second = ts_node_end_byte(child);
                break;
            }
        }
    }
    return ts_node_start_byte(name) >= cutoff->second;
}

/// Appends each parameter name to `f.params`, owned by the innermost function
/// definition containing it; `f.defs` is final and in document order.
inline void add_parameters(FileFacts& f, std::pmr::vector<TSNode>& names, Interner& intern,
                           std::string_view source, std::pmr::memory_resource* scratch) {
    std::ranges::sort(names, {}, [](TSNode n) { return ts_node_start_byte(n); });
    std::pmr::unordered_map<std::uint32_t, std::uint32_t> cutoffs(scratch);
    std::pmr::vector<std::uint32_t> open(scratch);
    std::uint32_t next = 0;
    const auto& defs = f.defs;
    for (const TSNode name : names) {
        const Span span{ts_node_start_byte(name), ts_node_end_byte(name)};
        while (next < defs.size() && defs.range[next].bytes.begin <= span.begin) {
            open.push_back(next++);
        }
        while (!open.empty() && defs.range[open.back()].bytes.end < span.end) {
            open.pop_back();
        }
        const auto owner = open.empty() ? kNone : open.back();
        if (owner == kNone ||
            (defs.kind[owner] != DefKind::function && defs.kind[owner] != DefKind::method) ||
            (!f.params.span.empty() && f.params.span.back() == span)) {
            continue; // a parameter list outside any function definition: no owner to bind
        }
        f.params.owner.push_back(owner);
        f.params.name.push_back(intern(parse::node_text(name, source)));
        f.params.span.push_back(span);
        f.params.keyword.push_back(is_keyword_parameter(name, cutoffs) ? 1 : 0);
    }
}

/// An identifier directly returned from a function is a parameter read only
/// if that exact function declares it. A nested expression has its own rules.
inline TSNode direct_parameter_read(TSNode name, std::string_view source) {
    const auto body = ts_node_parent(ts_node_parent(name));
    const auto function = ts_node_parent(body);
    if (ts_node_is_null(function) ||
        std::string_view(ts_node_type(function)) != "function_definition") {
        return {};
    }
    const auto parameters = ts_node_child_by_field_name(function, "parameters", 10);
    if (ts_node_is_null(parameters)) {
        return {};
    }
    const auto text = parse::node_text(name, source);
    const auto count = ts_node_named_child_count(parameters);
    for (std::uint32_t i = 0; i < count; ++i) {
        auto param = ts_node_named_child(parameters, i);
        const std::string_view kind = ts_node_type(param);
        if (kind == "default_parameter" || kind == "typed_default_parameter") {
            param = ts_node_child_by_field_name(param, "name", 4);
        } else if (kind == "typed_parameter") {
            param = ts_node_named_child(param, 0);
        }
        if (!ts_node_is_null(param) && std::string_view(ts_node_type(param)) == "identifier" &&
            parse::node_text(param, source) == text) {
            return name;
        }
    }
    return {};
}

inline void
record_keyword_owner(Refs& refs, TSNode name,
                     const std::pmr::unordered_map<std::uint64_t, std::uint32_t>& calls) {
    const auto parent = ts_node_parent(name);
    if (ts_node_is_null(parent) || std::string_view(ts_node_type(parent)) != "keyword_argument" ||
        !ts_node_eq(name, ts_node_child_by_field_name(parent, "name", 4))) {
        return;
    }
    auto owner = kNone;
    const auto call = ts_node_parent(ts_node_parent(parent));
    if (!ts_node_is_null(call) && std::string_view(ts_node_type(call)) == "call") {
        auto callee = ts_node_child_by_field_name(call, "function", 8);
        if (!ts_node_is_null(callee) && std::string_view(ts_node_type(callee)) == "attribute") {
            callee = ts_node_child_by_field_name(callee, "attribute", 9);
        }
        if (!ts_node_is_null(callee)) {
            const auto key =
                (std::uint64_t{ts_node_start_byte(callee)} << 32U) | ts_node_end_byte(callee);
            if (const auto it = calls.find(key); it != calls.end()) {
                owner = it->second;
            }
        }
    }
    refs.keyword_labels.push_back(static_cast<std::uint32_t>(refs.size() - 1));
    refs.keyword_calls.push_back(owner);
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_KEYWORD_OWNER_HPP
