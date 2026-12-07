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
    if (paged_) {
        const Page* page = page_of(node);
        if (page != nullptr && page->has(node % kPageSlots))
            return false;
        add_paged(node, value, valued);
        return true;
    }
    if (find_small(node) != nullptr)
        return false;
    // The walk has outgrown a table: 1/64 of the slots is where pages, at
    // ~4 bytes a slot once full, stop costing more than the table's probes.
    if (used_ + 1 > slots_ / 64 && slots_ >= kPageSlots) {
        page_out();
        add_paged(node, value, valued);
        return true;
    }
    if ((used_ + 1) * 2 > table_.size())
        grow_small();
    const size_t mask = table_.size() - 1;
    size_t at = static_cast<size_t>(mix64(node)) & mask;
    while (table_[at].node != kNoIndex)
        at = (at + 1) & mask;
    table_[at] = Entry{node, value};
    ++used_;
    valued_ = valued_ || valued;
    return true;
}

void Visited::add_paged(uint32_t node, uint32_t value, bool valued) {
    const size_t index = node / kPageSlots;
    std::unique_ptr<Page>& slot = pages_[index];
    std::unique_ptr<Page> fresh;
    if (!slot)
        fresh = std::make_unique<Page>();
    Page& page = slot ? *slot : *fresh;
    if (valued && !page.values)
        page.values = valueless_page(); // the last fallible step
    if (fresh)
        slot = std::move(fresh);
    const uint32_t at = node % kPageSlots;
    page.bits[at / 64] |= uint64_t{1} << (at % 64);
    if (page.values)
        page.values[at] = value;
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

void Visited::page_out() {
    std::vector<std::unique_ptr<Page>> pages((static_cast<size_t>(slots_) + kPageSlots - 1) /
                                             kPageSlots);
    for (const Entry& e : table_) {
        if (e.node == kNoIndex)
            continue;
        std::unique_ptr<Page>& page = pages[e.node / kPageSlots];
        if (!page)
            page = std::make_unique<Page>();
        if (valued_ && !page->values)
            page->values = valueless_page();
        const uint32_t at = e.node % kPageSlots;
        page->bits[at / 64] |= uint64_t{1} << (at % 64);
        if (page->values)
            page->values[at] = e.value;
    }
    // Every allocation is behind us.
    pages_ = std::move(pages);
    std::vector<Entry>().swap(table_);
    paged_ = true;
}

uint64_t Visited::memory_bytes() const noexcept {
    uint64_t bytes = static_cast<uint64_t>(table_.capacity()) * sizeof(Entry) +
                     static_cast<uint64_t>(pages_.capacity()) * sizeof(void*);
    for (const std::unique_ptr<Page>& page : pages_)
        if (page)
            bytes += sizeof(Page) + (page->values ? kPageSlots * sizeof(uint32_t) : 0);
    return bytes;
}

} // namespace graph_lite::internal
