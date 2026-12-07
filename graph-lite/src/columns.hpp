// Columnar properties. One column per (owner kind, key id), holding values by
// owner dense index, so a property read never touches adjacency arrays and an
// adjacency walk never touches property bytes (docs/graph-lite/data-model.md).
//
// A column picks its layout from its density:
//   - sparse: entries sorted by owner, binary searched — for keys few owners use;
//   - dense: kind[] + value[] indexed by owner — once at least 1/8 of the owner
//     slots carry the key. The kind byte doubles as the presence map (0 = absent):
//     a key may hold different value kinds on different owners, so the kind has
//     to be stored per owner anyway.
// A column turns dense as it fills; compaction re-decides from scratch.
//
// Values are 8-byte payloads: int64 and double bits, 0/1 for bool, and a
// StringPool offset for strings.
#ifndef GRAPH_LITE_COLUMNS_HPP
#define GRAPH_LITE_COLUMNS_HPP

#include "intern.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace graph_lite::internal {

// kind is a graph_lite_value_kind (0..3).
struct Cell {
    uint8_t kind = 0;
    uint64_t payload = 0;
};

class Column {
public:
    struct Entry {
        uint32_t owner = 0;
        uint8_t kind = 0;
        uint64_t payload = 0;
    };

    static_assert(sizeof(Entry) == 16, "a sparse entry is two words");

    // Entries by owner, any order; picks the layout from their density.
    [[nodiscard]] static Column from_entries(std::vector<Entry>&& entries, uint32_t owner_slots);

    [[nodiscard]] bool find(uint32_t owner, Cell* out) const noexcept;

    // Strong guarantee. owner_slots is the owner kind's dense slot count.
    void set(uint32_t owner, Cell cell, uint32_t owner_slots);

    bool erase(uint32_t owner) noexcept;

    // Room for `count` more set_prepared() calls over owner_slots slots: may
    // switch to the dense layout early, which readers cannot tell apart.
    void prepare(uint32_t count, uint32_t owner_slots);
    // set() without allocation or layout change; prepare() ran first.
    void set_prepared(uint32_t owner, Cell cell) noexcept;

    [[nodiscard]] bool dense() const noexcept { return dense_; }

    template <typename Fn>
    void for_each(Fn&& fn) const {
        if (!dense_) {
            for (const Entry& e : sparse_)
                fn(e.owner, Cell{e.kind, e.payload});
            return;
        }
        for (size_t owner = 0; owner < kinds_.size(); ++owner)
            if (kinds_[owner] != 0)
                fn(static_cast<uint32_t>(owner),
                   Cell{static_cast<uint8_t>(kinds_[owner] - 1), values_[owner]});
    }

    [[nodiscard]] uint64_t memory_bytes() const noexcept;

private:
    void make_dense(uint32_t owner_slots);

    bool dense_ = false;
    uint64_t count_ = 0;
    std::vector<Entry> sparse_;  // sorted by owner
    std::vector<uint8_t> kinds_; // dense: kind + 1, 0 = absent
    std::vector<uint64_t> values_;
};

class PropertyStore {
public:
    // kind: 0 = node owners, 1 = edge owners (graph_lite_kind).
    [[nodiscard]] bool find(unsigned kind, uint32_t owner, const char* key,
                            Cell* out) const noexcept;

    // text is the string value when cell.kind is STRING, else null. Strong for
    // what readers see; a key or string interned for a failed set stays behind
    // unused until compaction.
    void set(unsigned kind, uint32_t owner, uint32_t owner_slots, const char* key, Cell cell,
             const char* text);

    bool erase(unsigned kind, uint32_t owner, const char* key) noexcept;

    // The batch split of set(): prepare_key interns a key and makes room for
    // `count` writes to it over owner_slots slots, prepare_text interns a
    // string value, and set_prepared then cannot fail. Unused interned keys
    // and strings are invisible to readers.
    [[nodiscard]] uint32_t prepare_key(unsigned kind, const char* key, uint32_t count,
                                       uint32_t owner_slots);

    [[nodiscard]] uint64_t prepare_text(const char* text) { return strings_.intern(text); }

    void set_prepared(unsigned kind, uint32_t key_id, uint32_t owner, Cell cell) noexcept {
        columns_[kind][key_id].set_prepared(owner, cell);
    }

    [[nodiscard]] const char* text(uint64_t offset) const noexcept { return strings_.text(offset); }

    // fn(owner dense, key, cell), dead owners included — the caller filters.
    template <typename Fn>
    void for_each(unsigned kind, Fn&& fn) const {
        const std::vector<Column>& columns = columns_[kind];
        for (uint32_t key = 0; key < columns.size(); ++key)
            columns[key].for_each(
                [&](uint32_t owner, Cell cell) { fn(owner, keys_.key(key), cell); });
    }

    // The same properties over compacted owner slots: remap[old dense] is the
    // new dense index, or kNoIndex for an owner that did not survive. Strings
    // move to a fresh pool, so values orphaned by overwrites are dropped.
    [[nodiscard]] PropertyStore remapped(std::span<const uint32_t> node_remap, uint32_t node_slots,
                                         std::span<const uint32_t> edge_remap,
                                         uint32_t edge_slots) const;

    [[nodiscard]] uint64_t memory_bytes() const noexcept;

private:
    KeyTable keys_;
    StringPool strings_;
    std::array<std::vector<Column>, 2> columns_; // [kind][key id]
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_COLUMNS_HPP
