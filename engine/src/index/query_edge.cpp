#include "engine/index/query_edge.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <bit>

namespace ulsp::indexer {
namespace {

constexpr std::size_t layout_bytes = 1;
static_assert(std::endian::native == std::endian::little);

core::InvariantError invalid_layout(const std::string& problem) {
    return {"indexer::EdgeRecords", problem, "pack checkpoint edges with their recorded width"};
}

} // namespace

std::string EdgeRecords::pack(std::span<const QueryEdge> records) {
    std::uint32_t max_node = 0;
    for (const QueryEdge& record : records) {
        max_node = std::max(max_node, record.node);
    }
    const auto node_bits = static_cast<unsigned>(std::bit_width(max_node));
    const unsigned width = (node_bits + tag_bits + 7U) / 8U;
    const std::size_t padding = native_width - width;
    std::string bytes(layout_bytes + records.size() * width + padding, '\0');
    bytes[0] = static_cast<char>(width);
    std::size_t at = layout_bytes;
    for (const QueryEdge& record : records) {
        const auto kind = static_cast<unsigned>(record.kind);
        const auto provenance = static_cast<unsigned>(record.provenance);
        if (kind >= (1U << kind_bits) || provenance >= (1U << provenance_bits)) {
            throw invalid_layout("edge kind or provenance does not fit its field");
        }
        if (record.candidates != 0) {
            throw invalid_layout("a candidate edge outside a candidate set");
        }
        const auto word =
            (std::uint64_t{record.node} << tag_bits) | (provenance << kind_bits) | kind;
        std::memcpy(bytes.data() + at, &word, width);
        at += width;
    }
    return bytes;
}

EdgeRecords EdgeRecords::adopt(std::string_view bytes) {
    if (bytes.empty()) {
        throw invalid_layout("checkpoint edges have no layout header");
    }
    const auto width = static_cast<std::uint8_t>(bytes[0]);
    if (width == 0 || width >= native_width) {
        throw invalid_layout("checkpoint edges have an invalid record width");
    }
    const std::size_t overhead = layout_bytes + native_width - width;
    if (bytes.size() < overhead || (bytes.size() - overhead) % width != 0) {
        throw invalid_layout("checkpoint edges have a truncated record or padding");
    }
    return {bytes.data() + layout_bytes, (bytes.size() - overhead) / width, width};
}

} // namespace ulsp::indexer
