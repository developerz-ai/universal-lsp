#include "engine/core/string_store.hpp"

#include "engine/core/error.hpp"
#include "engine/core/hash.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <string>

namespace ulsp::core {
namespace {

constexpr std::size_t chunk_capacity = std::size_t{1} << 20;

} // namespace

std::uint64_t StringStore::Hash::operator()(std::string_view s) const noexcept {
    return hash64(s);
}

std::shared_ptr<StringStore> StringStore::adopt(std::string_view blob,
                                                std::span<const std::uint32_t> offsets,
                                                PackedScalarColumn lengths,
                                                std::shared_ptr<const void> keep) {
    if (!keep || offsets.size() != lengths.size() ||
        lengths.scalar_bytes() != sizeof(std::uint32_t) ||
        offsets.size() > max_blocks * block_size ||
        blob.size() > std::numeric_limits<std::uint32_t>::max() ||
        (offsets.empty() && !blob.empty())) {
        throw InvariantError("core::StringStore::adopt",
                             std::to_string(offsets.size()) + " offsets and " +
                                 std::to_string(lengths.size()) + " lengths over " +
                                 std::to_string(blob.size()) + " bytes",
                             "pass one 32-bit offset and length per ID and keep their mapping");
    }
    for (std::size_t i = 0; i < offsets.size(); ++i) {
        if (offsets[i] > blob.size() || lengths[i] > blob.size() - offsets[i]) {
            throw InvariantError("core::StringStore::adopt",
                                 "string " + std::to_string(i) + " ends outside the blob",
                                 "store each string as a bounded blob slice");
        }
    }
    auto store = std::make_shared<StringStore>();
    store->mapped_blob_ = blob;
    store->mapped_offsets_ = offsets;
    store->mapped_lengths_ = lengths;
    store->size_ = offsets.size();
    store->map_built_ = false;
    store->keep_ = std::move(keep);
    return store;
}

void StringStore::build_map() {
    ids_.reserve(size_);
    for (std::size_t i = 0; i < size_; ++i) {
        ids_.emplace(str(static_cast<Id>(i)), static_cast<Id>(i));
    }
    map_built_ = true;
}

std::string_view StringStore::copy_in(std::string_view s) {
    if (s.empty()) {
        return {};
    }
    if (s.size() > chunk_capacity / 4) { // a long string gets its own chunk
        auto& own = chunks_.emplace_back(std::make_unique<char[]>(s.size()));
        std::memcpy(own.get(), s.data(), s.size());
        char_bytes_ += s.size();
        return {own.get(), s.size()};
    }
    if (open_ == nullptr || chunk_used_ + s.size() > chunk_capacity) {
        open_ = chunks_.emplace_back(std::make_unique<char[]>(chunk_capacity)).get();
        chunk_used_ = 0;
        char_bytes_ += chunk_capacity;
    }
    char* at = open_ + chunk_used_;
    std::memcpy(at, s.data(), s.size());
    chunk_used_ += s.size();
    return {at, s.size()};
}

StringStore::Id StringStore::intern(std::string_view s) {
    if (!map_built_) {
        build_map();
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
    if (!blocks_) {
        blocks_ = std::make_unique<std::unique_ptr<std::string_view[]>[]>(max_blocks);
    }
    const auto appended = size_ - mapped_offsets_.size();
    auto& block = blocks_[appended >> block_bits];
    if (!block) {
        block = std::make_unique<std::string_view[]>(block_size);
    }
    ids_.emplace(kept, id);
    block[appended & (block_size - 1)] = kept;
    ++size_;
    return id;
}

std::optional<StringStore::Id> StringStore::find(std::string_view s) {
    if (!map_built_) {
        build_map();
    }
    const auto it = ids_.find(s);
    return it == ids_.end() ? std::nullopt : std::optional<Id>(it->second);
}

std::size_t StringStore::memory_bytes() const noexcept {
    std::size_t blocks = 0;
    if (blocks_) {
        for (std::size_t b = 0; b < max_blocks; ++b) {
            blocks += blocks_[b] ? block_size * sizeof(std::string_view) : 0;
        }
        blocks += max_blocks * sizeof(void*);
    }
    return char_bytes_ + blocks +
           ids_.values().capacity() * sizeof(std::pair<std::string_view, Id>) +
           ids_.bucket_count() * 8;
}

} // namespace ulsp::core
