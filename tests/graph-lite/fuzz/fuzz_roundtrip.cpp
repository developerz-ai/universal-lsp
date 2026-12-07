// op stream -> graph -> save -> load -> equal. Every graph the API can build
// must survive the format: the load succeeds, every node, edge, tag, adjacency
// list and property reads back the same, and the reloaded graph saves to the
// identical image (one byte image per logical graph).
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
            switch (op % 4) {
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

void expect_same(const graph_lite_graph* a, const graph_lite_graph* b) {
    if (graph_lite_node_count(a) != graph_lite_node_count(b) ||
        graph_lite_edge_count(a) != graph_lite_edge_count(b))
        fuzz::violated();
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
        for (const char* key : kKeys) {
            graph_lite_value_kind kx{}, ky{};
            const auto sx = graph_lite_property_kind(a, GRAPH_LITE_NODE, node, key, &kx);
            const auto sy = graph_lite_property_kind(b, GRAPH_LITE_NODE, node, key, &ky);
            if (sx != sy || (sx == GRAPH_LITE_OK && kx != ky))
                fuzz::violated();
        }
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
