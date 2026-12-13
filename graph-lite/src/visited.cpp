#include "visited.hpp"

#include <algorithm>
#include <cassert>

namespace graph_lite::internal {

// A page's value array starts at kNoIndex, "no value": entries a set-only
// insert put there before the first valued one must keep reading as such.
std::unique_ptr<uint32_t[]> Visited::valueless_page() {
    auto values = std::make_unique_for_overwrite<uint32_t[]>(kPageSlots);
    std::fill_n(values.get(), kPageSlots, kNoIndex);
    return values;
}

bool Visited::add(uint32_t node, uint32_t value, bool valued) {
    assert(node < slots_ && "a visited node is a dense node");
    if (flat_) {
        if (present(node))
            return false;
        if (valued)
            store_value(node, value); // the fallible half: presence follows it
        bits_[node / 64] |= uint64_t{1} << (node % 64);
        return true;
    }
    if (find_small(node) != nullptr)
        return false;
    // The walk has outgrown a table: from 1/64 of the slots on, the bitmap
    // costs at most 8 bytes per node touched.
    if (used_ + 1 > slots_ / 64 && slots_ >= kPageSlots) {
        flatten();
        return add(node, value, valued);
    }
    if ((used_ + 1) * 2 > table_.size())
        grow_small();
    const size_t mask = table_.size() - 1;
    size_t at = static_cast<size_t>(mix64(node)) & mask;
    while (table_[at].node != kNoIndex)
        at = (at + 1) & mask;
    table_[at] = Entry{node, value};
    ++used_;
    return true;
}

// Stores the value alone; the node reads as absent until its bit is set.
void Visited::store_value(uint32_t node, uint32_t value) {
    if (pages_.empty())
        pages_.resize((static_cast<size_t>(slots_) + kPageSlots - 1) / kPageSlots);
    std::unique_ptr<uint32_t[]>& page = pages_[node / kPageSlots];
    if (!page)
        page = valueless_page();
    page[node % kPageSlots] = value;
}

void Visited::grow_small() {
    size_t size = table_.empty() ? 16 : table_.size() * 2;
    if (table_.empty() && expected_ != UINT64_MAX) {
        // Sized from the walk's bound, but never past kPresizeCap entries: a
        // bound is an upper limit, not a forecast, and a walk that stops early
        // must not have paid for it. Discoveries grow the table from there.
        const uint64_t want = std::min({expected_, uint64_t{slots_ / 64 + 1}, kPresizeCap}) * 2;
        while (size < want)
            size *= 2;
    }
    std::vector<Entry> grown(size, Entry{kNoIndex, 0});
    const size_t mask = grown.size() - 1;
    for (const Entry& e : table_) {
        if (e.node == kNoIndex)
            continue;
        size_t at = static_cast<size_t>(mix64(e.node)) & mask;
        while (grown[at].node != kNoIndex)
            at = (at + 1) & mask;
        grown[at] = e;
    }
    table_.swap(grown);
}

void Visited::flatten() {
    // A throw part-way leaves flat_ unset: the table still answers, and the
    // values stored aside are written again by the next attempt.
    bits_.assign((static_cast<size_t>(slots_) + 63) / 64, 0);
    for (const Entry& e : table_) {
        if (e.node == kNoIndex)
            continue;
        if (e.value != kNoIndex) // a valueless entry reads the same from no page
            store_value(e.node, e.value);
        bits_[e.node / 64] |= uint64_t{1} << (e.node % 64);
    }
    std::vector<Entry>().swap(table_);
    flat_ = true;
}

uint64_t Visited::memory_bytes() const noexcept {
    uint64_t bytes = static_cast<uint64_t>(table_.capacity()) * sizeof(Entry) +
                     static_cast<uint64_t>(bits_.capacity()) * sizeof(uint64_t) +
                     static_cast<uint64_t>(pages_.capacity()) * sizeof(void*);
    for (const std::unique_ptr<uint32_t[]>& page : pages_)
        if (page)
            bytes += kPageSlots * sizeof(uint32_t);
    return bytes;
}

} // namespace graph_lite::internal
