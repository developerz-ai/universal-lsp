// Append-only interned strings shared by every version of a read model.
// One writer (the committer) interns; readers on any thread resolve ids that
// were published to them. A string's bytes and its id never move, so a new
// version appends without copying — and without racing — the old ones.
//
// Storage: borrowed mapped slices for adopted IDs, a fixed directory of
// 4096-id blocks for appends, character chunks that never move, and a writer-
// only intern map built on first use.
// Strings are never freed: a read model that sheds many strings is compacted
// into a new store.
#ifndef ULSP_ENGINE_CORE_STRING_STORE_HPP
#define ULSP_ENGINE_CORE_STRING_STORE_HPP

#include "engine/core/packed_scalar_column.hpp"

#include <ankerl/unordered_dense.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::core {

class StringStore {
public:
    using Id = std::uint32_t;

    static constexpr std::size_t block_bits = 12;
    static constexpr std::size_t block_size = std::size_t{1} << block_bits;
    static constexpr std::size_t max_blocks = std::size_t{1} << 13; // 33M strings

    StringStore() = default;
    ~StringStore() = default;
    StringStore(const StringStore&) = delete;
    StringStore& operator=(const StringStore&) = delete;
    StringStore(StringStore&&) = delete;
    StringStore& operator=(StringStore&&) = delete;

    /// Zero-copy over a cache's table: string i is a slice at offsets[i]
    /// with lengths[i] bytes. `keep` owns all three mapped fields.
    static std::shared_ptr<StringStore> adopt(std::string_view blob,
                                              std::span<const std::uint32_t> offsets,
                                              PackedScalarColumn lengths,
                                              std::shared_ptr<const void> keep);

    struct MappedStorage {
        std::string_view blob;
        std::span<const std::uint32_t> offsets;
        std::string_view lengths;
    };

    /// Immutable bytes of the adopted prefix, even after the writer appends.
    std::optional<MappedStorage> mapped_storage() const noexcept {
        if (mapped_lengths_.bytes().empty()) {
            return std::nullopt;
        }
        return MappedStorage{mapped_blob_, mapped_offsets_, mapped_lengths_.bytes()};
    }

    /// Writer only. Throws InvariantError past max_blocks * block_size strings.
    Id intern(std::string_view s);
    /// Writer only.
    std::optional<Id> find(std::string_view s);

    /// Any thread, for an id issued before the caller's version was published.
    std::string_view str(Id id) const noexcept {
        if (id < mapped_offsets_.size()) {
            const auto length = static_cast<std::size_t>(mapped_lengths_[id]);
            return length == 0
                       ? std::string_view{}
                       : std::string_view(mapped_blob_.data() + mapped_offsets_[id], length);
        }
        const auto appended = id - mapped_offsets_.size();
        return blocks_[appended >> block_bits][appended & (block_size - 1)];
    }

    /// Writer only (readers know their own bounds).
    std::size_t size() const noexcept { return size_; }

    /// Heap bytes held: characters, blocks and the intern map.
    std::size_t memory_bytes() const noexcept;

private:
    void build_map();
    std::string_view copy_in(std::string_view s);

    std::string_view mapped_blob_;
    std::span<const std::uint32_t> mapped_offsets_;
    PackedScalarColumn mapped_lengths_;
    // Allocated once, before any appended ID can be published.
    std::unique_ptr<std::unique_ptr<std::string_view[]>[]> blocks_;
    std::size_t size_ = 0;
    std::vector<std::unique_ptr<char[]>> chunks_;
    /// The chunk short strings are appended to (long ones get their own).
    char* open_ = nullptr;
    std::size_t chunk_used_ = 0;
    std::size_t char_bytes_ = 0;

    struct Hash {
        using is_avalanching = void;
        std::uint64_t operator()(std::string_view s) const noexcept;
    };

    ankerl::unordered_dense::map<std::string_view, Id, Hash> ids_;
    bool map_built_ = true;
    std::shared_ptr<const void> keep_;
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_STRING_STORE_HPP
