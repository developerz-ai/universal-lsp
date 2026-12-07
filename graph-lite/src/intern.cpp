#include "intern.hpp"

#include "grow.hpp"

#include <cstring>
#include <stdexcept>

namespace graph_lite::internal {

uint32_t TagTable::intern(uint64_t tag) {
    const uint32_t found = find(tag);
    if (found != kNoIndex)
        return found;
    if (tags_.size() >= kNoIndex)
        throw std::length_error("graph-lite: tag table exceeds u32 codes");
    reserve_for(tags_, tags_.size() + 1);
    index_.reserve_one();
    const auto code = static_cast<uint32_t>(tags_.size());
    tags_.push_back(tag); // reserved: cannot throw
    index_.insert_reserved(tag, code);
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
    if (indexed)
        index_.reserve_one();
    const auto id = static_cast<uint32_t>(keys_.size());
    keys_.push_back(std::move(copy)); // reserved, and a string move cannot throw
    if (indexed)
        index_.insert_reserved(hash, id);
    return id;
}

uint64_t KeyTable::memory_bytes() const noexcept {
    uint64_t bytes = static_cast<uint64_t>(keys_.capacity()) * sizeof(std::string);
    for (const std::string& key : keys_)
        bytes += key.capacity() > 15 ? static_cast<uint64_t>(key.capacity()) + 1 : 0;
    return bytes + index_.memory_bytes();
}

uint64_t StringPool::intern(const char* text) {
    size_t length = 0;
    const uint64_t hash = hash_text(text, &length);
    const uint64_t* found = index_.find(hash);
    if (found != nullptr) {
        const uint64_t offset = U64Map::value(found);
        if (std::strcmp(bytes_.data() + offset, text) == 0)
            return offset;
    }
    const uint64_t offset = bytes_.size();
    reserve_for(bytes_, bytes_.size() + length + 1);
    if (found == nullptr)
        index_.reserve_one();
    bytes_.insert(bytes_.end(), text, text + length + 1); // reserved: cannot throw
    if (found == nullptr)
        index_.insert_reserved(hash, offset);
    return offset;
}

} // namespace graph_lite::internal
