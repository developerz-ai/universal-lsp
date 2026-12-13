// Tag filters. The public handle (graph_lite_filter) holds tag VALUES; a walk
// or algorithm compiles it once against the store it reads into tag CODES, so
// the per-edge test is a compare or one indexed load, never a hash or search.
// One tag compiles to its code alone; several to a byte per stored code. A
// one-tag query therefore costs nothing per distinct tag in the graph. The
// single-tag arguments of the older entry points compile to the same thing, so
// every walk runs one filter path.
#ifndef GRAPH_LITE_FILTER_HPP
#define GRAPH_LITE_FILTER_HPP

#include "graph-lite.h"

#include "store.hpp"

#include <cstdint>
#include <span>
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

    // The admitted codes of one kind.
    class Codes {
    public:
        // Admits every code.
        Codes() = default;

        template <typename Find>
        Codes(std::span<const uint64_t> tags, uint32_t codes, Find find);

        [[nodiscard]] bool admits(uint32_t code) const noexcept {
            if (!table_.empty())
                return table_[code] != 0;
            return one_ == kAll || code == one_;
        }

        // Members of the admitted codes. One code is one lookup; several read
        // every stored code, as compiling them did.
        [[nodiscard]] uint64_t members(const Postings& postings) const noexcept;

        [[nodiscard]] bool admits_all() const noexcept { return table_.empty() && one_ == kAll; }

    private:
        // Never a stored code; kNoIndex (a tag the store lacks) admits nothing.
        static constexpr uint32_t kAll = kNoIndex - 1;

        uint32_t one_ = kAll;        // the single admitted code, when table_ is empty
        std::vector<uint8_t> table_; // one byte per stored code, for two tags or more
    };

    // An unfiltered kind answers before the tag code is read: on a walk that
    // is one random load per edge saved, not a compare saved.
    [[nodiscard]] bool admits_node(const Store& store, uint32_t node) const noexcept {
        return nodes_.admits_all() || nodes_.admits(store.node_tag_code(node));
    }

    [[nodiscard]] bool admits_edge(const Store& store, uint32_t edge) const noexcept {
        return edges_.admits_all() || edges_.admits(store.edge_tag_code(edge));
    }

    [[nodiscard]] bool admits_every_edge_tag() const noexcept { return edges_.admits_all(); }

    // Members of the admitted edge tags in a base, the removed ones included.
    [[nodiscard]] uint64_t tagged_edges(const BaseSegment& base) const noexcept {
        return edges_.members(base.edge_postings);
    }

    [[nodiscard]] bool admits_every_node() const noexcept { return nodes_.admits_all(); }

    [[nodiscard]] bool admits_everything() const noexcept {
        return nodes_.admits_all() && edges_.admits_all();
    }

private:
    Codes nodes_;
    Codes edges_;
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_FILTER_HPP
