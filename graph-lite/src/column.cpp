// One property column: the sparse run + pending buffer, or the dense arrays.
#include "columns.hpp"
#include "grow.hpp"

#include <algorithm>
#include <cassert>
#include <utility>

namespace graph_lite::internal {
namespace {

// A column is dense once at least one owner slot in eight carries the key.
bool dense_enough(uint64_t count, uint32_t owner_slots) noexcept {
    return count * 8 >= owner_slots;
}

auto owner_less = [](const Column::Entry& entry, uint32_t owner) { return entry.owner < owner; };

} // namespace

Column Column::from_entries(std::vector<Entry>&& entries, uint32_t owner_slots) {
    Column column;
    column.count_ = entries.size();
    if (!entries.empty() && dense_enough(entries.size(), owner_slots)) {
        column.kinds_.assign(owner_slots, 0);
        column.values_.assign(owner_slots, 0);
        for (const Entry& e : entries) {
            column.kinds_[e.owner] = static_cast<uint8_t>(e.kind + 1);
            column.values_[e.owner] = e.payload;
        }
        column.dense_ = true;
        return column;
    }
    entries.shrink_to_fit();
    column.run_ = std::move(entries);
    return column;
}

bool Column::find(uint32_t owner, Cell* out) const noexcept {
    if (dense_) {
        if (owner >= kinds_.size() || kinds_[owner] == 0)
            return false;
        *out = Cell{static_cast<uint8_t>(kinds_[owner] - 1), values_[owner]};
        return true;
    }
    const auto it = std::lower_bound(run_.begin(), run_.end(), owner, owner_less);
    if (it != run_.end() && it->owner == owner) {
        if (it->kind == kNoKind)
            return false; // an owner lives in the run or in pending, never both
        *out = Cell{it->kind, it->payload};
        return true;
    }
    const uint64_t* at = pending_index_.find(owner);
    if (at == nullptr)
        return false;
    const Entry& e = pending_[U64Map::value(at)];
    *out = Cell{e.kind, e.payload};
    return true;
}

void Column::set_dense(uint32_t owner, Cell cell, Cell* old) {
    if (owner >= kinds_.size()) {
        reserve_for(kinds_, static_cast<size_t>(owner) + 1);
        reserve_for(values_, static_cast<size_t>(owner) + 1);
        kinds_.resize(static_cast<size_t>(owner) + 1, 0); // reserved: cannot throw
        values_.resize(static_cast<size_t>(owner) + 1, 0);
    }
    *old =
        kinds_[owner] == 0 ? Cell{} : Cell{static_cast<uint8_t>(kinds_[owner] - 1), values_[owner]};
    if (kinds_[owner] == 0)
        ++count_;
    kinds_[owner] = static_cast<uint8_t>(cell.kind + 1);
    values_[owner] = cell.payload;
}

void Column::set(uint32_t owner, Cell cell, uint32_t owner_slots, Cell* old) {
    assert(owner < owner_slots && "a property owner has a dense slot");
    if (dense_) {
        set_dense(owner, cell, old);
        return;
    }
    const auto it = std::lower_bound(run_.begin(), run_.end(), owner, owner_less);
    if (it != run_.end() && it->owner == owner) { // overwrite or revive in place
        *old = Cell{it->kind, it->payload};
        if (it->kind == kNoKind)
            ++count_;
        it->kind = cell.kind;
        it->payload = cell.payload;
        return;
    }
    if (const uint64_t* at = pending_index_.find(owner)) {
        Entry& e = pending_[U64Map::value(at)];
        *old = Cell{e.kind, e.payload};
        e.kind = cell.kind;
        e.payload = cell.payload;
        return;
    }
    if (dense_enough(count_ + 1, owner_slots)) {
        make_dense(owner_slots);
        set_dense(owner, cell, old);
        return;
    }
    reserve_for(pending_, pending_.size() + 1);
    pending_index_.insert(owner, pending_.size());             // strong; the last fallible step
    pending_.push_back(Entry{owner, cell.kind, cell.payload}); // reserved: cannot throw
    ++count_;
    *old = Cell{};
}

void Column::prepare(uint64_t count, uint32_t owner_slots) {
    if (!dense_ && dense_enough(count_ + count, owner_slots))
        make_dense(owner_slots);
    if (dense_) {
        if (kinds_.size() < owner_slots) {
            reserve_for(kinds_, owner_slots);
            reserve_for(values_, owner_slots);
            kinds_.resize(owner_slots, 0); // reserved: cannot throw
            values_.resize(owner_slots, 0);
        }
        return;
    }
    reserve_for(pending_, pending_.size() + static_cast<size_t>(count));
    pending_index_.reserve(static_cast<size_t>(count));
}

void Column::set_prepared(uint32_t owner, Cell cell, Cell* old) noexcept {
    if (dense_) {
        assert(owner < kinds_.size() && "prepare() sized the column");
        set_dense(owner, cell, old); // sized: allocates nothing
        return;
    }
    const auto it = std::lower_bound(run_.begin(), run_.end(), owner, owner_less);
    if (it != run_.end() && it->owner == owner) {
        *old = Cell{it->kind, it->payload};
        if (it->kind == kNoKind)
            ++count_;
        it->kind = cell.kind;
        it->payload = cell.payload;
        return;
    }
    if (const uint64_t* at = pending_index_.find(owner)) {
        Entry& e = pending_[U64Map::value(at)];
        *old = Cell{e.kind, e.payload};
        e.kind = cell.kind;
        e.payload = cell.payload;
        return;
    }
    assert(pending_.size() < pending_.capacity() && "prepare() reserved the entry");
    pending_index_.insert_reserved(owner, pending_.size());
    pending_.push_back(Entry{owner, cell.kind, cell.payload}); // reserved: cannot throw
    ++count_;
    *old = Cell{};
}

void Column::make_dense(uint32_t owner_slots) {
    std::vector<uint8_t> kinds(owner_slots, 0);
    std::vector<uint64_t> values(owner_slots, 0);
    for_each([&](uint32_t owner, Cell cell) {
        kinds[owner] = static_cast<uint8_t>(cell.kind + 1);
        values[owner] = cell.payload;
    });
    kinds_ = std::move(kinds);
    values_ = std::move(values);
    std::vector<Entry>().swap(run_);
    std::vector<Entry>().swap(pending_);
    pending_index_ = U64Map{};
    dense_ = true;
}

bool Column::erase(uint32_t owner, Cell* old) noexcept {
    if (dense_) {
        if (owner >= kinds_.size() || kinds_[owner] == 0)
            return false;
        *old = Cell{static_cast<uint8_t>(kinds_[owner] - 1), values_[owner]};
        kinds_[owner] = 0;
        --count_;
        return true;
    }
    const auto it = std::lower_bound(run_.begin(), run_.end(), owner, owner_less);
    if (it != run_.end() && it->owner == owner) {
        if (it->kind == kNoKind)
            return false;
        *old = Cell{it->kind, it->payload};
        it->kind = kNoKind; // the rebuild drops it; nothing shifts now
        --count_;
        return true;
    }
    const uint64_t* at = pending_index_.find(owner);
    if (at == nullptr)
        return false;
    const auto position = static_cast<size_t>(U64Map::value(at));
    *old = Cell{pending_[position].kind, pending_[position].payload};
    if (position + 1 != pending_.size()) { // swap-remove
        pending_[position] = pending_.back();
        pending_index_.assign(pending_[position].owner, position);
    }
    pending_.pop_back();
    pending_index_.erase(owner);
    --count_;
    return true;
}

uint64_t Column::memory_bytes() const noexcept {
    return static_cast<uint64_t>(run_.capacity() + pending_.capacity()) * sizeof(Entry) +
           pending_index_.memory_bytes() + static_cast<uint64_t>(kinds_.capacity()) +
           static_cast<uint64_t>(values_.capacity()) * sizeof(uint64_t);
}

} // namespace graph_lite::internal
