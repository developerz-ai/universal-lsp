#ifndef ULSP_ENGINE_INDEX_QUERY_EDGE_HPP
#define ULSP_ENGINE_INDEX_QUERY_EDGE_HPP

#include "analysis/graph/vocabulary.hpp"
#include "engine/core/packed_scalar_column.hpp"

#include <cstddef>
#include <cstdint>
#include <iterator>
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

/// An entire mapped block, normally owned by one immutable EdgeBlock.
class PackedQueryEdges {
public:
    std::size_t size() const noexcept { return nodes_.size(); }

    QueryEdge operator[](std::size_t i) const noexcept;

private:
    friend class QueryEdges;
    friend class QueryGraph;

    /// The destination and tag are all graph adoption needs to validate.
    QueryEdge endpoint(std::size_t i) const noexcept;

    PackedQueryEdges(core::PackedScalarColumn nodes, core::PackedScalarColumn tags,
                     core::PackedScalarColumn candidates)
        : nodes_(nodes), tags_(tags), candidates_(candidates) {}

    core::PackedScalarColumn nodes_;
    core::PackedScalarColumn tags_;
    core::PackedScalarColumn candidates_;
};

/// An immutable adjacency slice over live edges or a mapped edge block.
class QueryEdges {
public:
    class Iterator {
    public:
        using value_type = QueryEdge;
        using difference_type = std::ptrdiff_t;
        using pointer = void;
        using reference = QueryEdge;
        using iterator_category = std::input_iterator_tag;

        Iterator() = default;

        QueryEdge operator*() const noexcept {
            return packed_ ? (*packed_)[index_] : live_[index_];
        }

        Iterator& operator++() noexcept {
            ++index_;
            return *this;
        }

        Iterator operator++(int) noexcept {
            const Iterator before = *this;
            ++*this;
            return before;
        }

        friend bool operator==(const Iterator&, const Iterator&) = default;

    private:
        friend class QueryEdges;

        Iterator(const QueryEdge* live, const PackedQueryEdges* packed, std::size_t index)
            : live_(live), packed_(packed), index_(index) {}

        const QueryEdge* live_ = nullptr;
        const PackedQueryEdges* packed_ = nullptr;
        std::size_t index_ = 0;
    };

    QueryEdges() = default;

    explicit QueryEdges(std::span<const QueryEdge> edges) noexcept
        : live_(edges.data()), size_(edges.size()) {}

    explicit QueryEdges(const PackedQueryEdges& edges) noexcept
        : packed_(&edges), size_(edges.size()) {}

    QueryEdges(PackedQueryEdges&&) = delete;

    /// Each edge direction stores destinations, tags and candidate counts in
    /// separate packed scalar columns. Adoption validates the column layout.
    static std::string pack(std::span<const QueryEdge> edges);
    static PackedQueryEdges adopt(std::string_view bytes);

    std::size_t size() const noexcept { return size_; }

    bool empty() const noexcept { return size_ == 0; }

    QueryEdge operator[](std::size_t i) const noexcept {
        return packed_ ? (*packed_)[offset_ + i] : live_[offset_ + i];
    }

    QueryEdges subspan(std::size_t at, std::size_t size) const noexcept {
        QueryEdges result = *this;
        result.offset_ += at;
        result.size_ = size;
        return result;
    }

    Iterator begin() const noexcept { return {live_, packed_, offset_}; }

    Iterator end() const noexcept { return {live_, packed_, offset_ + size_}; }

private:
    const QueryEdge* live_ = nullptr;
    const PackedQueryEdges* packed_ = nullptr;
    std::size_t offset_ = 0;
    std::size_t size_ = 0;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_QUERY_EDGE_HPP
