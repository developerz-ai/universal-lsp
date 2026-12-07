// Interning tables. Tags become dense u32 codes so a segment stores 4 bytes per
// entity instead of 8 and a posting list can be keyed by code; property keys
// become key ids so a column is found by index, not by string compare; string
// values land once in a deduplicating pool and are referenced by offset.
//
// Every intern() is strong-guarantee: it either returns a code or throws with
// the table unchanged. A code interned for an operation that later fails stays
// behind unused — invisible to readers, dropped by the next compaction.
#ifndef GRAPH_LITE_INTERN_HPP
#define GRAPH_LITE_INTERN_HPP

#include "id_rank.hpp" // kNoIndex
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

    [[nodiscard]] uint32_t intern(uint64_t tag);

    [[nodiscard]] uint64_t tag(uint32_t code) const noexcept { return tags_[code]; }

    [[nodiscard]] uint32_t size() const noexcept { return static_cast<uint32_t>(tags_.size()); }

    [[nodiscard]] uint64_t memory_bytes() const noexcept {
        return static_cast<uint64_t>(tags_.capacity()) * sizeof(uint64_t) + index_.memory_bytes();
    }

private:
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

// NUL-terminated strings back to back. Offsets are stable until the pool is
// rebuilt by compaction.
class StringPool {
public:
    [[nodiscard]] uint64_t intern(const char* text);

    [[nodiscard]] const char* text(uint64_t offset) const noexcept {
        return bytes_.data() + offset;
    }

    [[nodiscard]] uint64_t memory_bytes() const noexcept {
        return static_cast<uint64_t>(bytes_.capacity()) + index_.memory_bytes();
    }

private:
    std::vector<char> bytes_;
    U64Map index_; // hash -> offset of the first string with that hash
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_INTERN_HPP
