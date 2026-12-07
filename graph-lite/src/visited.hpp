// Visited maps for walks: dense node -> u32 value (a queue index, a parent).
//
// Allocation follows the walk, never the graph: a walk that touches k nodes
// allocates O(k) bytes, whatever the node count. Two shapes, switched once:
//
//   - Small. Open addressing over (node, value), load at most 1/2, grown by
//     doubling. Every walk starts here, sized from its bound when it has one,
//     up to a small cap: the bound limits the walk, it does not predict it.
//   - Paged. Once the walk has touched 1/64 of the node slots, entries move
//     to pages of 4096 slots — a presence bitmap per page, plus a value array
//     the first time a value is stored there — allocated as the walk first
//     reaches each page, under a directory of one pointer per page. Probing
//     is gone; a lookup is two array reads.
//
// A walk that touches every node ends with about 4 bytes per node slot in
// values and 1 bit in presence, the cost of a flat array; a walk that touches
// ten nodes ends with a 16-entry table.
#ifndef GRAPH_LITE_VISITED_HPP
#define GRAPH_LITE_VISITED_HPP

#include "id_rank.hpp" // kNoIndex
#include "u64_map.hpp" // mix64

#include <cstdint>
#include <memory>
#include <vector>

namespace graph_lite::internal {

class Visited {
public:
    // `expected` bounds how many nodes the walk may insert (UINT64_MAX:
    // unknown); it sizes the first table. Allocates nothing until an insert.
    Visited(uint32_t slots, uint64_t expected) noexcept : slots_(slots), expected_(expected) {}

    [[nodiscard]] bool contains(uint32_t node) const noexcept {
        if (paged_) {
            const Page* page = page_of(node);
            return page != nullptr && page->has(node % kPageSlots);
        }
        return find_small(node) != nullptr;
    }

    // The value stored for node, or kNoIndex when absent or stored by the
    // set-only insert.
    [[nodiscard]] uint32_t find(uint32_t node) const noexcept {
        if (paged_) {
            const Page* page = page_of(node);
            if (page == nullptr || !page->has(node % kPageSlots) || !page->values)
                return kNoIndex;
            return page->values[node % kPageSlots];
        }
        const Entry* entry = find_small(node);
        return entry != nullptr ? entry->value : kNoIndex;
    }

    // Adds node -> value; false (and no change) if node is present. May throw
    // when storage grows; on a throw the map is unchanged.
    bool insert(uint32_t node, uint32_t value) { return add(node, value, true); }

    // Set use: adds node with no value.
    bool insert(uint32_t node) { return add(node, kNoIndex, false); }

    // Bytes held, for tests and accounting.
    [[nodiscard]] uint64_t memory_bytes() const noexcept;

private:
    static constexpr uint32_t kPageSlots = 4096;
    static constexpr uint64_t kPresizeCap = 512; // entries a bound may presize

    struct Entry {
        uint32_t node;
        uint32_t value;
    };

    struct Page {
        uint64_t bits[kPageSlots / 64] = {};
        std::unique_ptr<uint32_t[]> values; // allocated by the first valued insert

        [[nodiscard]] bool has(uint32_t at) const noexcept {
            return ((bits[at / 64] >> (at % 64)) & 1U) != 0;
        }
    };

    [[nodiscard]] const Page* page_of(uint32_t node) const noexcept {
        const size_t page = node / kPageSlots;
        return page < pages_.size() ? pages_[page].get() : nullptr;
    }

    [[nodiscard]] const Entry* find_small(uint32_t node) const noexcept {
        if (table_.empty())
            return nullptr;
        const size_t mask = table_.size() - 1;
        for (size_t at = static_cast<size_t>(mix64(node)) & mask;; at = (at + 1) & mask) {
            if (table_[at].node == kNoIndex)
                return nullptr;
            if (table_[at].node == node)
                return &table_[at];
        }
    }

    static std::unique_ptr<uint32_t[]> valueless_page();
    bool add(uint32_t node, uint32_t value, bool valued);
    void add_paged(uint32_t node, uint32_t value, bool valued);
    void grow_small();
    void page_out();

    uint32_t slots_;
    uint64_t expected_;
    bool paged_ = false;
    bool valued_ = false; // some insert stored a value
    std::vector<Entry> table_;
    size_t used_ = 0;
    std::vector<std::unique_ptr<Page>> pages_;
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_VISITED_HPP
