#ifndef ULSP_ANALYSIS_SRC_EXTRACT_KEYWORD_OWNER_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_KEYWORD_OWNER_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "collector.hpp"
#include "interner.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <memory_resource>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// Byte offset past a parameter list's `/` (0 without one): parameters before
/// it are positional-only.
inline std::uint32_t positional_cutoff(TSNode list) {
    parse::TreeCursor cursor(list);
    std::uint32_t cutoff = 0;
    for (bool more = ts_tree_cursor_goto_first_child(cursor.get()); more;
         more = ts_tree_cursor_goto_next_sibling(cursor.get())) {
        const auto child = cursor.node();
        if (std::string_view(ts_node_type(child)) == "positional_separator") {
            cutoff = ts_node_end_byte(child);
            break;
        }
    }
    return cutoff;
}

/// Appends each parameter name to `f.params`, owned by the innermost function
/// definition containing it; `f.defs` is final and in document order.
inline void add_parameters(FileFacts& f, std::pmr::vector<RawParam>& params, Interner& intern,
                           std::string_view source, std::pmr::memory_resource* scratch) {
    std::ranges::sort(params, {}, [](const RawParam& p) { return ts_node_start_byte(p.name); });
    std::pmr::unordered_map<std::uint32_t, std::uint32_t> cutoffs(scratch);
    std::pmr::vector<std::uint32_t> open(scratch);
    std::uint32_t next = 0;
    const auto& defs = f.defs;
    for (const auto& [name, list, keyword_shape, called_on] : params) {
        const Span span{ts_node_start_byte(name), ts_node_end_byte(name)};
        while (next < defs.size() && defs.range[next].bytes.begin <= span.begin) {
            open.push_back(next++);
        }
        while (!open.empty() && defs.range[open.back()].bytes.end < span.end) {
            open.pop_back();
        }
        const auto owner = open.empty() ? kNone : open.back();
        if (owner == kNone || !callable(defs.kind[owner]) ||
            (!f.params.span.empty() && f.params.span.back() == span)) {
            continue; // a parameter list outside any function definition: no owner to bind
        }
        f.params.owner.push_back(owner);
        f.params.name.push_back(intern(parse::node_text(name, source)));
        f.params.span.push_back(span);
        auto [cutoff, inserted] = cutoffs.try_emplace(ts_node_start_byte(list), 0);
        if (inserted) {
            cutoff->second = positional_cutoff(list);
        }
        const bool by_label = keyword_shape && span.begin >= cutoff->second;
        f.params.keyword.push_back(static_cast<std::uint8_t>((by_label ? Params::kByLabel : 0U) |
                                                             (called_on ? Params::kCalledOn : 0U)));
    }
}

/// An identifier directly returned from a function is a parameter read only
/// if that exact function declares it. A nested expression has its own rules.
inline TSNode direct_parameter_read(TSNode name, std::string_view source) {
    const auto body = parse::parent_of(parse::parent_of(name));
    const auto function = parse::parent_of(body);
    if (ts_node_is_null(function) ||
        std::string_view(ts_node_type(function)) != "function_definition") {
        return {};
    }
    const auto parameters = parse::field(function, "parameters");
    if (ts_node_is_null(parameters)) {
        return {};
    }
    const auto text = parse::node_text(name, source);
    for (TSNode param : parse::named_children(parameters)) {
        const std::string_view kind = ts_node_type(param);
        if (kind == "default_parameter" || kind == "typed_default_parameter") {
            param = parse::field(param, "name");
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

/// Whether the `=` of a keyword argument may follow a name that ends at `at`: its text
/// says so of most names, which then need no look at the tree. A comment or a line
/// continued may stand between the two.
inline bool may_be_keyword_label(std::string_view source, std::uint32_t at) {
    const auto next = source.find_first_not_of(" \t\r\n\f", at);
    if (next == std::string_view::npos) {
        return false;
    }
    const char c = source[next];
    return c == '#' || c == '\\' || (c == '=' && source.substr(next, 2) != "==");
}

inline void
record_keyword_owner(Refs& refs, TSNode name, std::string_view source,
                     const std::pmr::unordered_map<std::uint64_t, std::uint32_t>& calls) {
    if (!may_be_keyword_label(source, ts_node_end_byte(name))) {
        return;
    }
    const auto parent = parse::parent_of(name);
    if (ts_node_is_null(parent) || std::string_view(ts_node_type(parent)) != "keyword_argument" ||
        !ts_node_eq(name, parse::field(parent, "name"))) {
        return;
    }
    auto owner = kNone;
    const auto call = parse::parent_of(parse::parent_of(parent));
    if (!ts_node_is_null(call) && std::string_view(ts_node_type(call)) == "call") {
        auto callee = parse::field(call, "function");
        if (!ts_node_is_null(callee) && std::string_view(ts_node_type(callee)) == "attribute") {
            callee = parse::field(callee, "attribute");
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
