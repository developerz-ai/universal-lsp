// What the collector asks of a syntax node, shared by its parts.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_COLLECTOR_NODES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_COLLECTOR_NODES_HPP

#include "analysis/extract/file_facts.hpp"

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

/// What one file's definitions are numbered by (Defs::ordinal).
inline std::uint64_t definition_key(StrRef qualified, DefKind kind) {
    return (std::uint64_t{qualified.offset} << 8U) | static_cast<std::uint8_t>(kind);
}

/// A definition kind whose members belong to it.
inline bool owns_members(DefKind kind) {
    return kind == DefKind::class_ || kind == DefKind::interface || kind == DefKind::type ||
           kind == DefKind::module;
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_COLLECTOR_NODES_HPP
