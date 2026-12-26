// The strings a load's property records name (persistence_decode.cpp): keys and
// string values, resolved in time bounded by the file's size whatever it holds.
//
// A record names a string by its offset. The writer gives every record a copy
// of its key at an offset of its own; another writer may let a million records
// share one. A short text is simply read again each time it is named, which
// costs less than remembering where it was. A long one is read once an offset:
// a megabyte a million records name must not be read a million times.
#ifndef GRAPH_LITE_PERSISTENCE_TEXTS_HPP
#define GRAPH_LITE_PERSISTENCE_TEXTS_HPP

#include "columns.hpp"
#include "id_rank.hpp" // kNoIndex
#include "u64_map.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <stdexcept>
#include <vector>

namespace graph_lite::internal {

// True for a text of kReadAgain bytes or more.
inline constexpr size_t kReadAgain = 64;

inline bool long_text(const char* text) noexcept {
    return std::memchr(text, 0, kReadAgain) == nullptr; // stops at the first NUL
}

// Handles for string values. acquire() returns one more reference to the handle
// of the text at `offset`. A throw may leave one too many behind: the pool it
// counts in belongs to the graph being loaded, and goes with it.
class ValueTexts {
public:
    uint64_t acquire(PropertyStore& properties, uint64_t offset, const char* text) {
        const bool remember = long_text(text);
        if (remember) {
            if (const uint64_t* found = handles_.find(offset)) {
                properties.retain_text(U64Map::value(found));
                return U64Map::value(found);
            }
        }
        const uint64_t handle = properties.acquire_text(text);
        if (remember)
            handles_.insert(offset, handle);
        return handle;
    }

private:
    U64Map handles_; // offset -> handle, for long texts
};

// The keys of the records, in two passes: add() names each record's key in
// record order, rank() then numbers the distinct ones in key order. Comparing
// ranks makes the ordering check O(1) a record, however long the keys or what
// they have in common.
class RecordKeys {
public:
    struct Key {
        const char* text;
        uint32_t rank = 0;
        uint32_t id = kNoIndex; // interned on first use
    };

    explicit RecordKeys(size_t records) { of_.reserve(records); }

    void add(uint64_t offset, const char* text) {
        const bool remember = long_text(text);
        const uint64_t* const found = remember ? by_offset_.find(offset) : nullptr;
        const uint32_t key =
            found != nullptr ? static_cast<uint32_t>(U64Map::value(found)) : number(text);
        if (remember && found == nullptr)
            by_offset_.insert(offset, key);
        of_.push_back(key);
    }

    // A record whose key offset the record pass will refuse; its key is not asked for.
    void add_refused() { of_.push_back(kNoIndex); }

    void rank() noexcept {
        uint32_t next = 0;
        for (const auto& [text, key] : numbers_)
            keys_[key].rank = next++;
    }

    [[nodiscard]] Key& of(size_t record) noexcept { return keys_[of_[record]]; }

private:
    struct Before {
        bool operator()(const char* a, const char* b) const noexcept {
            return std::strcmp(a, b) < 0;
        }
    };

    uint32_t number(const char* text) {
        const auto at = numbers_.lower_bound(text);
        if (at != numbers_.end() && std::strcmp(at->first, text) == 0)
            return at->second;
        if (keys_.size() >= kNoIndex)
            throw std::length_error("graph-lite: a file's keys exceed u32 ids");
        const auto key = static_cast<uint32_t>(keys_.size());
        keys_.push_back(Key{text});
        numbers_.emplace_hint(at, text, key);
        return key;
    }

    std::vector<uint32_t> of_; // record -> key
    std::vector<Key> keys_;
    std::map<const char*, uint32_t, Before> numbers_; // text -> key, in key order
    U64Map by_offset_;                                // offset -> key, for long texts
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_PERSISTENCE_TEXTS_HPP
