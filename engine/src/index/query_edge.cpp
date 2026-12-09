#include "engine/index/query_edge.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <bit>

namespace ulsp::indexer {
namespace {

constexpr std::size_t layout_bytes = 2;
static_assert(std::endian::native == std::endian::little);

core::InvariantError invalid_layout(const std::string& problem) {
    return {"indexer::QueryEdges", problem, "pack checkpoint edges with their recorded layout"};
}

} // namespace

std::string QueryEdges::pack(std::span<const QueryEdge> edges) {
    std::uint32_t max_node = 0;
    std::uint16_t max_candidates = 0;
    for (const QueryEdge& edge : edges) {
        max_node = std::max(max_node, edge.node);
        max_candidates = std::max(max_candidates, edge.candidates);
    }
    const auto candidate_bits = static_cast<unsigned>(std::bit_width(max_candidates));
    const auto node_bits = static_cast<unsigned>(std::bit_width(max_node));
    const unsigned width = (node_bits + tag_bits + candidate_bits + 7U) / 8U;
    const std::size_t padding = native_width - width;
    std::string bytes(layout_bytes + edges.size() * width + padding, '\0');
    bytes[0] = static_cast<char>(width);
    bytes[1] = static_cast<char>(candidate_bits);
    std::size_t at = layout_bytes;
    for (const QueryEdge& edge : edges) {
        const auto kind = static_cast<unsigned>(edge.kind);
        const auto provenance = static_cast<unsigned>(edge.provenance);
        if (kind >= (1U << kind_bits) || provenance >= (1U << provenance_bits)) {
            throw invalid_layout("edge kind or provenance does not fit its field");
        }
        const auto word = (std::uint64_t{edge.node} << (tag_bits + candidate_bits)) |
                          (std::uint64_t{edge.candidates} << tag_bits) | (provenance << kind_bits) |
                          kind;
        std::memcpy(bytes.data() + at, &word, width);
        at += width;
    }
    return bytes;
}

QueryEdges QueryEdges::adopt(std::string_view bytes) {
    if (bytes.size() < layout_bytes) {
        throw invalid_layout("checkpoint edges have no layout header");
    }
    const auto width = static_cast<std::uint8_t>(bytes[0]);
    const auto candidates = static_cast<std::uint8_t>(bytes[1]);
    if (width == 0 || width >= native_width || candidates > 16 ||
        tag_bits + candidates > width * 8U) {
        throw invalid_layout("checkpoint edges have an invalid record width or candidate field");
    }
    const std::size_t overhead = layout_bytes + native_width - width;
    if (bytes.size() < overhead || (bytes.size() - overhead) % width != 0) {
        throw invalid_layout("checkpoint edges have a truncated record or padding");
    }
    return {bytes.data() + layout_bytes, (bytes.size() - overhead) / width, {width, candidates}};
}

} // namespace ulsp::indexer
