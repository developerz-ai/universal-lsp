// bytes -> load. No input may crash, hang or read out of bounds (ASan), and an
// accepted input must be a graph the whole read surface can walk and that
// saves to a canonical image which loads back to the same bytes.
#include "fuzz_support.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace {

// Touch every read path the base segment serves.
void walk(const graph_lite_graph* g) {
    graph_lite_cursor* cursor = nullptr;
    if (graph_lite_cursor_open(g, GRAPH_LITE_CURSOR_NODES, 0, &cursor) != GRAPH_LITE_OK)
        fuzz::violated();
    graph_lite_id node = 0;
    std::vector<graph_lite_id> buffer(64);
    while (graph_lite_cursor_next(cursor, &node) == GRAPH_LITE_OK) {
        graph_lite_tag tag = 0;
        uint64_t degree = 0;
        size_t count = 0;
        if (graph_lite_node_tag(g, node, &tag) != GRAPH_LITE_OK ||
            graph_lite_node_out_degree(g, node, &degree) != GRAPH_LITE_OK)
            fuzz::violated();
        const graph_lite_status out =
            graph_lite_out_edges(g, node, buffer.data(), buffer.size(), &count);
        if (out != GRAPH_LITE_OK && out != GRAPH_LITE_ERR_BUFFER_TOO_SMALL)
            fuzz::violated();
        if (count != degree)
            fuzz::violated();
        const graph_lite_status in =
            graph_lite_in_edges(g, node, buffer.data(), buffer.size(), &count);
        if (in != GRAPH_LITE_OK && in != GRAPH_LITE_ERR_BUFFER_TOO_SMALL)
            fuzz::violated();
        int64_t integer = 0;
        (void)graph_lite_get_int(g, GRAPH_LITE_NODE, node, "k", &integer);
    }
    graph_lite_cursor_destroy(cursor);
}

// One image through the loader and, if accepted, through the read surface
// and a save/load cycle.
void check(std::span<const unsigned char> bytes) {
    fuzz::Graph graph;
    uint64_t offset = 0;
    if (fuzz::load(bytes, &graph, &offset) != GRAPH_LITE_OK) {
        if (offset > bytes.size())
            fuzz::violated(); // an error offset names a byte of the input
        return;
    }
    walk(graph.get());
    const std::vector<unsigned char> image = fuzz::save(graph.get());
    fuzz::Graph again;
    if (fuzz::load(image, &again, &offset) != GRAPH_LITE_OK)
        fuzz::violated();
    if (fuzz::save(again.get()) != image)
        fuzz::violated();
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    // As given: integrity checks must refuse every damaged byte.
    check({data, size});
    // Resealed: the same mutation with valid checksums reaches the
    // structural checks, where a crafted file would.
    std::vector<unsigned char> sealed(data, data + size);
    fuzz::reseal(sealed);
    check(sealed);
    return 0;
}
