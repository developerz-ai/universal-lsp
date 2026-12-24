#ifndef ULSP_ENGINE_INDEX_QUERY_EDGE_HPP
#define ULSP_ENGINE_INDEX_QUERY_EDGE_HPP

#include "analysis/graph/vocabulary.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

struct QueryEdge {
    std::uint32_t node = 0; // the other end, dense
    std::uint16_t candidates = 0;
    analysis::graph::EdgeKind kind = analysis::graph::EdgeKind::calls;
    analysis::graph::Provenance provenance = analysis::graph::Provenance::resolved;

    friend bool operator==(const QueryEdge&, const QueryEdge&) = default;
};

/// A slice of a block of edges: the edges themselves in memory, or a checkpoint's
/// packed records, decoded one at a time without copying the block. A packed record
/// has no candidate count: a candidate edge is in a set (candidate_sets.hpp).
class EdgeRecords {
    static constexpr std::uint8_t native_width = 8;
    static constexpr unsigned kind_bits = 5;
    static constexpr unsigned provenance_bits = 2;
    static constexpr unsigned tag_bits = kind_bits + provenance_bits;

    static QueryEdge read(const char* data, std::uint8_t width) noexcept {
        if (width == native_width) {
            QueryEdge edge;
            std::memcpy(&edge, data, sizeof(edge));
            return edge;
        }
        // The end of every packed section is padded for this fixed-width
        // load. memcpy also permits the unaligned start of a record.
        std::uint64_t word = 0;
        std::memcpy(&word, data, sizeof(word));
        word &= (std::uint64_t{1} << (width * 8U)) - 1;
        const auto node = word >> tag_bits;
        return {
            .node = node <= std::numeric_limits<std::uint32_t>::max()
                        ? static_cast<std::uint32_t>(node)
                        : std::numeric_limits<std::uint32_t>::max(),
            .kind = static_cast<analysis::graph::EdgeKind>(word &
                                                           ((std::uint64_t{1} << kind_bits) - 1)),
            .provenance = static_cast<analysis::graph::Provenance>(
                (word >> kind_bits) & ((std::uint64_t{1} << provenance_bits) - 1)),
        };
    }

public:
    /// The kind of a checkpoint's record that is no edge: its `node` is a candidate set.
    static constexpr auto names_set =
        static_cast<analysis::graph::EdgeKind>((1U << kind_bits) - 1U);
    static_assert(analysis::graph::kLastEdgeKind < names_set);

    class Iterator {
    public:
        using value_type = QueryEdge;
        using difference_type = std::ptrdiff_t;
        using pointer = void;
        using reference = QueryEdge;
        using iterator_category = std::input_iterator_tag;

        Iterator() = default;

        QueryEdge operator*() const noexcept { return read(at_, width_); }

        Iterator& operator++() noexcept {
            at_ += width_;
            return *this;
        }

        Iterator operator++(int) noexcept {
            const Iterator before = *this;
            ++*this;
            return before;
        }

        friend bool operator==(const Iterator& a, const Iterator& b) noexcept {
            return a.at_ == b.at_;
        }

    private:
        friend class EdgeRecords;

        Iterator(const char* at, std::uint8_t width) : at_(at), width_(width) {}

        const char* at_ = nullptr;
        std::uint8_t width_ = native_width;
    };

    EdgeRecords() = default;

    explicit EdgeRecords(std::span<const QueryEdge> edges) noexcept
        : data_(reinterpret_cast<const char*>(edges.data())), size_(edges.size()) {
        static_assert(sizeof(QueryEdge) == native_width);
    }

    /// Packs one section. Throws InvariantError for a candidate edge.
    static std::string pack(std::span<const QueryEdge> records);
    /// Validates the section's layout. QueryGraph checks what depends on the graph
    /// (a record's node or set, and its vocabulary).
    static EdgeRecords adopt(std::string_view bytes);

    std::size_t size() const noexcept { return size_; }

    bool empty() const noexcept { return size_ == 0; }

    QueryEdge operator[](std::size_t i) const noexcept { return read(data_ + i * width_, width_); }

    EdgeRecords subspan(std::size_t at, std::size_t size) const noexcept {
        return {at == 0 ? data_ : data_ + at * width_, size, width_};
    }

    Iterator begin() const noexcept { return {data_, width_}; }

    Iterator end() const noexcept { return {size_ == 0 ? data_ : data_ + size_ * width_, width_}; }

private:
    EdgeRecords(const char* data, std::size_t size, std::uint8_t width) noexcept
        : data_(data), size_(size), width_(width) {}

    const char* data_ = nullptr;
    std::size_t size_ = 0;
    std::uint8_t width_ = native_width;
};

/// The edges of one node in one direction, in the graph's order: a slice of a block,
/// or a copy of its own where some of them come out of candidate sets.
class QueryEdges {
public:
    using Iterator = EdgeRecords::Iterator;

    QueryEdges() = default;

    explicit QueryEdges(EdgeRecords slice) noexcept : slice_(slice) {}

    explicit QueryEdges(std::vector<QueryEdge> copy) noexcept : copy_(std::move(copy)) {}

    std::size_t size() const noexcept { return all().size(); }

    bool empty() const noexcept { return size() == 0; }

    QueryEdge operator[](std::size_t i) const noexcept { return all()[i]; }

    Iterator begin() const noexcept { return all().begin(); }

    Iterator end() const noexcept { return all().end(); }

private:
    EdgeRecords all() const noexcept { return copy_.empty() ? slice_ : EdgeRecords(copy_); }

    EdgeRecords slice_;
    std::vector<QueryEdge> copy_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_QUERY_EDGE_HPP
