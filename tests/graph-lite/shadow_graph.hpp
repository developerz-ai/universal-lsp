// A graph kept the plainest way there is: ordered maps, every operation a loop
// over them, written from the public header and docs/graph-lite/data-model.md.
// What the library answers is compared with it after random operations
// (op_sequence.hpp). dump(Shadow) renders as dump(graph) in graph_dump.hpp does.
#pragma once

#include "graph-lite.h"

#include "graph_dump.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

namespace graph_lite_test {

using ShadowValue = std::variant<int64_t, double, bool, std::string>;
using ShadowProperties = std::map<std::string, ShadowValue>;

// Reserved ids nothing has used, as ranges: first -> one past the last.
class ShadowReservations {
public:
    void add(graph_lite_id first, uint64_t count) { ranges_[first] = first + count; }

    [[nodiscard]] bool contains(graph_lite_id id) const {
        const auto after = ranges_.upper_bound(id);
        return after != ranges_.begin() && id < std::prev(after)->second;
    }

    void use(graph_lite_id id) {
        const auto range = std::prev(ranges_.upper_bound(id));
        const auto [first, end] = *range;
        ranges_.erase(range);
        if (first < id)
            ranges_[first] = id;
        if (id + 1 < end)
            ranges_[id + 1] = end;
    }

    [[nodiscard]] const std::map<graph_lite_id, graph_lite_id>& ranges() const { return ranges_; }

private:
    std::map<graph_lite_id, graph_lite_id> ranges_;
};

struct Shadow {
    struct Node {
        graph_lite_tag tag = 0;
        ShadowProperties properties;
    };

    struct Edge {
        graph_lite_id from = 0;
        graph_lite_id to = 0;
        graph_lite_tag tag = 0;
        ShadowProperties properties;
    };

    std::map<graph_lite_id, Node> nodes;
    std::map<graph_lite_id, Edge> edges;
    graph_lite_id next_node = 1;
    graph_lite_id next_edge = 1;
    ShadowReservations reserved_nodes;
    ShadowReservations reserved_edges;

    void remove_node(graph_lite_id id) {
        std::erase_if(edges, [id](const auto& entry) {
            return entry.second.from == id || entry.second.to == id;
        });
        nodes.erase(id);
    }

    // The owner's properties, or null when nothing of that id is live.
    [[nodiscard]] ShadowProperties* properties(graph_lite_kind kind, graph_lite_id id) {
        if (kind == GRAPH_LITE_NODE) {
            const auto node = nodes.find(id);
            return node == nodes.end() ? nullptr : &node->second.properties;
        }
        const auto edge = edges.find(id);
        return edge == edges.end() ? nullptr : &edge->second.properties;
    }
};

inline void dump_properties(std::ostringstream& out, const ShadowProperties& properties,
                            const std::vector<std::string>& keys) {
    for (const std::string& key : keys) {
        const auto found = properties.find(key);
        if (found == properties.end())
            continue;
        out << ' ' << key << '=';
        const ShadowValue& value = found->second;
        if (const auto* integer = std::get_if<int64_t>(&value))
            out << 'i' << *integer;
        else if (const auto* real = std::get_if<double>(&value))
            out << 'd' << *real;
        else if (const auto* flag = std::get_if<bool>(&value))
            out << 'b' << (*flag ? 1 : 0);
        else
            out << 's' << std::get<std::string>(value);
    }
}

inline std::string dump(const Shadow& shadow, const std::vector<std::string>& keys) {
    std::map<graph_lite_id, std::vector<graph_lite_id>> out_of;
    std::map<graph_lite_id, std::vector<graph_lite_id>> into;
    for (const auto& [id, edge] : shadow.edges) { // ascending, so every list is
        out_of[edge.from].push_back(id);
        into[edge.to].push_back(id);
    }
    std::ostringstream out;
    out << "nodes " << shadow.nodes.size() << " edges " << shadow.edges.size() << '\n';
    for (const auto& [id, node] : shadow.nodes) {
        const std::vector<graph_lite_id>& leaving = out_of[id];
        const std::vector<graph_lite_id>& entering = into[id];
        out << 'n' << id << " t" << node.tag << " deg " << leaving.size() << '/' << entering.size()
            << " out";
        for (const graph_lite_id edge : leaving)
            out << ' ' << edge;
        out << " in";
        for (const graph_lite_id edge : entering)
            out << ' ' << edge;
        dump_properties(out, node.properties, keys);
        out << '\n';
    }
    for (const auto& [id, edge] : shadow.edges) {
        out << 'e' << id << ' ' << edge.from << "->" << edge.to << " t" << edge.tag;
        dump_properties(out, edge.properties, keys);
        out << '\n';
    }
    return out.str();
}

} // namespace graph_lite_test
