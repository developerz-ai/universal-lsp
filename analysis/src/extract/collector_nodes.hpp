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

/// A definition kind whose members belong to it.
inline bool owns_members(DefKind kind) {
    return kind == DefKind::class_ || kind == DefKind::interface || kind == DefKind::type ||
           kind == DefKind::module;
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_COLLECTOR_NODES_HPP
