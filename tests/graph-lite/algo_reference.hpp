// Naive reference implementations of graph-lite/algo.h and the path kernels,
// over a plain adjacency model read back through the public API. Each is the
// textbook definition with no optimization, so a disagreement points at the
// library. Header-only, inline.
#pragma once

#include "graph-lite.h"

#include "graph_dump.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <set>
#include <vector>

namespace graph_lite_test {

using Ids = std::vector<graph_lite_id>;

// The admitted subgraph: node ids ascending, edges as (from, to) indices.
struct Model {
    Ids ids;
    std::vector<std::vector<size_t>> out, in; // parallel edges repeat
    std::map<graph_lite_id, size_t> index;

    // tags empty = admit all, as the library's filter.
    Model(const graph_lite_graph* g, const std::set<graph_lite_tag>& node_tags = {},
          const std::set<graph_lite_tag>& edge_tags = {}) {
        for (const graph_lite_id id : drain(g, GRAPH_LITE_CURSOR_NODES)) {
            graph_lite_tag tag = 0;
            (void)graph_lite_node_tag(g, id, &tag);
            if (node_tags.empty() || node_tags.count(tag)) {
                index[id] = ids.size();
                ids.push_back(id);
            }
        }
        out.resize(ids.size());
        in.resize(ids.size());
        for (const graph_lite_id e : drain(g, GRAPH_LITE_CURSOR_EDGES)) {
            graph_lite_id from = 0, to = 0;
            graph_lite_tag tag = 0;
            (void)graph_lite_edge_info(g, e, &from, &to, &tag);
            if ((!edge_tags.empty() && !edge_tags.count(tag)) || !index.count(from) ||
                !index.count(to))
                continue;
            out[index[from]].push_back(index[to]);
            in[index[to]].push_back(index[from]);
        }
    }

    [[nodiscard]] size_t size() const { return ids.size(); }
};

inline std::vector<double> pagerank(const Model& m, double d, int rounds,
                                    const std::set<size_t>& seeds = {}) {
    const size_t n = m.size();
    std::vector<double> tele(n, seeds.empty() ? 1.0 / static_cast<double>(n) : 0.0);
    for (const size_t s : seeds)
        tele[s] = 1.0 / static_cast<double>(seeds.size());
    std::vector<double> rank = tele;
    for (int r = 0; r < rounds; ++r) {
        double dangling = 0;
        for (size_t u = 0; u < n; ++u)
            if (m.out[u].empty())
                dangling += rank[u];
        std::vector<double> next(n);
        for (size_t v = 0; v < n; ++v) {
            double pulled = 0;
            for (const size_t u : m.in[v])
                pulled += rank[u] / static_cast<double>(m.out[u].size());
            next[v] = (1 - d) * tele[v] + d * (pulled + dangling * tele[v]);
        }
        rank = next;
    }
    return rank;
}

// Nodes reachable from s within `hops` steps (direction by `reverse`).
inline std::vector<size_t> reach(const Model& m, size_t s, uint64_t hops, bool reverse) {
    std::vector<uint64_t> depth(m.size(), UINT64_MAX);
    std::deque<size_t> queue{s};
    depth[s] = 0;
    std::vector<size_t> found;
    while (!queue.empty()) {
        const size_t u = queue.front();
        queue.pop_front();
        if (depth[u] == hops)
            continue;
        for (const size_t w : reverse ? m.in[u] : m.out[u])
            if (depth[w] == UINT64_MAX) {
                depth[w] = depth[u] + 1;
                found.push_back(w);
                queue.push_back(w);
            }
    }
    return found;
}

// Component label per node: smallest id among nodes it mutually reaches.
inline Ids scc(const Model& m) {
    const size_t n = m.size();
    std::vector<std::vector<uint8_t>> r(n, std::vector<uint8_t>(n, 0));
    for (size_t s = 0; s < n; ++s) {
        r[s][s] = 1;
        for (const size_t w : reach(m, s, UINT64_MAX, false))
            r[s][w] = 1;
    }
    Ids label(n);
    for (size_t v = 0; v < n; ++v) {
        label[v] = m.ids[v];
        for (size_t w = 0; w < n; ++w)
            if (r[v][w] && r[w][v])
                label[v] = std::min(label[v], m.ids[w]);
    }
    return label;
}

inline Ids wcc(const Model& m) {
    Model undirected = m;
    for (size_t v = 0; v < m.size(); ++v)
        for (const size_t w : m.in[v])
            undirected.out[v].push_back(w);
    Ids label(m.size());
    for (size_t v = 0; v < m.size(); ++v) {
        label[v] = m.ids[v];
        for (const size_t w : reach(undirected, v, UINT64_MAX, false))
            label[v] = std::min(label[v], m.ids[w]);
    }
    return label;
}

inline Ids label_propagation(const Model& m, int rounds) {
    std::vector<size_t> label(m.size());
    for (size_t v = 0; v < m.size(); ++v)
        label[v] = v;
    for (int r = 0; r < rounds; ++r) {
        bool changed = false;
        for (size_t v = 0; v < m.size(); ++v) {
            std::map<size_t, int> votes;
            for (const size_t w : m.out[v])
                ++votes[label[w]];
            for (const size_t w : m.in[v])
                ++votes[label[w]];
            if (votes.empty())
                continue;
            size_t best = votes.begin()->first; // map order: ties to the smallest
            for (const auto& [candidate, count] : votes)
                if (count > votes[best])
                    best = candidate;
            if (best != label[v]) {
                label[v] = best;
                changed = true;
            }
        }
        if (!changed)
            break;
    }
    Ids out(m.size());
    for (size_t v = 0; v < m.size(); ++v)
        out[v] = m.ids[label[v]];
    return out;
}

} // namespace graph_lite_test
