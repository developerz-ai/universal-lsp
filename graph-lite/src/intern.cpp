#include "intern.hpp"

#include "grow.hpp"

#include <cassert>
#include <cstring>
#include <memory>
#include <stdexcept>

namespace graph_lite::internal {

uint32_t TagTable::add(uint64_t tag) {
    if (tags_.size() >= kNoIndex)
        throw std::length_error("graph-lite: tag table exceeds u32 codes");
    reserve_for(tags_, tags_.size() + 1);
    const auto code = static_cast<uint32_t>(tags_.size());
    index_.insert(tag, code); // strong: the table is unchanged on a throw
    tags_.push_back(tag);     // reserved: cannot throw
    return code;
}

uint64_t hash_text(const char* text, size_t* length) noexcept {
    uint64_t hash = 0xcbf29ce484222325ULL;
    size_t n = 0;
    for (; text[n] != '\0'; ++n) {
        hash ^= static_cast<unsigned char>(text[n]);
        hash *= 0x100000001b3ULL;
    }
    *length = n;
    return hash;
}

uint32_t KeyTable::find(const char* key) const noexcept {
    size_t length = 0;
    const uint64_t* found = index_.find(hash_text(key, &length));
    if (found == nullptr)
        return kNoIndex;
    const auto id = static_cast<uint32_t>(U64Map::value(found));
    if (keys_[id] == key)
        return id;
    for (uint32_t other = 0; other < keys_.size(); ++other) // hash collision
        if (keys_[other] == key)
            return other;
    return kNoIndex;
}

uint32_t KeyTable::intern(const char* key) {
    const uint32_t found = find(key);
    if (found != kNoIndex)
        return found;
    if (keys_.size() >= kNoIndex)
        throw std::length_error("graph-lite: key table exceeds u32 ids");
    size_t length = 0;
    const uint64_t hash = hash_text(key, &length);
    const bool indexed = index_.find(hash) == nullptr;
    std::string copy(key, length);
    reserve_for(keys_, keys_.size() + 1);
    const auto id = static_cast<uint32_t>(keys_.size());
    if (indexed)
        index_.insert(hash, id);      // strong
    keys_.push_back(std::move(copy)); // reserved, and a string move cannot throw
    return id;
}

uint64_t KeyTable::memory_bytes() const noexcept {
    uint64_t bytes = static_cast<uint64_t>(keys_.capacity()) * sizeof(std::string);
    for (const std::string& key : keys_)
        bytes += key.capacity() > 15 ? static_cast<uint64_t>(key.capacity()) + 1 : 0;
    return bytes + index_.memory_bytes();
}

StringPool::StringPool(const StringPool& other)
    : free_(other.free_), bytes_(other.bytes_), index_(other.index_) {
    free_.reserve(other.free_.capacity()); // release() relies on the capacity
    entries_.reserve(other.entries_.size());
    for (const Entry& entry : other.entries_) {
        Entry copy{nullptr, entry.hash, entry.length, entry.refs};
        if (entry.text) {
            copy.text = std::make_unique<char[]>(entry.length + 1);
            std::memcpy(copy.text.get(), entry.text.get(), entry.length + 1);
        }
        entries_.push_back(std::move(copy));
    }
}

StringPool& StringPool::operator=(const StringPool& other) {
    if (this != &other) {
        StringPool copy(other);
        *this = std::move(copy);
    }
    return *this;
}

uint64_t StringPool::acquire(const char* text) {
    size_t length = 0;
    const uint64_t hash = hash_text(text, &length);
    const uint64_t* found = index_.find(hash);
    if (found != nullptr) {
        Entry& entry = entries_[U64Map::value(found)];
        if (std::strcmp(entry.text.get(), text) == 0) {
            ++entry.refs;
            return U64Map::value(found);
        }
    }
    auto copy = std::make_unique<char[]>(length + 1);
    std::memcpy(copy.get(), text, length + 1);
    const uint64_t handle = free_.empty() ? entries_.size() : free_.back();
    if (free_.empty()) {
        reserve_for(entries_, entries_.size() + 1);
        reserve_for(free_, entries_.size() + 1); // release() pushes without allocating
    }
    if (found == nullptr)
        index_.insert(hash, handle); // strong; the last fallible step
    if (free_.empty())
        entries_.emplace_back(); // reserved: cannot throw
    else
        free_.pop_back();
    entries_[handle] = Entry{std::move(copy), hash, length, 1};
    bytes_ += length + 1;
    return handle;
}

void StringPool::release(uint64_t handle) noexcept {
    Entry& entry = entries_[handle];
    assert(entry.refs > 0 && "release of an unreferenced string");
    if (--entry.refs != 0)
        return;
    const uint64_t* indexed = index_.find(entry.hash);
    if (indexed != nullptr && U64Map::value(indexed) == handle)
        index_.erase(entry.hash);
    bytes_ -= entry.length + 1;
    entry = Entry{};
    free_.push_back(handle); // capacity covers every entry: cannot throw
}

uint64_t StringPool::memory_bytes() const noexcept {
    return static_cast<uint64_t>(entries_.capacity()) * sizeof(Entry) +
           static_cast<uint64_t>(free_.capacity()) * sizeof(uint64_t) + bytes_ +
           index_.memory_bytes();
}

} // namespace graph_lite::internal
