// A batch: operations recorded off-graph, applied all or nothing
// (graph-lite/batch.h). Recording touches no graph and validates only what
// needs none; batch_apply.cpp decides everything else against the target.
#ifndef GRAPH_LITE_BATCH_HPP
#define GRAPH_LITE_BATCH_HPP

#include "graph-lite.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace graph_lite::internal {

enum class OpType : uint8_t { add_node, add_edge, remove_node, remove_edge, set };

struct BatchOp {
    OpType type;
    uint8_t owner_kind; // set: graph_lite_kind
    uint8_t value_kind; // set: graph_lite_value_kind
    uint32_t key;       // set: index into keys
    graph_lite_id id;
    graph_lite_id from; // add_edge
    graph_lite_id to;
    uint64_t value; // add_*: the tag; set: payload bits, or a text offset for strings
};

} // namespace graph_lite::internal

struct graph_lite_batch {
    struct Run {
        std::size_t count = 0;
        graph_lite_id first = 0;
        bool consecutive = true;

        void add(graph_lite_id id) noexcept {
            if (count == 0)
                first = id;
            consecutive &= id >= first && id - first == count;
            ++count;
        }
    };

    void append(const graph_lite::internal::BatchOp& op) {
        ops.push_back(op);
        using graph_lite::internal::OpType;
        if (op.type == OpType::add_node)
            nodes.add(op.id);
        else if (op.type == OpType::add_edge)
            edges.add(op.id);
        else if (op.type == OpType::set)
            ++sets;
    }

    [[nodiscard]] bool fresh_runs() const noexcept {
        return nodes.consecutive && edges.consecutive && nodes.count + edges.count == ops.size();
    }

    Run nodes;
    Run edges;
    std::size_t sets = 0;
    std::vector<graph_lite::internal::BatchOp> ops;
    std::vector<std::string> keys;
    std::unordered_map<std::string, uint32_t> key_index;
    std::vector<char> texts; // NUL-terminated string values, back to back
};

#endif // GRAPH_LITE_BATCH_HPP
