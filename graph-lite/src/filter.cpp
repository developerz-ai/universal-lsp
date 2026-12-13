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

graph_lite_status add_tag(std::vector<uint64_t>& tags, graph_lite_tag tag) {
    return guarded([&] {
        const auto at = std::lower_bound(tags.begin(), tags.end(), tag);
        if (at == tags.end() || *at != tag)
            tags.insert(at, tag);
        return GRAPH_LITE_OK;
    });
}

} // namespace

// No tags: everything. One: its code (kNoIndex when the store lacks the tag,
// which admits nothing). More: a byte per stored code, `codes` + 1 entries so
// a set none of whose tags is stored is still non-empty and restricts to
// nothing, which is what it means.
template <typename Find>
CompiledFilter::Codes::Codes(std::span<const uint64_t> tags, uint32_t codes, Find find) {
    if (tags.empty())
        return;
    if (tags.size() == 1) {
        one_ = find(tags.front());
        return;
    }
    table_.assign(static_cast<size_t>(codes) + 1, 0);
    for (const uint64_t tag : tags) {
        const uint32_t code = find(tag);
        if (code != kNoIndex)
            table_[code] = 1;
    }
}

uint64_t CompiledFilter::Codes::members(const Postings& postings) const noexcept {
    if (admits_all())
        return postings.members.size();
    if (table_.empty())
        return postings.of(one_).size();
    uint64_t count = 0;
    for (uint32_t code = 0; code < table_.size(); ++code)
        if (table_[code] != 0)
            count += postings.of(code).size();
    return count;
}

CompiledFilter::CompiledFilter(const Store& store, const graph_lite_filter* filter) {
    if (!filter)
        return;
    nodes_ = Codes(filter->node_tags, store.node_tag_codes(),
                   [&](uint64_t tag) { return store.find_node_tag(tag); });
    edges_ = Codes(filter->edge_tags, store.edge_tag_codes(),
                   [&](uint64_t tag) { return store.find_edge_tag(tag); });
}

CompiledFilter::CompiledFilter(const Store& store, int filter_node_tag, graph_lite_tag node_tag,
                               int filter_edge_tag, graph_lite_tag edge_tag) {
    // Spans over the arguments themselves: a one-tag filter allocates nothing.
    if (filter_node_tag != 0)
        nodes_ = Codes(std::span<const uint64_t>(&node_tag, 1), store.node_tag_codes(),
                       [&](uint64_t tag) { return store.find_node_tag(tag); });
    if (filter_edge_tag != 0)
        edges_ = Codes(std::span<const uint64_t>(&edge_tag, 1), store.edge_tag_codes(),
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
