// Interning tables. Tags become dense u32 codes so a segment stores 4 bytes per
// entity instead of 8 and a posting list can be keyed by code; property keys
// become key ids so a column is found by index, not by string compare; string
// values land once in a deduplicating, reference-counted pool and are
// referenced by handle.
//
// Every intern() is strong-guarantee: it either returns a code or throws with
// the table unchanged. A code interned for an operation that later fails stays
// behind unused — invisible to readers, dropped by the next compaction.
#ifndef GRAPH_LITE_INTERN_HPP
#define GRAPH_LITE_INTERN_HPP

#include "id_rank.hpp" // kNoIndex
#include "shared_text.hpp"
#include "u64_map.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace graph_lite::internal {

class TagTable {
public:
    [[nodiscard]] uint32_t find(uint64_t tag) const noexcept {
        const uint64_t* found = index_.find(tag);
        return found ? static_cast<uint32_t>(U64Map::value(found)) : kNoIndex;
    }

    // The hit path is inline: every add interns its tag.
    [[nodiscard]] uint32_t intern(uint64_t tag) {
        const uint32_t found = find(tag);
        return found != kNoIndex ? found : add(tag);
    }

    [[nodiscard]] uint64_t tag(uint32_t code) const noexcept { return tags_[code]; }

    [[nodiscard]] uint32_t size() const noexcept { return static_cast<uint32_t>(tags_.size()); }

    [[nodiscard]] uint64_t memory_bytes() const noexcept {
        return static_cast<uint64_t>(tags_.capacity()) * sizeof(uint64_t) + index_.memory_bytes();
    }

private:
    [[nodiscard]] uint32_t add(uint64_t tag);

    std::vector<uint64_t> tags_; // code -> tag
    U64Map index_;               // tag -> code
};

// FNV-1a over a NUL-terminated string; *length receives strlen. Reads only —
// property lookups must not allocate (tests/graph-lite/model_properties_test.cpp).
uint64_t hash_text(const char* text, size_t* length) noexcept;

class KeyTable {
public:
    [[nodiscard]] uint32_t find(const char* key) const noexcept;
    [[nodiscard]] uint32_t intern(const char* key);

    [[nodiscard]] const std::string& key(uint32_t id) const noexcept { return keys_[id]; }

    [[nodiscard]] uint32_t size() const noexcept { return static_cast<uint32_t>(keys_.size()); }

    [[nodiscard]] uint64_t memory_bytes() const noexcept;

private:
    std::vector<std::string> keys_; // id -> key
    // hash -> id of the FIRST key with that hash. A colliding key is not
    // indexed; find() falls back to a scan, so a collision costs time, never
    // correctness.
    U64Map index_;
};

// String values, deduplicated and reference counted. Each distinct live
// string is one allocation; a handle names it until its last reference is
// released, when the pool lets go of the bytes and the handle is reused. So an
// overwritten or erased value — or one whose owner was removed — costs nothing
// afterwards, with no rebuild needed to get the bytes back.
class StringPool {
public:
    StringPool() = default;
    // For a snapshot (coordination.cpp): handles and references of its own, the
    // bytes shared (shared_text.hpp). A value the writer releases afterwards
    // stays where a reader finds it until the snapshot goes too.
    StringPool(const StringPool& other);
    StringPool& operator=(const StringPool& other);
    StringPool(StringPool&&) noexcept = default;
    StringPool& operator=(StringPool&&) noexcept = default;
    ~StringPool() = default;

    // A handle to text with one more reference. Strong guarantee.
    [[nodiscard]] uint64_t acquire(const char* text);

    // One more reference to a live handle, without rereading its text.
    void retain(uint64_t handle) noexcept { ++entries_[handle].refs; }

    // Drop one reference; the last one frees the string. Cannot fail.
    void release(uint64_t handle) noexcept;

    [[nodiscard]] const char* text(uint64_t handle) const noexcept {
        return entries_[handle].text.get();
    }

    // References held in all, for tests: one for each cell with a string.
    [[nodiscard]] uint64_t references() const noexcept {
        uint64_t held = 0;
        for (const Entry& entry : entries_)
            held += entry.refs;
        return held;
    }

    [[nodiscard]] uint64_t memory_bytes() const noexcept;

private:
    struct Entry {
        SharedText text; // null while the handle is free
        uint64_t hash = 0;
        uint64_t length = 0;
        uint64_t refs = 0;
    };

    std::vector<Entry> entries_; // handle -> string
    std::vector<uint64_t> free_; // released handles; capacity >= entries_.size()
    uint64_t bytes_ = 0;         // live text bytes, terminators included
    U64Map index_;               // hash -> handle of the first live string with it
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_INTERN_HPP
