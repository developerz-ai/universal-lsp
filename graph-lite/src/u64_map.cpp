#include "u64_map.hpp"

#include <stdexcept>
#include <utility>

namespace graph_lite::internal {

bool U64Map::place(std::vector<Slot>& slots, uint64_t seed, Slot slot, uint32_t& reach) noexcept {
    const size_t mask = slots.size() - 1;
    size_t at = home(slot.key, seed, mask);
    for (uint32_t step = 0; step <= kMaxReach; ++step, at = (at + 1) & mask) {
        if (slots[at].stored != 0)
            continue;
        slots[at] = slot;
        if (step > reach)
            reach = step;
        return true;
    }
    return false;
}

void U64Map::insert(uint64_t key, uint64_t value) {
    assert(locate(key) == kAbsent && "insert of a present key");
    assert(value != UINT64_MAX && "value is unrepresentable");
    const Slot slot{key, value + 1};
    if ((used_ + 1) * 2 > slots_.size()) {
        rebuild(slots_.empty() ? 16 : slots_.size() * 2, &slot, false);
        return;
    }
    // Past kMaxReach (an insert_reserved overflow) or unable to land within
    // it: a crowded neighbourhood, scatter it.
    if (reach_ > kMaxReach || !place(slots_, seed_, slot, reach_)) {
        rebuild(slots_.size(), &slot, true);
        return;
    }
    ++used_;
}

void U64Map::reserve(size_t extra) {
    size_t capacity = slots_.empty() ? 16 : slots_.size();
    while ((used_ + extra) * 2 > capacity) {
        if (capacity > SIZE_MAX / 2 / sizeof(Slot))
            throw std::length_error("graph-lite: hash index cannot grow further");
        capacity *= 2;
    }
    if (capacity != slots_.size())
        rebuild(capacity, nullptr, false);
}

void U64Map::insert_reserved(uint64_t key, uint64_t value) noexcept {
    assert(locate(key) == kAbsent && "insert of a present key");
    assert(value != UINT64_MAX && "value is unrepresentable");
    assert((used_ + 1) * 2 <= slots_.size() && "insert_reserved without reserve");
    const Slot slot{key, value + 1};
    if (!place(slots_, seed_, slot, reach_)) {
        // Beyond kMaxReach: the next free slot. insert() restores the bound.
        const size_t mask = slots_.size() - 1;
        size_t at = home(key, seed_, mask);
        uint32_t step = 0;
        for (; slots_[at].stored != 0; at = (at + 1) & mask)
            ++step;
        slots_[at] = slot;
        if (step > reach_)
            reach_ = step;
    }
    ++used_;
}

void U64Map::rebuild(size_t capacity, const Slot* extra, bool reseed) {
    uint64_t generation = generation_;
    for (uint32_t attempt = 0;; ++attempt) {
        if (reseed || attempt > 0)
            ++generation;
        if (attempt > 0 && attempt % kSeedsPerSize == 0) {
            if (capacity > SIZE_MAX / 2 / sizeof(Slot))
                throw std::length_error("graph-lite: hash index cannot grow further");
            capacity *= 2;
        }
        const uint64_t seed = generation == 0 ? kFirstSeed : mix64(kFirstSeed + generation);
        std::vector<Slot> grown(capacity);
        uint32_t reach = 0;
        bool placed = extra == nullptr || place(grown, seed, *extra, reach);
        for (const Slot& slot : slots_)
            if (placed && slot.stored != 0)
                placed = place(grown, seed, slot, reach);
        if (!placed)
            continue;
        // Every allocation is behind us; commit.
        slots_.swap(grown);
        seed_ = seed;
        generation_ = generation;
        reach_ = reach;
        if (extra != nullptr)
            ++used_;
        ++rebuilds_;
        return;
    }
}

bool U64Map::erase(uint64_t key) noexcept {
    size_t hole = locate(key);
    if (hole == kAbsent)
        return false;
    // Backward shift: pull each later entry of the run into the hole when the
    // hole lies between its home and its slot. Distances only shrink.
    const size_t mask = slots_.size() - 1;
    for (size_t at = (hole + 1) & mask; slots_[at].stored != 0; at = (at + 1) & mask) {
        const size_t want = home(slots_[at].key, seed_, mask);
        if (((at - want) & mask) >= ((at - hole) & mask)) {
            slots_[hole] = slots_[at];
            hole = at;
        }
    }
    slots_[hole] = Slot{};
    --used_;
    return true;
}

} // namespace graph_lite::internal
