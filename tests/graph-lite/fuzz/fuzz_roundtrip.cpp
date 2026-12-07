// op stream -> graph -> save -> load -> equal. Every graph the API can build
// must survive the format: the load succeeds, every node, edge, tag, adjacency
// list and typed property value (nodes and edges) reads back the same, and the
// reloaded graph saves to the identical image (one byte image per logical
// graph).
#include "fuzz_support.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

class Ops {
public:
    Ops(const uint8_t* data, size_t size) : data_(data), size_(size) {}

    [[nodiscard]] bool done() const { return at_ >= size_; }

    uint8_t byte() { return at_ < size_ ? data_[at_++] : 0; }

    uint64_t u64() {
        uint64_t value = 0;
        for (unsigned i = 0; i < 8; ++i)
            value |= static_cast<uint64_t>(byte()) << (8 * i);
        return value;
    }

private:
    const uint8_t* data_;
    size_t size_;
    size_t at_ = 0;
};

constexpr const char* kKeys[] = {"a", "b", "key", ""};

void build(Ops& ops, graph_lite_graph* g) {
    for (int budget = 0; budget < 4096 && !ops.done(); ++budget) {
        const uint8_t op = ops.byte();
        const uint64_t nodes = graph_lite_node_count(g) + 2;
        const auto pick = [&] { return static_cast<graph_lite_id>(1 + ops.byte() % (nodes * 2)); };
        graph_lite_id id = 0;
        switch (op % 8) {
        case 0:
            (void)graph_lite_add_node(g, ops.byte() % 6, &id);
            break;
        case 1:
        case 2: {
            const graph_lite_id from = pick();
            (void)graph_lite_add_edge(g, from, pick(), ops.byte() % 4, &id);
            break;
        }
        case 3:
            (void)graph_lite_remove_node(g, pick());
            break;
        case 4:
            (void)graph_lite_remove_edge(g, pick());
            break;
        default: {
            const auto kind = (op & 0x10) ? GRAPH_LITE_EDGE : GRAPH_LITE_NODE;
            const graph_lite_id owner = pick();
            const char* key = kKeys[ops.byte() % 4];
            // Bits 5-6, independent of the low bits that chose this branch:
            // `op % 4` here would never reach the integer setter.
            switch ((op >> 5) % 4) {
            case 0:
                (void)graph_lite_set_int(g, kind, owner, key, static_cast<int64_t>(ops.u64()));
                break;
            case 1: {
                const uint64_t bits = ops.u64();
                double value = 0;
                std::memcpy(&value, &bits, sizeof(value));
                (void)graph_lite_set_double(g, kind, owner, key, value);
                break;
            }
            case 2:
                (void)graph_lite_set_bool(g, kind, owner, key, ops.byte() & 1);
                break;
            default: {
                const std::string value(ops.byte() % 40, static_cast<char>('a' + ops.byte() % 26));
                (void)graph_lite_set_string(g, kind, owner, key, value.c_str());
                break;
            }
            }
        }
        }
    }
}

std::vector<graph_lite_id> list(const graph_lite_graph* g, graph_lite_id node, bool out) {
    size_t count = 0;
    const auto fn = out ? graph_lite_out_edges : graph_lite_in_edges;
    (void)fn(g, node, nullptr, 0, &count);
    std::vector<graph_lite_id> ids(count);
    if (count > 0 && fn(g, node, ids.data(), ids.size(), &count) != GRAPH_LITE_OK)
        fuzz::violated();
    return ids;
}

