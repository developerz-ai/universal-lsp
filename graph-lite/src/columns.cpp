// The property store: key table, columns, string pool, and the churn-driven
// rebuild that keeps all three proportional to the live cells.
#include "columns.hpp"

#include "graph-lite.h"

#include "grow.hpp"

#include <algorithm>
#include <cassert>
#include <utility>

namespace graph_lite::internal {
namespace {

// Below this much churn a rebuild costs more than the garbage it frees.
constexpr uint64_t kMinChurn = 1024;

bool test_bit(const std::vector<uint64_t>& bits, uint32_t at) noexcept {
    return at / 64 < bits.size() && ((bits[at / 64] >> (at % 64)) & 1U) != 0;
}

void set_bit(std::vector<uint64_t>& bits, uint32_t at) noexcept {
    bits[at / 64] |= uint64_t{1} << (at % 64);
}

} // namespace

bool PropertyStore::find(unsigned kind, uint32_t owner, const char* key, Cell* out) const noexcept {
    const uint32_t id = layout_.keys.find(key);
    const std::vector<Column>& columns = layout_.columns[kind];
    return id != kNoIndex && id < columns.size() && columns[id].find(owner, out);
}

const Column* PropertyStore::column(unsigned kind, const char* key) const noexcept {
    const uint32_t id = layout_.keys.find(key);
    const std::vector<Column>& columns = layout_.columns[kind];
    return id != kNoIndex && id < columns.size() ? &columns[id] : nullptr;
}

void PropertyStore::set(unsigned kind, uint32_t owner, uint32_t owner_slots, const char* key,
                        Cell cell, const char* text) {
    const uint32_t id = layout_.keys.intern(key); // before the string: nothing to undo
    if (cell.kind == GRAPH_LITE_VALUE_STRING)
        cell.payload = strings_.acquire(text);
    set_acquired(kind, owner, owner_slots, id, cell);
}

void PropertyStore::set_acquired(unsigned kind, uint32_t owner, uint32_t owner_slots, uint32_t id,
                                 Cell cell) {
    const bool string = cell.kind == GRAPH_LITE_VALUE_STRING;
    Cell old;
    try {
        std::vector<Column>& columns = layout_.columns[kind];
        if (id >= columns.size()) {
            reserve_for(columns, static_cast<size_t>(id) + 1);
            columns.resize(static_cast<size_t>(id) + 1); // reserved: cannot throw
        }
        std::vector<uint64_t>& carriers = layout_.carriers[kind];
        if (owner / 64 >= carriers.size()) {
            reserve_for(carriers, owner / 64 + 1);
            carriers.resize(owner / 64 + 1, 0); // reserved: cannot throw
        }
        columns[id].set(owner, cell, owner_slots, &old);
    } catch (...) {
        if (string)
            strings_.release(cell.payload); // the reference handed over
        throw;
    }
    set_bit(layout_.carriers[kind], owner);
    if (old.kind == kNoKind)
        ++layout_.cells;
    else if (old.kind == GRAPH_LITE_VALUE_STRING)
        strings_.release(old.payload);
    ++churn_;
}

uint32_t PropertyStore::prepare_key(unsigned kind, const char* key, uint64_t count,
                                    uint32_t owner_slots) {
    const uint32_t id = layout_.keys.intern(key);
    std::vector<Column>& columns = layout_.columns[kind];
    if (id >= columns.size()) {
        reserve_for(columns, static_cast<size_t>(id) + 1);
        columns.resize(static_cast<size_t>(id) + 1); // reserved: cannot throw
    }
    std::vector<uint64_t>& carriers = layout_.carriers[kind];
    const size_t words = (static_cast<size_t>(owner_slots) + 63) / 64;
    if (carriers.size() < words) {
        reserve_for(carriers, words);
        carriers.resize(words, 0); // reserved: cannot throw
    }
    columns[id].prepare(count, owner_slots);
    return id;
}

void PropertyStore::set_prepared(unsigned kind, uint32_t key_id, uint32_t owner,
                                 Cell cell) noexcept {
    Cell old;
    layout_.columns[kind][key_id].set_prepared(owner, cell, &old);
    set_bit(layout_.carriers[kind], owner); // prepare_key sized the carriers
    if (old.kind == kNoKind)
        ++layout_.cells;
    else if (old.kind == GRAPH_LITE_VALUE_STRING)
        strings_.release(old.payload);
    ++churn_;
}

bool PropertyStore::erase(unsigned kind, uint32_t owner, const char* key) noexcept {
    const uint32_t id = layout_.keys.find(key);
    std::vector<Column>& columns = layout_.columns[kind];
    Cell old;
    if (id == kNoIndex || id >= columns.size() || !columns[id].erase(owner, &old))
        return false;
    if (old.kind == GRAPH_LITE_VALUE_STRING)
        strings_.release(old.payload);
    --layout_.cells;
    ++churn_;
    return true;
}

void PropertyStore::erase_owner(unsigned kind, uint32_t owner) noexcept {
    std::vector<uint64_t>& carriers = layout_.carriers[kind];
    if (!test_bit(carriers, owner))
        return; // never carried a cell: O(1)
    for (Column& column : layout_.columns[kind]) {
        Cell old;
        if (!column.erase(owner, &old))
            continue;
        if (old.kind == GRAPH_LITE_VALUE_STRING)
            strings_.release(old.payload);
        --layout_.cells;
        ++churn_;
    }
    carriers[owner / 64] &= ~(uint64_t{1} << (owner % 64));
}

bool PropertyStore::wants_rebuild() const noexcept {
    return churn_ >= kMinChurn && churn_ >= layout_.cells;
}

PropertyLayout PropertyStore::remapped(std::span<const uint32_t> node_remap, uint32_t node_slots,
                                       std::span<const uint32_t> edge_remap,
                                       uint32_t edge_slots) const {
    const uint32_t keys = layout_.keys.size();
    // Surviving cells per [kind][old key id], ascending by new owner.
    std::array<std::vector<std::vector<Column::Entry>>, 2> entries;
    for (unsigned kind = 0; kind < 2; ++kind) {
        const std::span<const uint32_t> remap = kind == 0 ? node_remap : edge_remap;
        const std::vector<Column>& columns = layout_.columns[kind];
        entries[kind].resize(columns.size());
        for (size_t key = 0; key < columns.size(); ++key) {
            std::vector<Column::Entry>& out = entries[kind][key];
            out.reserve(static_cast<size_t>(columns[key].count()));
            columns[key].for_each([&](uint32_t owner, Cell cell) {
                uint32_t to = owner;
                if (!remap.empty()) {
                    assert(owner < remap.size() && remap[owner] != kNoIndex &&
                           "a removed owner's cells were erased with it");
                    to = remap[owner];
                }
                out.push_back(Column::Entry{to, cell.kind, cell.payload});
            });
            // Cells come in order but for the pending ones and late owners.
            const auto by_owner = [](const Column::Entry& a, const Column::Entry& b) {
                return a.owner < b.owner;
            };
            if (!std::is_sorted(out.begin(), out.end(), by_owner))
                std::sort(out.begin(), out.end(), by_owner);
        }
    }

    PropertyLayout next;
    std::vector<uint32_t> old_ids;
    for (uint32_t key = 0; key < keys; ++key) {
        const bool used = (key < entries[0].size() && !entries[0][key].empty()) ||
                          (key < entries[1].size() && !entries[1][key].empty());
        if (!used)
            continue; // nobody carries it any more: the key is dropped
        (void)next.keys.intern(layout_.keys.key(key).c_str());
        old_ids.push_back(key);
    }
    for (unsigned kind = 0; kind < 2; ++kind) {
        const uint32_t slots = kind == 0 ? node_slots : edge_slots;
        next.carriers[kind].assign((static_cast<size_t>(slots) + 63) / 64, 0);
        next.columns[kind].reserve(old_ids.size());
        for (const uint32_t old : old_ids) {
            std::vector<Column::Entry> cells;
            if (old < entries[kind].size())
                cells = std::move(entries[kind][old]);
            for (const Column::Entry& e : cells)
                set_bit(next.carriers[kind], e.owner);
            next.cells += cells.size();
            next.columns[kind].push_back(Column::from_entries(std::move(cells), slots));
        }
    }
    return next;
}

void PropertyStore::adopt(PropertyLayout&& next) noexcept {
    assert(next.cells == layout_.cells && "a rebuild keeps every live cell");
    layout_ = std::move(next);
    churn_ = 0;
}

uint64_t PropertyStore::memory_bytes() const noexcept {
    uint64_t bytes = layout_.keys.memory_bytes() + strings_.memory_bytes();
    for (unsigned kind = 0; kind < 2; ++kind) {
        const std::vector<Column>& columns = layout_.columns[kind];
        bytes += static_cast<uint64_t>(columns.capacity()) * sizeof(Column) +
                 static_cast<uint64_t>(layout_.carriers[kind].capacity()) * sizeof(uint64_t);
        for (const Column& column : columns)
            bytes += column.memory_bytes();
    }
    return bytes;
}

} // namespace graph_lite::internal
