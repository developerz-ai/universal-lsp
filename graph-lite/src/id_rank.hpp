// Id -> dense-index translation and the tombstone bitsets.
//
// Ids are issued in ascending order and the store gives each one the next
// dense slot, so the dense index of an id is exactly the number of slotted ids
// below it: a rank query over a bitmap of slotted ids. IdRank keeps that bitmap
// in 1024-id blocks — 128 bytes of bits plus a u32 prefix rank, with a u16
// in-block prefix per word — and answers with a single word popcount.
//
// Only blocks holding a slotted id exist, so a file whose ids jump to 2^62
// costs one block, not 2^52 of them. A block is found through a direct table
// (block number -> block) while ids are dense enough for the table to stay
// small, and by binary search over block numbers once they are not.
//
// Appending is O(1) because ids only grow; compaction rebuilds from the
// survivors. A slot outlives its entity until then: removal clears the slot's
// bit in a LiveBits tombstone set, never the rank bit, so no dense index moves.
#ifndef GRAPH_LITE_ID_RANK_HPP
#define GRAPH_LITE_ID_RANK_HPP

#include <cstdint>
#include <span>
#include <vector>

namespace graph_lite::internal {

// "No dense index": absent id, end of a list, unmapped slot.
inline constexpr uint32_t kNoIndex = UINT32_MAX;

class IdRank {
public:
    static constexpr uint64_t kBlockBits = 1024;
    static constexpr uint64_t kWordsPerBlock = kBlockBits / 64;

    // Rank bitmap over ascending ids; the dense index of ids[i] is i.
    [[nodiscard]] static IdRank build(std::span<const uint64_t> ascending_ids);

    // Dense index of id, or kNoIndex if id was never slotted.
    [[nodiscard]] uint32_t lookup(uint64_t id) const noexcept;

    // Allocation half of an append: afterwards commit(id) cannot fail. Adds
    // empty blocks only, so a prepare that is never committed is invisible. id
    // must exceed every committed id.
    void prepare(uint64_t id);
    void commit(uint64_t id) noexcept;

    // Capacity for appending any subset of ids (each above every committed
    // id, in ascending order): afterwards prepare() for them allocates
    // nothing. Reserves only, so a reserve that is never used is invisible.
    void reserve_appends(std::span<const uint64_t> ids);

    [[nodiscard]] uint32_t size() const noexcept { return slotted_; }

    // True while blocks are found by direct table rather than binary search.
    [[nodiscard]] bool direct() const noexcept { return direct_; }

    [[nodiscard]] uint64_t memory_bytes() const noexcept;

private:
    [[nodiscard]] uint32_t find_block(uint64_t number) const noexcept;
    void drop_trailing_empty_blocks() noexcept;

    std::vector<uint64_t> numbers_; // block number (id / 1024) per block, ascending
    std::vector<uint32_t> ranks_;   // slotted ids before each block
    std::vector<uint64_t> words_;   // kWordsPerBlock per block
    std::vector<uint16_t> sub_;     // per word: slotted ids before it within its block
    std::vector<uint32_t> table_;   // direct mode: block number -> block, kNoIndex if none
    bool direct_ = true;
    uint32_t slotted_ = 0;
};

// One bit per dense slot; set = live.
class LiveBits {
public:
    [[nodiscard]] static LiveBits all_set(uint32_t count);

    [[nodiscard]] bool test(uint32_t slot) const noexcept {
        return (words_[slot / 64] >> (slot % 64)) & 1U;
    }

    void clear(uint32_t slot) noexcept { words_[slot / 64] &= ~(uint64_t{1} << (slot % 64)); }

    // Same split as IdRank: prepare allocates, push_prepared cannot fail.
    void prepare();
    // prepare() for `extra` pushes at once.
    void reserve(uint32_t extra);
    void push_prepared() noexcept;

    [[nodiscard]] uint32_t size() const noexcept { return size_; }

    [[nodiscard]] uint64_t memory_bytes() const noexcept {
        return static_cast<uint64_t>(words_.capacity()) * sizeof(uint64_t);
    }

private:
    std::vector<uint64_t> words_;
    uint32_t size_ = 0;
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_ID_RANK_HPP
