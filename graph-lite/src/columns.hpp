// Columnar properties. One column per (owner kind, key id), holding values by
// owner dense index, so a property read never touches adjacency arrays and an
// adjacency walk never touches property bytes (docs/graph-lite/data-model.md).
//
// A column picks its layout from its density:
//   - sparse: a sorted run, binary searched, plus a pending buffer of cells
//     written since the run was built, found through a hash index. A write is
//     O(1) whatever order owners arrive in — nothing shifts — and an erase
//     marks a run entry or swap-removes a pending one. The property rebuild
//     merges pending into the run.
//   - dense: kind[] + value[] indexed by owner — once at least 1/8 of the owner
//     slots carry the key. The kind byte doubles as the presence map (0 = absent):
//     a key may hold different value kinds on different owners, so the kind has
//     to be stored per owner anyway.
// A column turns dense as it fills; a rebuild re-decides from scratch.
//
// Values are 8-byte payloads: int64 and double bits, 0/1 for bool, and a
// StringPool handle for strings.
//
// Reclamation. Nothing here waits for a topology change:
//   - a string is reference counted and freed the moment its last cell is
//     overwritten, erased, or dies with its owner (StringPool);
//   - removing an owner erases its cells at once (erase_owner);
//   - every write and erase counts as churn, and once churn reaches the live
//     cell count the owner graph rebuilds the layout (wants_rebuild): keys
//     nobody carries are dropped, pending buffers merge, layouts re-decide.
//     Rebuild cost is O(live cells), paid once per that many operations.
#ifndef GRAPH_LITE_COLUMNS_HPP
#define GRAPH_LITE_COLUMNS_HPP

#include "intern.hpp"
#include "u64_map.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace graph_lite::internal {

// No cell: an erased run entry, or "nothing was replaced".
inline constexpr uint8_t kNoKind = 0xFF;

// kind is a graph_lite_value_kind (0..3), or kNoKind.
struct Cell {
    uint8_t kind = kNoKind;
    uint64_t payload = 0;
};

class Column {
public:
    struct Entry {
        uint32_t owner = 0;
        uint8_t kind = 0; // kNoKind marks an erased run entry
        uint64_t payload = 0;
    };

    static_assert(sizeof(Entry) == 16, "a sparse entry is two words");

    // Entries ascending by owner; picks the layout from their density.
    [[nodiscard]] static Column from_entries(std::vector<Entry>&& entries, uint32_t owner_slots);

    [[nodiscard]] bool find(uint32_t owner, Cell* out) const noexcept;

    // Write a cell; *old receives the cell it replaced (kind kNoKind if none).
    // Strong guarantee. owner_slots is the owner kind's dense slot count.
    void set(uint32_t owner, Cell cell, uint32_t owner_slots, Cell* old);

    // *old receives the erased cell. False when the owner had none.
    bool erase(uint32_t owner, Cell* old) noexcept;

    // Room for `count` more set_prepared() calls by owners below owner_slots.
    // May switch to the dense layout now, which readers cannot tell apart.
    // Strong guarantee.
    void prepare(uint64_t count, uint32_t owner_slots);
    // set() without allocating or changing layout; prepare() made room.
    void set_prepared(uint32_t owner, Cell cell, Cell* old) noexcept;

    [[nodiscard]] uint64_t count() const noexcept { return count_; }

    [[nodiscard]] bool dense() const noexcept { return dense_; }

    // Sorted-run entries (erased ones included) and pending cells, for tests.
    [[nodiscard]] uint64_t run_size() const noexcept { return run_.size(); }

    [[nodiscard]] uint64_t pending() const noexcept { return pending_.size(); }

