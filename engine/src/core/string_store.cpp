#include "engine/core/string_store.hpp"

#include "engine/core/error.hpp"
#include "engine/core/hash.hpp"

#include <algorithm>
#include <cstring>
#include <string>

namespace ulsp::core {
namespace {

constexpr std::size_t chunk_capacity = std::size_t{1} << 20;

} // namespace

std::uint64_t StringStore::Hash::operator()(std::string_view s) const noexcept {
    return hash64(s);
}

StringStore::StringStore()
    : blocks_(std::make_unique<std::unique_ptr<std::string_view[]>[]>(max_blocks)) {}

std::shared_ptr<StringStore> StringStore::adopt(std::string_view blob,
                                                std::span<const std::uint32_t> offsets,
                                                std::shared_ptr<const void> keep) {
    if (offsets.empty() || offsets.front() != 0 || offsets.back() != blob.size() ||
        offsets.size() - 1 > max_blocks * block_size) {
        throw InvariantError("core::StringStore::adopt",
                             std::to_string(offsets.size()) + " offsets over " +
                                 std::to_string(blob.size()) + " bytes",
                             "pass n + 1 ascending offsets from 0 to the blob's size");
    }
    auto store = std::make_shared<StringStore>();
    const std::size_t n = offsets.size() - 1;
    for (std::size_t i = 0; i < n; ++i) {
        if (offsets[i] > offsets[i + 1]) {
            throw InvariantError("core::StringStore::adopt",
                                 "offset " + std::to_string(i) + " descends",
                                 "pass ascending offsets");
        }
    }
    store->size_ = n;
    store->adopted_ = n;
    store->blob_ = blob.data();
    store->offsets_ = offsets.data();
    store->keep_ = std::move(keep);
    return store;
}

std::optional<StringStore::Id> StringStore::find_adopted(std::string_view s) const {
    const auto text = [this](Id id) { return str(id); };
    if (!adopted_ids_) {
        adopted_ids_.emplace(static_cast<Id>(adopted_), text);
    }
    return adopted_ids_->find(s, text);
}

std::optional<StringStore::Id> StringStore::find(std::string_view s) const {
    if (adopted_ != 0) {
        if (const auto id = find_adopted(s)) {
            return id;
        }
    }
    const auto it = ids_.find(s);
    return it == ids_.end() ? std::nullopt : std::optional<Id>(it->second);
}

std::string_view StringStore::copy_in(std::string_view s) {
    if (s.empty()) {
        return {};
    }
    if (s.size() > chunk_capacity / 4) { // a long string gets its own chunk
        auto& own = chunks_.emplace_back(std::make_unique_for_overwrite<char[]>(s.size()));
        std::memcpy(own.get(), s.data(), s.size());
        char_bytes_ += s.size();
        return {own.get(), s.size()};
    }
    if (open_ == nullptr || chunk_used_ + s.size() > chunk_capacity) {
        // Not zeroed: extraction builds one store per file, and a small file
        // must not touch every page of a chunk it fills a corner of.
        open_ = chunks_.emplace_back(std::make_unique_for_overwrite<char[]>(chunk_capacity)).get();
        chunk_used_ = 0;
        char_bytes_ += chunk_capacity;
    }
    char* at = open_ + chunk_used_;
    std::memcpy(at, s.data(), s.size());
    chunk_used_ += s.size();
    return {at, s.size()};
}

StringStore::Id StringStore::intern(std::string_view s) {
    if (adopted_ != 0) {
        if (const auto id = find_adopted(s)) {
            return *id;
        }
    }
    if (const auto it = ids_.find(s); it != ids_.end()) {
        return it->second;
    }
    if (size_ == max_blocks * block_size) {
        throw InvariantError("core::StringStore::intern",
                             "the store holds its maximum of " + std::to_string(size_) + " strings",
                             "compact the read model into a new store");
    }
    const std::string_view kept = copy_in(s);
    const auto id = static_cast<Id>(size_);
    auto& block = blocks_[size_ >> block_bits];
    if (!block) {
        block = std::make_unique<std::string_view[]>(block_size);
    }
    block[size_ & (block_size - 1)] = kept;
    ++size_;
    ids_.emplace(kept, id);
    return id;
}

std::size_t StringStore::memory_bytes() const noexcept {
    std::size_t blocks = 0;
    for (std::size_t b = 0; b < max_blocks; ++b) {
        blocks += blocks_[b] ? block_size * sizeof(std::string_view) : 0;
    }
    return char_bytes_ + blocks + max_blocks * sizeof(void*) +
           ids_.values().capacity() * sizeof(std::pair<std::string_view, Id>) +
           ids_.bucket_count() * 8 + (adopted_ids_ ? adopted_ids_->memory_bytes() : 0);
}

} // namespace ulsp::core
