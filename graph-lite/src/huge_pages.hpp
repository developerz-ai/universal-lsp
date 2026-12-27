// Large arrays on large pages. A graph of millions of entities is built and
// read through arrays of tens of megabytes; on 4 KiB pages each first touch is
// a page fault and each random read may be a TLB miss, and together those can
// cost more than the work itself. Where the OS takes the hint (Linux,
// transparent huge pages in `madvise` or `always` mode) the arrays named here
// are backed by 2 MiB pages instead. Never required for correctness, and
// nothing at all elsewhere or for an array too small to hold one such page.
#ifndef GRAPH_LITE_HUGE_PAGES_HPP
#define GRAPH_LITE_HUGE_PAGES_HPP

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace graph_lite::internal {

// Arrays below this are left alone: the hint can only cover whole large pages
// inside the range, and a small array neither faults nor misses enough to care.
inline constexpr size_t kHugeAdviceFrom = size_t{4} << 20;

inline constexpr size_t kLargePage = size_t{2} << 20;

// The part of a range the hint is given for, from the range's first byte.
struct HugeRange {
    size_t offset;
    size_t length; // 0: the range gets no hint
};

// Every whole large page inside [address, address + bytes), and nothing else:
// a hint that reached past either end would be advice about someone else's
// memory. Nothing for a range below kHugeAdviceFrom.
[[nodiscard]] constexpr HugeRange huge_range(uintptr_t address, size_t bytes) noexcept {
    if (bytes < kHugeAdviceFrom)
        return {0, 0};
    const size_t offset = (kLargePage - address % kLargePage) % kLargePage;
    return {offset, (bytes - offset) / kLargePage * kLargePage};
}

// Asks for large pages behind huge_range of [data, data + bytes). Call it
// before the range is first written: pages already there stay as they are.
void advise_huge(void* data, size_t bytes) noexcept;

// reserve(count) with the hint given for the new room before anything is
// written there: what the vector holds already is copied onto large pages, and
// the fill that follows lands on them. May throw what reserve throws.
template <typename Vector>
void reserve_huge(Vector& vector, size_t count) {
    static_assert(std::is_trivially_copyable_v<typename Vector::value_type>);
    if (count <= vector.capacity())
        return;
    Vector grown;
    grown.reserve(count);
    advise_huge(grown.data(), grown.capacity() * sizeof(typename Vector::value_type));
    grown.insert(grown.end(), vector.begin(), vector.end());
    vector.swap(grown);
}

// resize(count) through reserve_huge.
template <typename Vector>
void resize_huge(Vector& vector, size_t count) {
    reserve_huge(vector, count);
    vector.resize(count);
}

// assign(count, value) through reserve_huge.
template <typename Vector>
void assign_huge(Vector& vector, size_t count, const typename Vector::value_type& value) {
    reserve_huge(vector, count);
    vector.assign(count, value);
}

} // namespace graph_lite::internal

#endif // GRAPH_LITE_HUGE_PAGES_HPP
