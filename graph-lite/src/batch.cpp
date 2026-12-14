// Recording a batch (graph-lite/batch.h). Nothing here sees a graph: these
// calls may run on any thread, and the only checks are the ones a graph is
// not needed for. Each record is strong — a refused one leaves the batch as
// it was.
#include "batch.hpp"

#include "graph-lite.h"

#include "huge_pages.hpp"
#include "store.hpp" // CapacityError, kMaxSlots

#include <algorithm>
#include <cstring>
#include <memory>

namespace {

using graph_lite::internal::BatchOp;
using graph_lite::internal::OpType;

template <typename Fn>
graph_lite_status guarded(Fn&& fn) {
    try {
        return fn();
    } catch (...) {
        return GRAPH_LITE_ERR_OUT_OF_MEMORY;
    }
}

graph_lite_status record(graph_lite_batch* b, graph_lite_id id, const BatchOp& op) {
    if (!b || id == 0)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return guarded([&] {
        // Growth is the vector's own doubling, said here so that a large batch's
        // new room is asked for on large pages before the copy lands in it.
        if (b->ops.size() == b->ops.capacity())
            reserve_huge(b->ops, std::max<size_t>(b->ops.capacity() * 2, 16));
        b->ops.push_back(op);
        b->node_adds += op.type == OpType::add_node;
        b->edge_adds += op.type == OpType::add_edge;
        return GRAPH_LITE_OK;
    });
}

graph_lite_status record_set(graph_lite_batch* b, graph_lite_kind kind, graph_lite_id id,
                             const char* key, graph_lite_value_kind value_kind, uint64_t payload,
                             const char* text) {
    if (!b || !key || id == 0 || (kind != GRAPH_LITE_NODE && kind != GRAPH_LITE_EDGE) ||
        (value_kind == GRAPH_LITE_VALUE_STRING && !text))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return guarded([&] {
        const size_t keys = b->keys.size();
        const size_t text_size = b->texts.size();
        bool new_key = false;
        auto entry = b->key_index.end();
        // Key indices are u32 and apply loops over them: past kMaxSlots the
        // next key would alias key 0. Refused before anything changes.
        if (keys >= graph_lite::internal::kMaxSlots && !b->key_index.contains(key))
            throw graph_lite::internal::CapacityError("graph-lite: batch key space exhausted");
        try {
            const auto [it, added] = b->key_index.try_emplace(key, static_cast<uint32_t>(keys));
            entry = it;
            new_key = added;
            if (added)
                b->keys.emplace_back(key);
            if (text) {
                payload = text_size;
                b->texts.insert(b->texts.end(), text, text + std::strlen(text) + 1);
            }
            b->ops.push_back(BatchOp{OpType::set, static_cast<uint8_t>(kind),
                                     static_cast<uint8_t>(value_kind), it->second, id, 0, 0,
                                     payload});
            ++b->sets;
        } catch (...) {
            // Undo the partial record: the key, its index entry, the text.
            if (new_key) {
                b->key_index.erase(entry); // by iterator: cannot throw
                b->keys.resize(keys);
            }
            b->texts.resize(text_size);
            throw;
        }
        return GRAPH_LITE_OK;
    });
}

} // namespace

extern "C" {

graph_lite_status graph_lite_batch_create(graph_lite_batch** out) {
    if (!out)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return guarded([&] {
        *out = std::make_unique<graph_lite_batch>().release();
        return GRAPH_LITE_OK;
    });
}

void graph_lite_batch_destroy(graph_lite_batch* b) {
    delete b;
}

uint64_t graph_lite_batch_size(const graph_lite_batch* b) {
    return b ? b->ops.size() : 0;
}

graph_lite_status graph_lite_batch_add_node(graph_lite_batch* b, graph_lite_id id,
                                            graph_lite_tag tag) {
    return record(b, id, BatchOp{OpType::add_node, 0, 0, 0, id, 0, 0, tag});
}

graph_lite_status graph_lite_batch_add_edge(graph_lite_batch* b, graph_lite_id id,
                                            graph_lite_id from, graph_lite_id to,
                                            graph_lite_tag tag) {
    if (from == 0 || to == 0) // id 0 names nothing, as an endpoint too
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return record(b, id, BatchOp{OpType::add_edge, 0, 0, 0, id, from, to, tag});
}

graph_lite_status graph_lite_batch_remove_node(graph_lite_batch* b, graph_lite_id id) {
    return record(b, id, BatchOp{OpType::remove_node, 0, 0, 0, id, 0, 0, 0});
}

graph_lite_status graph_lite_batch_remove_edge(graph_lite_batch* b, graph_lite_id id) {
    return record(b, id, BatchOp{OpType::remove_edge, 0, 0, 0, id, 0, 0, 0});
}

graph_lite_status graph_lite_batch_set_int(graph_lite_batch* b, graph_lite_kind kind,
                                           graph_lite_id id, const char* key, int64_t value) {
    return record_set(b, kind, id, key, GRAPH_LITE_VALUE_INT, static_cast<uint64_t>(value),
                      nullptr);
}

graph_lite_status graph_lite_batch_set_double(graph_lite_batch* b, graph_lite_kind kind,
                                              graph_lite_id id, const char* key, double value) {
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return record_set(b, kind, id, key, GRAPH_LITE_VALUE_DOUBLE, bits, nullptr);
}

graph_lite_status graph_lite_batch_set_bool(graph_lite_batch* b, graph_lite_kind kind,
                                            graph_lite_id id, const char* key, int value) {
    return record_set(b, kind, id, key, GRAPH_LITE_VALUE_BOOL, value != 0 ? 1 : 0, nullptr);
}

graph_lite_status graph_lite_batch_set_string(graph_lite_batch* b, graph_lite_kind kind,
                                              graph_lite_id id, const char* key,
                                              const char* value) {
    return record_set(b, kind, id, key, GRAPH_LITE_VALUE_STRING, 0, value);
}

} // extern "C"