    // fn(owner, cell) for every cell, in no particular order.
    template <typename Fn>
    void for_each(Fn&& fn) const {
        if (!dense_) {
            for (const Entry& e : run_)
                if (e.kind != kNoKind)
                    fn(e.owner, Cell{e.kind, e.payload});
            for (const Entry& e : pending_)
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
    void set_dense(uint32_t owner, Cell cell, Cell* old);

    bool dense_ = false;
    uint64_t count_ = 0;
    std::vector<Entry> run_;     // sparse: sorted by owner, built by a rebuild
    std::vector<Entry> pending_; // sparse: written since, unordered
    U64Map pending_index_;       // sparse: owner -> pending_ position
    std::vector<uint8_t> kinds_; // dense: kind + 1, 0 = absent
    std::vector<uint64_t> values_;
};

// Everything a rebuild replaces; strings stay put (handles are stable).
struct PropertyLayout {
    KeyTable keys;
    std::array<std::vector<Column>, 2> columns;    // [kind][key id]
    std::array<std::vector<uint64_t>, 2> carriers; // [kind] bit per owner with cells
    uint64_t cells = 0;
};

class PropertyStore {
public:
    // kind: 0 = node owners, 1 = edge owners (graph_lite_kind).
    [[nodiscard]] bool find(unsigned kind, uint32_t owner, const char* key,
                            Cell* out) const noexcept;

    // text is the string value when cell.kind is STRING, else null. Strong for
    // what readers see; a key interned for a failed set stays behind unused
    // until the next rebuild.
    void set(unsigned kind, uint32_t owner, uint32_t owner_slots, const char* key, Cell cell,
             const char* text);

    // set() split for a loader that resolves each distinct key and string once:
    // intern_key names a key, and set_acquired writes under that id. For a
    // string, cell.payload is a handle the caller holds a reference to; the
    // cell takes it over, and a throw releases it.
    [[nodiscard]] uint32_t intern_key(const char* key) { return layout_.keys.intern(key); }

    void set_acquired(unsigned kind, uint32_t owner, uint32_t owner_slots, uint32_t key_id,
                      Cell cell);

    bool erase(unsigned kind, uint32_t owner, const char* key) noexcept;

    // The two-phase split of set(), for batches (batch_apply.cpp): prepare_key
    // interns a key and makes room for `count` writes to it by owners below
    // owner_slots; acquire_text takes one reference to a string value; then
    // set_prepared cannot fail, and the cell takes over a string's reference.
    // A batch that fails before committing releases what it acquired; a key
    // it interned stays behind unused until the next rebuild.
    [[nodiscard]] uint32_t prepare_key(unsigned kind, const char* key, uint64_t count,
                                       uint32_t owner_slots);

    [[nodiscard]] uint64_t acquire_text(const char* text) { return strings_.acquire(text); }

    void release_text(uint64_t handle) noexcept { strings_.release(handle); }

    void retain_text(uint64_t handle) noexcept { strings_.retain(handle); }

    // References to string values held in all, for tests: as many as cells hold one.
    [[nodiscard]] uint64_t text_references() const noexcept { return strings_.references(); }

    void set_prepared(unsigned kind, uint32_t key_id, uint32_t owner, Cell cell) noexcept;

    // False when no owner of this kind ever carried a cell since the last
    // rebuild — removal then skips the per-owner work entirely.
    [[nodiscard]] bool any(unsigned kind) const noexcept { return !layout_.columns[kind].empty(); }

    // Drop every cell of an owner that is being removed. Cannot fail.
    void erase_owner(unsigned kind, uint32_t owner) noexcept;

    [[nodiscard]] const char* text(uint64_t handle) const noexcept { return strings_.text(handle); }

    // fn(owner dense, key, cell), in no particular order.
    template <typename Fn>
    void for_each(unsigned kind, Fn&& fn) const {
        const std::vector<Column>& columns = layout_.columns[kind];
        for (uint32_t key = 0; key < columns.size(); ++key)
            columns[key].for_each(
                [&](uint32_t owner, Cell cell) { fn(owner, layout_.keys.key(key), cell); });
    }

    // Churn since the last rebuild has reached the live cell count.
    [[nodiscard]] bool wants_rebuild() const noexcept;

    // The layout over compacted owner slots: remap[old dense] is the new dense
    // index. An empty remap is the identity. Keys no cell carries are dropped.
    // Read-only and fallible; adopt() commits without allocating.
    [[nodiscard]] PropertyLayout remapped(std::span<const uint32_t> node_remap, uint32_t node_slots,
                                          std::span<const uint32_t> edge_remap,
                                          uint32_t edge_slots) const;
    void adopt(PropertyLayout&& next) noexcept;

    [[nodiscard]] uint32_t key_count() const noexcept { return layout_.keys.size(); }

    [[nodiscard]] uint64_t cell_count() const noexcept { return layout_.cells; }

    [[nodiscard]] const Column* column(unsigned kind, const char* key) const noexcept;

    [[nodiscard]] uint64_t memory_bytes() const noexcept;

private:
    PropertyLayout layout_;
    StringPool strings_;
    uint64_t churn_ = 0; // writes and erases since the last rebuild
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_COLUMNS_HPP
