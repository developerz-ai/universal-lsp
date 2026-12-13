// graph_lite_scc and graph_lite_wcc.
//
// SCC is Tarjan's algorithm with an explicit frame stack instead of
// recursion: a path of a million nodes is a million frames on the heap, not a
// stack overflow. WCC is union-find with path halving and union by size.
// Both name a component by its smallest node id — the smallest local index,
// since local order is id order — so labels do not depend on visit order.
#include "graph-lite.h"

#include "algo_support.hpp"

#include <vector>

namespace {

using namespace graph_lite::internal;

// Writes component-of-v as a local index into `of`; returns the count.
uint64_t strongly_connected(const Subgraph& graph, std::vector<uint32_t>& of) {
    const uint32_t n = graph.size();
    std::vector<uint32_t> index(n, kNoIndex);
    std::vector<uint32_t> low(n, 0);
    std::vector<uint8_t> on_stack(n, 0);
    std::vector<uint32_t> stack; // Tarjan's node stack

    struct Frame {
        uint32_t node;
        uint64_t next; // position in out_nbr still to visit
    };

    std::vector<Frame> frames; // replaces the recursion
    of.assign(n, kNoIndex);
    uint32_t counter = 0;
    uint64_t components = 0;
    for (uint32_t root = 0; root < n; ++root) {
        if (index[root] != kNoIndex)
            continue;
        frames.push_back({root, graph.out_off[root]});
        index[root] = low[root] = counter++;
        stack.push_back(root);
        on_stack[root] = 1;
        while (!frames.empty()) {
            Frame& frame = frames.back();
            const uint32_t v = frame.node;
            if (frame.next < graph.out_off[v + 1]) {
                const uint32_t w = graph.out_nbr[static_cast<size_t>(frame.next++)];
                if (index[w] == kNoIndex) { // "recurse"
                    index[w] = low[w] = counter++;
                    stack.push_back(w);
                    on_stack[w] = 1;
                    frames.push_back({w, graph.out_off[w]});
                } else if (on_stack[w]) {
                    low[v] = std::min(low[v], index[w]);
                }
                continue;
            }
            frames.pop_back(); // "return" from v
            if (!frames.empty())
                low[frames.back().node] = std::min(low[frames.back().node], low[v]);
            if (low[v] != index[v])
                continue;
            // v roots a component: pop it, name it by its smallest member.
            const size_t top = stack.size();
            size_t bottom = top;
            uint32_t smallest = v;
            do {
                --bottom;
                smallest = std::min(smallest, stack[bottom]);
            } while (stack[bottom] != v);
            for (size_t i = bottom; i < top; ++i) {
                on_stack[stack[i]] = 0;
                of[stack[i]] = smallest;
            }
            stack.resize(bottom);
            ++components;
        }
    }
    return components;
}

class DisjointSets {
public:
    explicit DisjointSets(uint32_t n) : parent_(n), size_(n, 1), smallest_(n) {
        for (uint32_t v = 0; v < n; ++v)
            parent_[v] = smallest_[v] = v;
    }

    uint32_t find(uint32_t v) noexcept {
        while (parent_[v] != v) {
            parent_[v] = parent_[parent_[v]]; // path halving
            v = parent_[v];
        }
        return v;
    }

    bool unite(uint32_t a, uint32_t b) noexcept {
        a = find(a);
        b = find(b);
        if (a == b)
            return false;
        if (size_[a] < size_[b])
            std::swap(a, b);
        parent_[b] = a; // union by size
        size_[a] += size_[b];
        smallest_[a] = std::min(smallest_[a], smallest_[b]);
        return true;
    }

    uint32_t smallest(uint32_t v) noexcept { return smallest_[find(v)]; }

private:
    std::vector<uint32_t> parent_;
    std::vector<uint32_t> size_;
    std::vector<uint32_t> smallest_;
};

uint64_t weakly_connected(const Subgraph& graph, std::vector<uint32_t>& of) {
    const uint32_t n = graph.size();
    DisjointSets sets(n);
    uint64_t components = n;
    for (uint32_t v = 0; v < n; ++v)
        for (const uint32_t w : graph.out(v))
            if (sets.unite(v, w))
                --components;
    of.resize(n);
    for (uint32_t v = 0; v < n; ++v)
        of[v] = sets.smallest(v);
    return components;
}

template <typename Algorithm>
graph_lite_status components(const graph_lite_graph* graph, const graph_lite_filter* filter,
                             graph_lite_id* ids, graph_lite_id* labels, uint64_t capacity,
                             uint64_t* out_count, uint64_t* out_components, Algorithm run) {
    if (!valid_output(graph, ids, labels, capacity, out_count))
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return guarded_algo([&] {
        const Store& store = graph->store;
        const CompiledFilter compiled(store, filter);
        graph_lite_status answer = GRAPH_LITE_OK;
        if (!sized(store, compiled, capacity, out_count, &answer)) {
            if (answer == GRAPH_LITE_OK && out_components)
                *out_components = 0;
            return answer;
        }
        Subgraph sub = admitted_nodes(store, compiled);
        with_out_edges(store, compiled, sub);
        std::vector<uint32_t> of;
        const uint64_t count = run(sub, of);
        // Nothing below allocates: outputs are written all or not at all.
        write_ids(sub, ids);
        for (uint32_t v = 0; v < sub.size(); ++v)
            labels[v] = sub.ids[of[v]];
        *out_count = sub.size();
        if (out_components)
            *out_components = count;
        return GRAPH_LITE_OK;
    });
}

} // namespace

extern "C" {

graph_lite_status graph_lite_scc(const graph_lite_graph* graph, const graph_lite_filter* filter,
                                 graph_lite_id* ids, graph_lite_id* components_out,
                                 uint64_t capacity, uint64_t* out_count, uint64_t* out_components) {
    return components(graph, filter, ids, components_out, capacity, out_count, out_components,
                      strongly_connected);
}

graph_lite_status graph_lite_wcc(const graph_lite_graph* graph, const graph_lite_filter* filter,
                                 graph_lite_id* ids, graph_lite_id* components_out,
                                 uint64_t capacity, uint64_t* out_count, uint64_t* out_components) {
    return components(graph, filter, ids, components_out, capacity, out_count, out_components,
                      weakly_connected);
}

} // extern "C"