// The typed value under `key`, as bytes: equal bytes are equal values, NaN
// payloads and signed zeros included. Empty when the owner has no such key.
std::string value_of(const graph_lite_graph* g, graph_lite_kind kind, graph_lite_id owner,
                     const char* key) {
    graph_lite_value_kind type{};
    if (graph_lite_property_kind(g, kind, owner, key, &type) != GRAPH_LITE_OK)
        return {};
    std::string out(1, static_cast<char>('0' + type));
    const auto append = [&out](const void* p, size_t n) {
        out.append(static_cast<const char*>(p), n);
    };
    switch (type) {
    case GRAPH_LITE_VALUE_INT: {
        int64_t v = 0;
        if (graph_lite_get_int(g, kind, owner, key, &v) != GRAPH_LITE_OK)
            fuzz::violated();
        append(&v, sizeof(v));
        break;
    }
    case GRAPH_LITE_VALUE_DOUBLE: {
        double v = 0;
        if (graph_lite_get_double(g, kind, owner, key, &v) != GRAPH_LITE_OK)
            fuzz::violated();
        append(&v, sizeof(v));
        break;
    }
    case GRAPH_LITE_VALUE_BOOL: {
        int v = 0;
        if (graph_lite_get_bool(g, kind, owner, key, &v) != GRAPH_LITE_OK)
            fuzz::violated();
        append(&v, sizeof(v));
        break;
    }
    case GRAPH_LITE_VALUE_STRING: {
        char text[64] = {};
        size_t length = 0;
        if (graph_lite_get_string(g, kind, owner, key, text, sizeof(text), &length) !=
            GRAPH_LITE_OK)
            fuzz::violated();
        append(text, length);
        break;
    }
    default: // a kind this build does not know: a finding in itself
        fuzz::violated();
    }
    return out;
}

void expect_same_values(const graph_lite_graph* a, const graph_lite_graph* b, graph_lite_kind kind,
                        graph_lite_id owner) {
    for (const char* key : kKeys)
        if (value_of(a, kind, owner, key) != value_of(b, kind, owner, key))
            fuzz::violated();
}

void expect_same(const graph_lite_graph* a, const graph_lite_graph* b) {
    if (graph_lite_node_count(a) != graph_lite_node_count(b) ||
        graph_lite_edge_count(a) != graph_lite_edge_count(b))
        fuzz::violated();
    graph_lite_cursor* edges = nullptr;
    if (graph_lite_cursor_open(a, GRAPH_LITE_CURSOR_EDGES, 0, &edges) != GRAPH_LITE_OK)
        fuzz::violated();
    graph_lite_id edge = 0;
    while (graph_lite_cursor_next(edges, &edge) == GRAPH_LITE_OK)
        expect_same_values(a, b, GRAPH_LITE_EDGE, edge);
    graph_lite_cursor_destroy(edges);
    graph_lite_cursor* cursor = nullptr;
    if (graph_lite_cursor_open(a, GRAPH_LITE_CURSOR_NODES, 0, &cursor) != GRAPH_LITE_OK)
        fuzz::violated();
    graph_lite_id node = 0;
    while (graph_lite_cursor_next(cursor, &node) == GRAPH_LITE_OK) {
        graph_lite_tag x = 0, y = 0;
        if (graph_lite_node_tag(b, node, &y) != GRAPH_LITE_OK ||
            graph_lite_node_tag(a, node, &x) != GRAPH_LITE_OK || x != y)
            fuzz::violated();
        if (list(a, node, true) != list(b, node, true) ||
            list(a, node, false) != list(b, node, false))
            fuzz::violated();
        expect_same_values(a, b, GRAPH_LITE_NODE, node);
    }
    graph_lite_cursor_destroy(cursor);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    fuzz::Graph source;
    graph_lite_graph* raw = nullptr;
    if (graph_lite_graph_create(&raw) != GRAPH_LITE_OK)
        fuzz::violated();
    source.reset(raw);
    Ops ops(data, size);
    build(ops, source.get());

    // The source against its reload, value by value, BEFORE the byte check:
    // an encoder that loses a value still reloads to the same bytes.
    const std::vector<unsigned char> image = fuzz::save(source.get());
    fuzz::Graph loaded;
    uint64_t offset = 0;
    if (fuzz::load(image, &loaded, &offset) != GRAPH_LITE_OK || offset != image.size())
        fuzz::violated();
    expect_same(source.get(), loaded.get());
    if (fuzz::save(loaded.get()) != image)
        fuzz::violated();
    return 0;
}
