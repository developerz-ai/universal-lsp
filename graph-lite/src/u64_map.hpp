// A private open-addressing map from uint64 keys to uint64 values: linear
// probing, power-of-two capacity, load factor at most 1/2, no deletion. Every
// table that uses it is rebuilt wholesale by compaction, so erase never pays
// for itself; leaving it out keeps probing free of tombstones.
//
// Every key is legal (tags span the full uint64 range), so occupancy lives in
// the value: a slot stores value + 1 and 0 means empty. A value of UINT64_MAX
// is therefore unrepresentable — the callers store codes and offsets far below.
//
// Fallibility is split from mutation so callers can keep the strong guarantee:
// reserve_one() is the only call that allocates, insert_reserved() cannot fail.
#ifndef GRAPH_LITE_U64_MAP_HPP
#define GRAPH_LITE_U64_MAP_HPP

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace graph_lite::internal {

// splitmix64's finalizer: cheap, and every input bit reaches every output bit,
// so sequential tags and ids spread over the table.
constexpr uint64_t mix64(uint64_t x) noexcept {
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}

class U64Map {
public:
    // Null when absent. The pointer is valid until the next reserve_one().
    [[nodiscard]] const uint64_t* find(uint64_t key) const noexcept {
        if (slots_.empty())
            return nullptr;
        const size_t mask = slots_.size() - 1;
        for (size_t at = static_cast<size_t>(mix64(key)) & mask;; at = (at + 1) & mask) {
            const Slot& slot = slots_[at];
            if (slot.stored == 0)
                return nullptr;
            if (slot.key == key)
                return &slot.stored; // stored is value + 1; value() unpacks
        }
    }

    static uint64_t value(const uint64_t* found) noexcept { return *found - 1; }

    // Guarantee that one more insert_reserved() needs no allocation. The only
    // fallible call; on a throw the map is unchanged.
    void reserve_one() {
        if ((used_ + 1) * 2 <= slots_.size())
            return;
        std::vector<Slot> grown(slots_.empty() ? 16 : slots_.size() * 2);
        const size_t mask = grown.size() - 1;
        for (const Slot& slot : slots_) {
            if (slot.stored == 0)
                continue;
            size_t at = static_cast<size_t>(mix64(slot.key)) & mask;
            while (grown[at].stored != 0)
                at = (at + 1) & mask;
            grown[at] = slot;
        }
        slots_.swap(grown);
    }

    // reserve_one() for `extra` inserts at once: afterwards that many
    // insert_reserved() calls need no allocation.
    void reserve(size_t extra) {
        size_t size = slots_.empty() ? 16 : slots_.size();
        while ((used_ + extra) * 2 > size)
            size *= 2;
        if (size == slots_.size())
            return;
        U64Map grown;
        grown.slots_.resize(size);
        for (const Slot& slot : slots_)
            if (slot.stored != 0)
                grown.insert_reserved(slot.key, slot.stored - 1);
        slots_.swap(grown.slots_);
    }

    // The key must be absent and reserve_one() must have run since the last
    // insert.
    void insert_reserved(uint64_t key, uint64_t value) noexcept {
        assert((used_ + 1) * 2 <= slots_.size() && "insert_reserved without reserve_one");
        assert(value != UINT64_MAX && "value is unrepresentable");
        const size_t mask = slots_.size() - 1;
        size_t at = static_cast<size_t>(mix64(key)) & mask;
        while (slots_[at].stored != 0)
            at = (at + 1) & mask;
        slots_[at] = Slot{key, value + 1};
        ++used_;
    }

    [[nodiscard]] size_t size() const noexcept { return used_; }

    [[nodiscard]] uint64_t memory_bytes() const noexcept {
        return static_cast<uint64_t>(slots_.capacity()) * sizeof(Slot);
    }

private:
    struct Slot {
        uint64_t key = 0;
        uint64_t stored = 0; // value + 1; 0 = empty
    };

    static_assert(sizeof(Slot) == 16, "a probe touches one 16-byte slot");

    std::vector<Slot> slots_;
    size_t used_ = 0;
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_U64_MAP_HPP
