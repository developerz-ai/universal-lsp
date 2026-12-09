#include "engine/index/query_edge.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <vector>

namespace ulsp::indexer {
namespace {

constexpr std::size_t layout_bytes = 2 * sizeof(std::uint32_t);
constexpr unsigned kind_bits = 5;
constexpr unsigned provenance_bits = 2;
constexpr unsigned kind_mask = (1U << kind_bits) - 1;
static_assert(std::endian::native == std::endian::little);

core::InvariantError invalid_layout(const std::string& problem) {
    return {"indexer::QueryEdges", problem, "pack checkpoint edges with their recorded layout"};
}

std::uint64_t edge_tag(const QueryEdge& edge) {
    const auto kind = static_cast<unsigned>(edge.kind);
    const auto provenance = static_cast<unsigned>(edge.provenance);
    if (kind > kind_mask || provenance >= (1U << provenance_bits)) {
        throw invalid_layout("edge kind or provenance does not fit its field");
    }
    return (provenance << kind_bits) | kind;
}

} // namespace

QueryEdge PackedQueryEdges::operator[](std::size_t i) const noexcept {
    auto edge = endpoint(i);
    edge.candidates = static_cast<std::uint16_t>(candidates_[i]);
    return edge;
}

QueryEdge PackedQueryEdges::endpoint(std::size_t i) const noexcept {
    const auto tag = tags_[i];
    return {
        .node = static_cast<std::uint32_t>(nodes_[i]),
        .kind = static_cast<analysis::graph::EdgeKind>(tag & kind_mask),
        .provenance = static_cast<analysis::graph::Provenance>(tag >> kind_bits),
    };
}

std::string QueryEdges::pack(std::span<const QueryEdge> edges) {
    std::vector<std::uint64_t> column;
    column.reserve(edges.size());
    const auto pack_column = [&](std::uint8_t width, auto project) {
        column.clear();
        std::ranges::transform(edges, std::back_inserter(column), project);
        return core::PackedScalarColumn::encode(column, width);
    };
    const auto nodes = pack_column(4, &QueryEdge::node);
    const auto tags = pack_column(1, edge_tag);
    const auto candidates = pack_column(2, &QueryEdge::candidates);
    if (nodes.size() > std::numeric_limits<std::uint32_t>::max() ||
        tags.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw invalid_layout("checkpoint edge column exceeds the 32-bit section length");
    }

    const auto node_bytes = static_cast<std::uint32_t>(nodes.size());
    const auto tag_bytes = static_cast<std::uint32_t>(tags.size());
    std::string bytes(layout_bytes, '\0');
    bytes.reserve(layout_bytes + nodes.size() + tags.size() + candidates.size());
    std::memcpy(bytes.data(), &node_bytes, sizeof(node_bytes));
    std::memcpy(bytes.data() + sizeof(node_bytes), &tag_bytes, sizeof(tag_bytes));
    bytes += nodes;
    bytes += tags;
    bytes += candidates;
    return bytes;
}

PackedQueryEdges QueryEdges::adopt(std::string_view bytes) {
    if (bytes.size() < layout_bytes) {
        throw invalid_layout("checkpoint edges have no layout header");
    }
    std::uint32_t node_bytes = 0;
    std::uint32_t tag_bytes = 0;
    std::memcpy(&node_bytes, bytes.data(), sizeof(node_bytes));
    std::memcpy(&tag_bytes, bytes.data() + sizeof(node_bytes), sizeof(tag_bytes));
    bytes.remove_prefix(layout_bytes);
    if (node_bytes > bytes.size() || tag_bytes > bytes.size() - node_bytes) {
        throw invalid_layout("checkpoint edge column extends past its section");
    }
    const auto node = core::PackedScalarColumn::adopt(bytes.substr(0, node_bytes), 4);
    bytes.remove_prefix(node_bytes);
    const auto tag = core::PackedScalarColumn::adopt(bytes.substr(0, tag_bytes), 1);
    bytes.remove_prefix(tag_bytes);
    const auto candidates = core::PackedScalarColumn::adopt(bytes, 2);
    if (node.size() != tag.size() || node.size() != candidates.size()) {
        throw invalid_layout("checkpoint edge columns have different row counts");
    }
    return {node, tag, candidates};
}

} // namespace ulsp::indexer
