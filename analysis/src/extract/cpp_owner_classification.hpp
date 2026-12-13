#pragma once

#include <analysis/extract/file_facts.hpp>
#include <tree_sitter/api.h>

#include <memory_resource>
#include <string>
#include <string_view>
#include <unordered_map>

namespace ulsp::analysis::extract::detail {
inline bool cpp_inline_namespace(TSNode node) {
    if (std::string_view(ts_node_type(node)) != "namespace_definition") {
        return false;
    }
    for (std::uint32_t child = 0; child < ts_node_child_count(node); ++child) {
        if (std::string_view(ts_node_type(ts_node_child(node, child))) == "inline") {
            return true;
        }
    }
    return false;
}

inline void qualify_import(TSNode statement, std::string& spec) {
    if (std::string_view(ts_node_type(statement)) == "import_alias") {
        spec.insert(0, "namespace ");
    }
    if (std::string_view(ts_node_type(statement)) == "import_declaration") {
        for (std::uint32_t c = 0; c < ts_node_child_count(statement); ++c) {
            if (std::string_view(ts_node_type(ts_node_child(statement, c))) == "static") {
                spec.insert(0, "static ");
                break;
            }
        }
    }
}

inline void mark_cpp_using_enum(std::string_view language, std::string_view statement,
                                std::string& spec) {
    if (language == "cpp" && statement.starts_with("using enum ")) {
        spec.insert(0, "enum ");
    }
}

inline void classify_cpp_owners(FileFacts& f, std::pmr::memory_resource* scratch) {
    auto& defs = f.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (defs.kind[d] != DefKind::method ||
            (defs.parent[d] != kNone && defs.kind[defs.parent[d]] != DefKind::module)) {
            continue;
        }
        const auto qualified = f.str(defs.qualified_name[d]);
        const auto separator = qualified.rfind("::");
        if (separator == std::string_view::npos) {
            continue;
        }
        const auto owner = qualified.substr(0, separator);
        for (std::uint32_t p = 0; p < defs.size(); ++p) {
            if (defs.kind[p] == DefKind::module && f.str(defs.qualified_name[p]) == owner) {
                defs.kind[d] = DefKind::function;
                break;
            }
        }
    }
    std::pmr::unordered_map<std::uint64_t, std::uint32_t> corrected_ordinals(scratch);
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto key = (std::uint64_t{defs.qualified_name[d].offset} << 8U) |
                         static_cast<std::uint8_t>(defs.kind[d]);
        defs.ordinal[d] = corrected_ordinals[key]++;
    }
}
} // namespace ulsp::analysis::extract::detail
