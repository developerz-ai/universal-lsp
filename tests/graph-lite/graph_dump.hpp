// A canonical text rendering of everything a graph answers through the C
// ABI: nodes and edges ascending with tags, degrees, every adjacency list, and the
// properties under a fixed key set. Two graphs that render equally answer
// every read the same way — the equality the batch, snapshot and compaction
// suites compare by. Header-only, inline; uses only the public header.
#pragma once

#include "graph-lite.h"

#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace graph_lite_test {

inline std::vector<graph_lite_id> drain(const graph_lite_graph* g, graph_lite_cursor_kind kind,
                                        graph_lite_id node = 0) {
    graph_lite_cursor* cursor = nullptr;
    std::vector<graph_lite_id> ids;
    if (graph_lite_cursor_open(g, kind, node, &cursor) != GRAPH_LITE_OK)
        return {UINT64_MAX}; // never a real listing: fails any comparison
    uint64_t count = 0;
    (void)graph_lite_cursor_drain(cursor, nullptr, 0, &count);
    ids.resize(static_cast<size_t>(count));
    if (count > 0)
        (void)graph_lite_cursor_drain(cursor, ids.data(), count, &count);
    graph_lite_cursor_destroy(cursor);
    return ids;
}

inline void dump_properties(std::ostringstream& out, const graph_lite_graph* g,
                            graph_lite_kind kind, graph_lite_id id,
                            const std::vector<std::string>& keys) {
    for (const std::string& key : keys) {
        graph_lite_value_kind vk{};
        if (graph_lite_property_kind(g, kind, id, key.c_str(), &vk) != GRAPH_LITE_OK)
            continue;
        out << ' ' << key << '=';
        switch (vk) {
        case GRAPH_LITE_VALUE_INT: {
            int64_t v = 0;
            (void)graph_lite_get_int(g, kind, id, key.c_str(), &v);
            out << 'i' << v;
            break;
        }
        case GRAPH_LITE_VALUE_DOUBLE: {
            double v = 0;
            (void)graph_lite_get_double(g, kind, id, key.c_str(), &v);
            out << 'd' << v;
            break;
        }
        case GRAPH_LITE_VALUE_BOOL: {
            int v = 0;
            (void)graph_lite_get_bool(g, kind, id, key.c_str(), &v);
            out << 'b' << v;
            break;
        }
        default: {
            size_t len = 0;
            (void)graph_lite_get_string(g, kind, id, key.c_str(), nullptr, 0, &len);
            std::string text(len + 1, '\0');
            (void)graph_lite_get_string(g, kind, id, key.c_str(), text.data(), text.size(), &len);
            text.resize(len);
            out << 's' << text;
        }
        }
    }
}

inline std::string dump(const graph_lite_graph* g, const std::vector<std::string>& keys = {}) {
    std::ostringstream out;
    out << "nodes " << graph_lite_node_count(g) << " edges " << graph_lite_edge_count(g) << '\n';
    for (const graph_lite_id node : drain(g, GRAPH_LITE_CURSOR_NODES)) {
        graph_lite_tag tag = 0;
        (void)graph_lite_node_tag(g, node, &tag);
        uint64_t out_degree = 0;
        uint64_t in_degree = 0;
        (void)graph_lite_node_out_degree(g, node, &out_degree);
        (void)graph_lite_node_in_degree(g, node, &in_degree);
        out << 'n' << node << " t" << tag << " deg " << out_degree << '/' << in_degree << " out";
        for (const graph_lite_id e : drain(g, GRAPH_LITE_CURSOR_OUT_EDGES, node))
            out << ' ' << e;
        out << " in";
        for (const graph_lite_id e : drain(g, GRAPH_LITE_CURSOR_IN_EDGES, node))
            out << ' ' << e;
        dump_properties(out, g, GRAPH_LITE_NODE, node, keys);
        out << '\n';
    }
    for (const graph_lite_id edge : drain(g, GRAPH_LITE_CURSOR_EDGES)) {
        graph_lite_id from = 0;
        graph_lite_id to = 0;
        graph_lite_tag tag = 0;
        (void)graph_lite_edge_info(g, edge, &from, &to, &tag);
        out << 'e' << edge << ' ' << from << "->" << to << " t" << tag;
        dump_properties(out, g, GRAPH_LITE_EDGE, edge, keys);
        out << '\n';
    }
    return out.str();
}

} // namespace graph_lite_test
