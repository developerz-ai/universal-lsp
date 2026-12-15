// Visited maps for walks: dense node -> u32 value (a queue index, a parent).
//
// Allocation follows the walk, never the graph: a walk that touches k nodes
// allocates O(k) bytes, whatever the node count. Two shapes, switched once:
//
//   - Small. Open addressing over (node, value), load at most 1/2, grown by
//     doubling. Every walk starts here, sized from its bound when it has one,
//     up to a small cap: the bound limits the walk, it does not predict it.
//   - Flat. Once the walk has touched 1/64 of the node slots, presence moves
//     to one bitmap over every slot: at most 8 bytes per node already touched,
//     and small enough to stay in cache (a million slots are 125 KB), so a
//     membership test on a random neighbour does not miss. Values, for the
//     walks that store them, go to pages of 4096 slots allocated the first
//     time a value lands in each, under a directory of one pointer per page.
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
        return flat_ ? present(node) : find_small(node) != nullptr;
    }

    // The value stored for node, or kNoIndex when absent or stored by the
    // set-only insert.
    [[nodiscard]] uint32_t find(uint32_t node) const noexcept {
        if (flat_) {
            const uint32_t* page = present(node) ? page_of(node) : nullptr;
            return page != nullptr ? page[node % kPageSlots] : kNoIndex;
        }
        const Entry* entry = find_small(node);
        return entry != nullptr ? entry->value : kNoIndex;
    }

    // Adds node -> value; false (and no change) if node is present. May throw
    // when storage grows; on a throw the map is unchanged.
    bool insert(uint32_t node, uint32_t value) { return add(node, value, true); }

    // Set use: adds node with no value. Inline once flat: a walk calls this
    // for every edge it scans.
    bool insert(uint32_t node) {
        if (!flat_)
            return add(node, kNoIndex, false);
        uint64_t& word = bits_[node / 64];
        const uint64_t bit = uint64_t{1} << (node % 64);
        const bool fresh = (word & bit) == 0;
        word |= bit;
        return fresh;
    }

    // The presence bitmap, one bit per node slot, once the set is flat; null
    // while the small table still answers. A walk's inner loop tests and sets
    // these itself (set use only: a bit set here carries no value).
    [[nodiscard]] uint64_t* flat_bits() noexcept { return flat_ ? bits_.data() : nullptr; }

    // Bytes held, for tests and accounting.
    [[nodiscard]] uint64_t memory_bytes() const noexcept;

private:
    static constexpr uint32_t kPageSlots = 4096;
    static constexpr uint64_t kPresizeCap = 512; // entries a bound may presize

    struct Entry {
        uint32_t node;
        uint32_t value;
    };

    [[nodiscard]] bool present(uint32_t node) const noexcept {
        return ((bits_[node / 64] >> (node % 64)) & 1U) != 0;
    }

    // Null when no value was ever stored on the node's page.
    [[nodiscard]] const uint32_t* page_of(uint32_t node) const noexcept {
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
    void store_value(uint32_t node, uint32_t value);
    void grow_small();
    void flatten();

    uint32_t slots_;
    uint64_t expected_;
    bool flat_ = false;
    std::vector<Entry> table_;
    size_t used_ = 0;                                // entries in table_
    std::vector<uint64_t> bits_;                     // flat: presence, one bit per slot
    std::vector<std::unique_ptr<uint32_t[]>> pages_; // flat: values; empty until one is stored
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_VISITED_HPP
