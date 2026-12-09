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

namespace ulsp::indexer {

struct QueryEdge {
    std::uint32_t node = 0; // the other end, dense
    std::uint16_t candidates = 0;
    analysis::graph::EdgeKind kind = analysis::graph::EdgeKind::calls;
    analysis::graph::Provenance provenance = analysis::graph::Provenance::resolved;

    friend bool operator==(const QueryEdge&, const QueryEdge&) = default;
};

/// An immutable adjacency slice over live edges or packed checkpoint bytes.
/// Checkpoint edges are decoded one at a time without copying the edge block.
class QueryEdges {
    static constexpr std::uint8_t native_width = 8;
    static constexpr unsigned kind_bits = 5;
    static constexpr unsigned provenance_bits = 2;
    static constexpr unsigned tag_bits = kind_bits + provenance_bits;

    struct Layout {
        std::uint8_t width = native_width;
        std::uint8_t candidate_bits = 0;

        QueryEdge read(const char* data) const noexcept {
            if (width == native_width) {
                QueryEdge edge;
                std::memcpy(&edge, data, sizeof(edge));
                return edge;
            }
            // The end of every packed section is padded for this fixed-width
            // load. memcpy also permits the unaligned start of an edge.
            std::uint64_t word = 0;
            std::memcpy(&word, data, sizeof(word));
            word &= (std::uint64_t{1} << (width * 8U)) - 1;
            const auto node = word >> (tag_bits + candidate_bits);
            return {
                .node = node <= std::numeric_limits<std::uint32_t>::max()
                            ? static_cast<std::uint32_t>(node)
                            : std::numeric_limits<std::uint32_t>::max(),
                .candidates = static_cast<std::uint16_t>(
                    (word >> tag_bits) & ((std::uint64_t{1} << candidate_bits) - 1)),
                .kind = static_cast<analysis::graph::EdgeKind>(
                    word & ((std::uint64_t{1} << kind_bits) - 1)),
                .provenance = static_cast<analysis::graph::Provenance>(
                    (word >> kind_bits) & ((std::uint64_t{1} << provenance_bits) - 1)),
            };
        }
    };

public:
    class Iterator {
    public:
        using value_type = QueryEdge;
        using difference_type = std::ptrdiff_t;
        using pointer = void;
        using reference = QueryEdge;
        using iterator_category = std::input_iterator_tag;

        Iterator() = default;

        QueryEdge operator*() const noexcept { return layout_.read(at_); }

        Iterator& operator++() noexcept {
            at_ += layout_.width;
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
        friend class QueryEdges;

        Iterator(const char* at, Layout layout) : at_(at), layout_(layout) {}

        const char* at_ = nullptr;
        Layout layout_;
    };

    QueryEdges() = default;

    explicit QueryEdges(std::span<const QueryEdge> edges) noexcept
        : data_(reinterpret_cast<const char*>(edges.data())), size_(edges.size()) {
        static_assert(sizeof(QueryEdge) == native_width);
    }

    /// Packs one section and validates its layout upon adoption. QueryGraph
    /// checks graph-dependent invariants (edge target and vocabulary).
    static std::string pack(std::span<const QueryEdge> edges);
    static QueryEdges adopt(std::string_view bytes);

    std::size_t size() const noexcept { return size_; }

    bool empty() const noexcept { return size_ == 0; }

    QueryEdge operator[](std::size_t i) const noexcept {
        return layout_.read(data_ + i * layout_.width);
    }

    QueryEdges subspan(std::size_t at, std::size_t size) const noexcept {
        return QueryEdges(at == 0 ? data_ : data_ + at * layout_.width, size, layout_);
    }

    Iterator begin() const noexcept { return {data_, layout_}; }

    Iterator end() const noexcept {
        return {size_ == 0 ? data_ : data_ + size_ * layout_.width, layout_};
    }

private:
    QueryEdges(const char* data, std::size_t size, Layout layout) noexcept
        : data_(data), size_(size), layout_(layout) {}

    const char* data_ = nullptr;
    std::size_t size_ = 0;
    Layout layout_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_QUERY_EDGE_HPP
