#include "columns.hpp"

#include "graph-lite.h"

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
    column.sparse_ = std::move(entries);
    return column;
}

bool Column::find(uint32_t owner, Cell* out) const noexcept {
    if (dense_) {
        if (owner >= kinds_.size() || kinds_[owner] == 0)
            return false;
        *out = Cell{static_cast<uint8_t>(kinds_[owner] - 1), values_[owner]};
        return true;
    }
    const auto it = std::lower_bound(sparse_.begin(), sparse_.end(), owner, owner_less);
    if (it == sparse_.end() || it->owner != owner)
        return false;
    *out = Cell{it->kind, it->payload};
    return true;
}

void Column::set(uint32_t owner, Cell cell, uint32_t owner_slots) {
    assert(owner < owner_slots && "a property owner has a dense slot");
    if (!dense_) {
        const auto it = std::lower_bound(sparse_.begin(), sparse_.end(), owner, owner_less);
        if (it != sparse_.end() && it->owner == owner) {
            it->kind = cell.kind;
            it->payload = cell.payload;
            return;
        }
        if (!dense_enough(count_ + 1, owner_slots)) {
            const auto at = it - sparse_.begin();
            reserve_for(sparse_, sparse_.size() + 1);
            sparse_.insert(sparse_.begin() + at, Entry{owner, cell.kind, cell.payload});
            ++count_;
            return;
        }
        make_dense(owner_slots); // then fall through to the dense write
    }
    if (owner >= kinds_.size()) {
        reserve_for(kinds_, static_cast<size_t>(owner) + 1);
        reserve_for(values_, static_cast<size_t>(owner) + 1);
        kinds_.resize(static_cast<size_t>(owner) + 1, 0); // reserved: cannot throw
        values_.resize(static_cast<size_t>(owner) + 1, 0);
    }
    if (kinds_[owner] == 0)
        ++count_;
    kinds_[owner] = static_cast<uint8_t>(cell.kind + 1);
    values_[owner] = cell.payload;
}

void Column::make_dense(uint32_t owner_slots) {
    std::vector<uint8_t> kinds(owner_slots, 0);
    std::vector<uint64_t> values(owner_slots, 0);
    for (const Entry& e : sparse_) {
        kinds[e.owner] = static_cast<uint8_t>(e.kind + 1);
        values[e.owner] = e.payload;
    }
    kinds_ = std::move(kinds);
    values_ = std::move(values);
    std::vector<Entry>().swap(sparse_);
    dense_ = true;
}

bool Column::erase(uint32_t owner) noexcept {
    if (dense_) {
        if (owner >= kinds_.size() || kinds_[owner] == 0)
            return false;
        kinds_[owner] = 0;
        --count_;
        return true;
    }
    const auto it = std::lower_bound(sparse_.begin(), sparse_.end(), owner, owner_less);
    if (it == sparse_.end() || it->owner != owner)
        return false;
    sparse_.erase(it); // trivially copyable: cannot throw
    --count_;
    return true;
}

uint64_t Column::memory_bytes() const noexcept {
    return static_cast<uint64_t>(sparse_.capacity()) * sizeof(Entry) +
           static_cast<uint64_t>(kinds_.capacity()) +
           static_cast<uint64_t>(values_.capacity()) * sizeof(uint64_t);
}

bool PropertyStore::find(unsigned kind, uint32_t owner, const char* key, Cell* out) const noexcept {
    const uint32_t id = keys_.find(key);
    const std::vector<Column>& columns = columns_[kind];
    return id != kNoIndex && id < columns.size() && columns[id].find(owner, out);
}

void PropertyStore::set(unsigned kind, uint32_t owner, uint32_t owner_slots, const char* key,
                        Cell cell, const char* text) {
    const uint32_t id = keys_.intern(key);
    if (cell.kind == GRAPH_LITE_VALUE_STRING)
        cell.payload = strings_.intern(text);
    std::vector<Column>& columns = columns_[kind];
    if (id >= columns.size()) {
        reserve_for(columns, static_cast<size_t>(id) + 1);
        columns.resize(static_cast<size_t>(id) + 1); // reserved: cannot throw
    }
    columns[id].set(owner, cell, owner_slots);
}

bool PropertyStore::erase(unsigned kind, uint32_t owner, const char* key) noexcept {
    const uint32_t id = keys_.find(key);
    std::vector<Column>& columns = columns_[kind];
    return id != kNoIndex && id < columns.size() && columns[id].erase(owner);
}

PropertyStore PropertyStore::remapped(std::span<const uint32_t> node_remap, uint32_t node_slots,
                                      std::span<const uint32_t> edge_remap,
                                      uint32_t edge_slots) const {
    PropertyStore next;
    next.keys_ = keys_;
    for (unsigned kind = 0; kind < 2; ++kind) {
        const std::span<const uint32_t> remap = kind == 0 ? node_remap : edge_remap;
        const uint32_t slots = kind == 0 ? node_slots : edge_slots;
        next.columns_[kind].reserve(columns_[kind].size());
        for (const Column& column : columns_[kind]) {
            std::vector<Column::Entry> entries;
            column.for_each([&](uint32_t owner, Cell cell) {
                if (owner >= remap.size() || remap[owner] == kNoIndex)
                    return;
                if (cell.kind == GRAPH_LITE_VALUE_STRING)
                    cell.payload = next.strings_.intern(strings_.text(cell.payload));
                entries.push_back(Column::Entry{remap[owner], cell.kind, cell.payload});
            });
            next.columns_[kind].push_back(Column::from_entries(std::move(entries), slots));
        }
    }
    return next;
}

uint64_t PropertyStore::memory_bytes() const noexcept {
    uint64_t bytes = keys_.memory_bytes() + strings_.memory_bytes();
    for (const std::vector<Column>& columns : columns_) {
        bytes += static_cast<uint64_t>(columns.capacity()) * sizeof(Column);
        for (const Column& column : columns)
            bytes += column.memory_bytes();
    }
    return bytes;
}

} // namespace graph_lite::internal
