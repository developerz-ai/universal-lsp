#ifndef ULSP_ANALYSIS_SRC_EXTRACT_KEYWORD_OWNER_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_KEYWORD_OWNER_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <memory_resource>
#include <string_view>
#include <unordered_map>

namespace ulsp::analysis::extract::detail {

inline void
record_keyword_owner(Refs& refs, std::string_view language, TSNode name,
                     const std::pmr::unordered_map<std::uint64_t, std::uint32_t>& calls) {
    const auto parent = ts_node_parent(name);
    const bool keyword = language == "python" && !ts_node_is_null(parent) &&
                         std::string_view(ts_node_type(parent)) == "keyword_argument" &&
                         ts_node_eq(name, ts_node_child_by_field_name(parent, "name", 4));
    auto owner = kNone;
    if (keyword) {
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
    }
    refs.keyword_call.push_back(owner);
    refs.keyword_label.push_back(keyword ? 1 : 0);
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_KEYWORD_OWNER_HPP
