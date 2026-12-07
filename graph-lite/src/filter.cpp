// Filter handles (graph-lite/walk.h) and their compiled, per-store form.
#include "filter.hpp"

#include <algorithm>
#include <memory>

namespace graph_lite::internal {
namespace {

template <typename Fn>
graph_lite_status guarded(Fn&& fn) {
    try {
        return fn();
    } catch (...) {
        return GRAPH_LITE_ERR_OUT_OF_MEMORY;
    }
}

// One byte per code, set for the admitted ones. `codes` + 1 entries, so a
// set none of whose tags is stored is still non-empty: it restricts to
// nothing, which is what it means.
template <typename Find>
std::vector<uint8_t> compile(const std::vector<uint64_t>& tags, uint32_t codes, Find find) {
    std::vector<uint8_t> ok;
    if (tags.empty())
        return ok;
    ok.assign(static_cast<size_t>(codes) + 1, 0);
    for (const uint64_t tag : tags) {
        const uint32_t code = find(tag);
        if (code != kNoIndex)
            ok[code] = 1;
    }
    return ok;
}

graph_lite_status add_tag(std::vector<uint64_t>& tags, graph_lite_tag tag) {
    return guarded([&] {
        const auto at = std::lower_bound(tags.begin(), tags.end(), tag);
        if (at == tags.end() || *at != tag)
            tags.insert(at, tag);
        return GRAPH_LITE_OK;
    });
}

} // namespace

CompiledFilter::CompiledFilter(const Store& store, const graph_lite_filter* filter) {
    if (!filter)
        return;
    node_ok_ = compile(filter->node_tags, store.node_tag_codes(),
                       [&](uint64_t tag) { return store.find_node_tag(tag); });
    edge_ok_ = compile(filter->edge_tags, store.edge_tag_codes(),
                       [&](uint64_t tag) { return store.find_edge_tag(tag); });
}

CompiledFilter::CompiledFilter(const Store& store, int filter_node_tag, graph_lite_tag node_tag,
                               int filter_edge_tag, graph_lite_tag edge_tag) {
    if (filter_node_tag != 0)
        node_ok_ = compile({node_tag}, store.node_tag_codes(),
                           [&](uint64_t tag) { return store.find_node_tag(tag); });
    if (filter_edge_tag != 0)
        edge_ok_ = compile({edge_tag}, store.edge_tag_codes(),
                           [&](uint64_t tag) { return store.find_edge_tag(tag); });
}

} // namespace graph_lite::internal

extern "C" {

graph_lite_status graph_lite_filter_create(graph_lite_filter** out) {
    if (!out)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return graph_lite::internal::guarded([&] {
        *out = std::make_unique<graph_lite_filter>().release();
        return GRAPH_LITE_OK;
    });
}

void graph_lite_filter_destroy(graph_lite_filter* filter) {
    delete filter;
}

graph_lite_status graph_lite_filter_add_node_tag(graph_lite_filter* filter, graph_lite_tag tag) {
    if (!filter)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return graph_lite::internal::add_tag(filter->node_tags, tag);
}

graph_lite_status graph_lite_filter_add_edge_tag(graph_lite_filter* filter, graph_lite_tag tag) {
    if (!filter)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    return graph_lite::internal::add_tag(filter->edge_tags, tag);
}

} // extern "C"
