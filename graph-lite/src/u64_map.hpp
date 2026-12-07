// A private open-addressing map from uint64 keys to uint64 values: linear
// probing, power-of-two capacity, load factor at most 1/2.
//
// Every operation is bounded, including against chosen keys. Tags span the full
// uint64 range and come from callers and from files, so a fixed hash lets
// anyone pick keys that share one bucket; unbounded probing would then make n
// inserts cost n^2/2 probes. Instead no key may sit more than kMaxReach slots
// past its home bucket. An insert that cannot land within that reach rebuilds
// the table under the next seed of a fixed, deterministic sequence (and, after
// kSeedsPerSize failed seeds, at twice the capacity). Keys crafted to collide
// under one seed are scattered by the next, so a rebuild is rare and each one is
// O(n); a lookup never probes more than reach() + 1 slots, present or absent.
//
// Every key is legal, so occupancy lives in the value: a slot stores value + 1
// and 0 means empty. A value of UINT64_MAX is therefore unrepresentable — the
// callers store codes and indices far below.
//
// insert() and reserve() are the only calls that allocate, and both keep the
// strong guarantee: on a throw the map is unchanged. erase() shifts later
// entries back (no tombstones), so it cannot fail and never lengthens a probe.
//
// insert_reserved() is the no-fail insert for two-phase commits (a batch
// reserves, then commits without allocating). It lands within kMaxReach when
// it can; when it cannot, it takes the next free slot — load stays at most 1/2,
// so one exists — and reach() grows past kMaxReach. Lookups stay correct,
// bounded by reach(), and the next insert() rebuilds under a fresh seed, which
// restores the bound before it can compound.
#ifndef GRAPH_LITE_U64_MAP_HPP
#define GRAPH_LITE_U64_MAP_HPP

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace graph_lite::internal {

// splitmix64's finalizer: a bijection in which every input bit reaches every
// output bit, so sequential tags and ids spread over the table.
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
    // The longest distance a key may sit from its home bucket.
    static constexpr uint32_t kMaxReach = 64;
    // Seeds tried at one capacity before a rebuild doubles it.
    static constexpr uint32_t kSeedsPerSize = 4;
    // The seed every map starts with; the sequence after it is fixed too.
    static constexpr uint64_t kFirstSeed = 0x9e3779b97f4a7c15ULL;

    // Null when absent. The pointer is valid until the next insert or erase.
    [[nodiscard]] const uint64_t* find(uint64_t key) const noexcept {
        const size_t at = locate(key);
        return at == kAbsent ? nullptr : &slots_[at].stored; // value() unpacks
    }

    static uint64_t value(const uint64_t* found) noexcept { return *found - 1; }

    // The key must be absent. Strong guarantee.
    void insert(uint64_t key, uint64_t value);

    // Room for `extra` more keys: afterwards that many insert_reserved() calls
    // cannot fail. Strong guarantee.
    void reserve(size_t extra);

    // The key must be absent and reserve() must have made room. Cannot fail.
    void insert_reserved(uint64_t key, uint64_t value) noexcept;

    // Rewrite the value of a present key. Cannot fail.
    void assign(uint64_t key, uint64_t value) noexcept {
        const size_t at = locate(key);
        assert(at != kAbsent && "assign to an absent key");
        slots_[at].stored = value + 1;
    }

    // False when the key was absent.
    bool erase(uint64_t key) noexcept;

    [[nodiscard]] size_t size() const noexcept { return used_; }

    // fn(key, value) for every entry, in slot order.
    template <typename Fn>
    void for_each(Fn&& fn) const {
        for (const Slot& slot : slots_)
            if (slot.stored != 0)
                fn(slot.key, slot.stored - 1);
    }

    // Longest distance any key has been placed from its home since the last
    // rebuild; bounds every probe.
    [[nodiscard]] uint32_t reach() const noexcept { return reach_; }

    // Rebuilds so far, growth and reseeding both.
    [[nodiscard]] uint64_t rebuilds() const noexcept { return rebuilds_; }

    [[nodiscard]] uint64_t memory_bytes() const noexcept {
        return static_cast<uint64_t>(slots_.capacity()) * sizeof(Slot);
    }

private:
    struct Slot {
        uint64_t key = 0;
        uint64_t stored = 0; // value + 1; 0 = empty
    };

    static_assert(sizeof(Slot) == 16, "a probe touches one 16-byte slot");

    static constexpr size_t kAbsent = SIZE_MAX;

    [[nodiscard]] static size_t home(uint64_t key, uint64_t seed, size_t mask) noexcept {
        return static_cast<size_t>(mix64(key ^ seed)) & mask;
    }

    [[nodiscard]] size_t locate(uint64_t key) const noexcept {
        if (slots_.empty())
            return kAbsent;
        const size_t mask = slots_.size() - 1;
        size_t at = home(key, seed_, mask);
        for (uint32_t step = 0; step <= reach_; ++step, at = (at + 1) & mask) {
            const Slot& slot = slots_[at];
            if (slot.stored == 0)
                return kAbsent;
            if (slot.key == key)
                return at;
        }
        return kAbsent;
    }

    // Place into slots under seed within kMaxReach; false if it cannot.
    static bool place(std::vector<Slot>& slots, uint64_t seed, Slot slot, uint32_t& reach) noexcept;

    // Rebuild holding every key plus extra (when not null), at capacity or
    // larger. Strong.
    void rebuild(size_t capacity, const Slot* extra, bool reseed);

    std::vector<Slot> slots_;
    size_t used_ = 0;
    uint64_t seed_ = kFirstSeed;
    uint64_t generation_ = 0; // position in the seed sequence
    uint32_t reach_ = 0;
    uint64_t rebuilds_ = 0;
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_U64_MAP_HPP
