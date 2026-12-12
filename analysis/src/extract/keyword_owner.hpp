#ifndef ULSP_ANALYSIS_SRC_EXTRACT_KEYWORD_OWNER_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_KEYWORD_OWNER_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/query_runner.hpp"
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
    TSTreeCursor cursor = ts_tree_cursor_new(list);
    std::uint32_t cutoff = 0;
    for (bool more = ts_tree_cursor_goto_first_child(&cursor); more;
         more = ts_tree_cursor_goto_next_sibling(&cursor)) {
        const auto child = ts_tree_cursor_current_node(&cursor);
        if (std::string_view(ts_node_type(child)) == "positional_separator") {
            cutoff = ts_node_end_byte(child);
            break;
        }
    }
    ts_tree_cursor_delete(&cursor);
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
    for (const auto& [name, list, keyword_shape] : params) {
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
        auto [cutoff, inserted] = cutoffs.try_emplace(ts_node_start_byte(list), 0);
        if (inserted) {
            cutoff->second = positional_cutoff(list);
        }
        f.params.keyword.push_back(keyword_shape && span.begin >= cutoff->second ? 1 : 0);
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

/// Whether the next Python token after `end` is `=` and not `==`: the only
/// reads that can be a keyword label. Skips what the tokenizer skips between
/// two tokens inside brackets: blanks, newlines, continuations and comments.
inline bool assigns_after(std::string_view source, std::size_t end) {
    while (end < source.size()) {
        const char c = source[end];
        if (c == '#') {
            end = source.find('\n', end);
            if (end == std::string_view::npos) {
                return false;
            }
        } else if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\\' && c != '\f') {
            return c == '=' && source.substr(end, 2) != "==";
        }
        ++end;
    }
    return false;
}

inline void
record_keyword_owner(Refs& refs, TSNode name, std::string_view source,
                     const std::pmr::unordered_map<std::uint64_t, std::uint32_t>& calls) {
    if (!assigns_after(source, ts_node_end_byte(name))) {
        return; // not `name=`: skip the parent walk, which starts at the root
    }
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
