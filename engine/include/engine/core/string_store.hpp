// Append-only interned strings shared by every version of a read model.
// One writer (the committer) interns; readers on any thread resolve ids that
// were published to them. A string's bytes and its id never move, so a new
// version appends without copying — and without racing — the old ones.
//
// Storage: the table a cache adopted, where it is mapped, with a writer-only index of it that
// is built on first use (reads do without it); for what is interned after it a fixed directory
// of 4096-id blocks (allocated once), character chunks that are never reallocated, and a
// writer-only map.
// Strings are never freed: a read model that sheds many strings is compacted
// into a new store.
#ifndef ULSP_ENGINE_CORE_STRING_STORE_HPP
#define ULSP_ENGINE_CORE_STRING_STORE_HPP

#include "engine/core/string_index.hpp"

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

    StringStore();
    ~StringStore() = default;
    StringStore(const StringStore&) = delete;
    StringStore& operator=(const StringStore&) = delete;
    StringStore(StringStore&&) = delete;
    StringStore& operator=(StringStore&&) = delete;

    /// Zero-copy over a cache's table: string i is blob[offsets[i], offsets[i+1]).
    /// `keep` keeps the bytes alive. Throws InvariantError for bad offsets.
    static std::shared_ptr<StringStore> adopt(std::string_view blob,
                                              std::span<const std::uint32_t> offsets,
                                              std::shared_ptr<const void> keep);

    /// Writer only. Throws InvariantError past max_blocks * block_size strings.
    Id intern(std::string_view s);
    /// Writer only, const as it is: the first call indexes the adopted table.
    std::optional<Id> find(std::string_view s) const;

    /// Any thread, for an id issued before the caller's version was published.
    std::string_view str(Id id) const noexcept {
        if (id < adopted_) {
            return {blob_ + offsets_[id], offsets_[std::size_t{id} + 1] - offsets_[id]};
        }
        return blocks_[id >> block_bits][id & (block_size - 1)];
    }

    /// Writer only (readers know their own bounds).
    std::size_t size() const noexcept { return size_; }

    /// Heap bytes held: characters, blocks and the intern map.
    std::size_t memory_bytes() const noexcept;

private:
    /// In the adopted table, which there is. Its own function: a store that adopted nothing
    /// interns every name of a new index, and pays one comparison for this.
    std::optional<Id> find_adopted(std::string_view s) const;
    std::string_view copy_in(std::string_view s);

    std::unique_ptr<std::unique_ptr<std::string_view[]>[]> blocks_;
    /// Ids below this are the adopted table's: read where it is, with nothing kept of them.
    std::size_t adopted_ = 0;
    const char* blob_ = nullptr;
    const std::uint32_t* offsets_ = nullptr;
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

    mutable std::optional<StringIndex> adopted_ids_;
    /// Of what was interned here.
    ankerl::unordered_dense::map<std::string_view, Id, Hash> ids_;
    std::shared_ptr<const void> keep_;
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_STRING_STORE_HPP
