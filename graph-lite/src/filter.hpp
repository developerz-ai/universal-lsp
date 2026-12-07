// Tag filters. The public handle (graph_lite_filter) holds tag VALUES; a walk
// or algorithm compiles it once against the store it reads into a byte per
// tag CODE, so the per-edge test is one indexed load, never a hash or search.
// The single-tag arguments of the older entry points compile to the same
// thing, so every walk runs one filter path.
#ifndef GRAPH_LITE_FILTER_HPP
#define GRAPH_LITE_FILTER_HPP

#include "graph-lite.h"

#include "store.hpp"

#include <cstdint>
#include <vector>

struct graph_lite_filter {
    std::vector<uint64_t> node_tags; // ascending, unique; empty admits all
    std::vector<uint64_t> edge_tags;
};

namespace graph_lite::internal {

class CompiledFilter {
public:
    // Admits everything.
    CompiledFilter() = default;

    // From a filter handle; null admits everything.
    CompiledFilter(const Store& store, const graph_lite_filter* filter);

    // From the single-tag arguments: a nonzero flag admits exactly that tag.
    CompiledFilter(const Store& store, int filter_node_tag, graph_lite_tag node_tag,
                   int filter_edge_tag, graph_lite_tag edge_tag);

    [[nodiscard]] bool admits_node(const Store& store, uint32_t node) const noexcept {
        return node_ok_.empty() || node_ok_[store.node_tag_code(node)] != 0;
    }

    [[nodiscard]] bool admits_edge(const Store& store, uint32_t edge) const noexcept {
        return edge_ok_.empty() || edge_ok_[store.edge_tag_code(edge)] != 0;
    }

    [[nodiscard]] bool admits_every_node() const noexcept { return node_ok_.empty(); }

    [[nodiscard]] bool admits_everything() const noexcept {
        return node_ok_.empty() && edge_ok_.empty();
    }

private:
    // Empty: no restriction. Otherwise one entry per tag code (plus a spare
    // so a set that matches no stored tag still restricts).
    std::vector<uint8_t> node_ok_;
    std::vector<uint8_t> edge_ok_;
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_FILTER_HPP
