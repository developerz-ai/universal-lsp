// What the collector asks of a syntax node, shared by its parts.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_COLLECTOR_NODES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_COLLECTOR_NODES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/parent_cache.hpp"

#include <memory_resource>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

inline bool zero_width(TSNode node) {
    return ts_node_end_byte(node) <= ts_node_start_byte(node);
}

inline Span span_of(TSNode node) {
    return {ts_node_start_byte(node), ts_node_end_byte(node)};
}

inline bool contains(Span outer, TSNode inner) {
    return outer.begin <= ts_node_start_byte(inner) && ts_node_end_byte(inner) <= outer.end;
}

/// A name with no receiver before it: `show`, not the one in `users.show`.
inline bool is_bare(TSNode name, std::string_view source) {
    const auto at = ts_node_start_byte(name);
    return at == 0 || std::string_view(".:>").find(source[at - 1]) == std::string_view::npos;
}

/// Python: `definition` is what a decorator is given.
inline bool under_a_decorator(TSNode definition) {
    const auto around = parse::parent_of(definition);
    return !ts_node_is_null(around) &&
           std::string_view(ts_node_type(around)) == "decorated_definition";
}

/// What one file's definitions are numbered by (Defs::ordinal).
inline std::uint64_t definition_key(StrRef qualified, DefKind kind) {
    return (std::uint64_t{qualified.offset} << 8U) | static_cast<std::uint8_t>(kind);
}

/// The languages of ECMAScript, whose imports are bindings of a module.
inline bool ecmascript(std::string_view language) {
    return language == "javascript" || language == "typescript" || language == "tsx";
}

/// The named leaves under `node`, in document order: the segments of a path.
std::pmr::vector<TSNode> named_leaves(TSNode node, std::pmr::memory_resource* scratch);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_COLLECTOR_NODES_HPP
