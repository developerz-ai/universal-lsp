#include "analysis/support/strings.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

namespace ulsp::analysis {

namespace {

using Length = std::uint32_t;

// Chunks double from the first to this, so a small pool (one inference's
// names) stays small and a workspace's wastes at most one chunk's tail.
constexpr std::size_t kFirstChunk = 256;
constexpr std::size_t kLargestChunk = std::size_t{1} << 16U;
// What the id set's table holds per bucket (ankerl's standard bucket).
constexpr std::size_t kBucket = 8;

} // namespace

std::string_view StringPool::view(Sid id) const noexcept {
    Length length = 0;
    std::memcpy(&length, at_[id], sizeof(Length));
    return {at_[id] + sizeof(Length), length};
}

char* StringPool::allocate(std::size_t bytes) {
    if (bytes > kLargestChunk / 4) {
        chunk_bytes_ += bytes;
        return chunks_.emplace_back(std::make_unique_for_overwrite<char[]>(bytes)).get();
    }
    if (bytes > room_) {
        // What is left of the open chunk is abandoned.
        room_ = std::max(bytes, std::clamp(chunk_bytes_, kFirstChunk, kLargestChunk));
        open_ = chunks_.emplace_back(std::make_unique_for_overwrite<char[]>(room_)).get();
        chunk_bytes_ += room_;
    }
    char* const at = open_;
    open_ += bytes;
    room_ -= bytes;
    return at;
}

Sid StringPool::intern(std::string_view s) {
    if (const auto it = ids_.find(s); it != ids_.end()) {
        return *it;
    }
    if (s.size() > std::numeric_limits<Length>::max() ||
        at_.size() == std::numeric_limits<Sid>::max()) {
        throw core::InvariantError("analysis::StringPool::intern",
                                   "a string of " + std::to_string(s.size()) +
                                       " bytes, in a pool of " + std::to_string(at_.size()),
                                   "a pool holds 2^32 - 1 strings of under 4 GiB each");
    }
    const auto id = static_cast<Sid>(at_.size());
    const auto length = static_cast<Length>(s.size());
    char* const at = allocate(sizeof(Length) + s.size());
    std::memcpy(at, &length, sizeof(Length));
    if (!s.empty()) {
        std::memcpy(at + sizeof(Length), s.data(), s.size());
    }
    at_.push_back(at);
    ids_.insert(id);
    return id;
}

std::optional<Sid> StringPool::find(std::string_view s) {
    if (const auto it = ids_.find(s); it != ids_.end()) {
        return *it;
    }
    return known_ && known_(s) ? std::optional(intern(s)) : std::nullopt;
}

std::size_t StringPool::memory_bytes() const noexcept {
    return chunk_bytes_ + chunks_.capacity() * sizeof(chunks_[0]) +
           at_.capacity() * sizeof(at_[0]) + ids_.values().capacity() * sizeof(Sid) +
           ids_.bucket_count() * kBucket;
}

std::string_view StringPool::str(Sid id) const {
    if (id >= at_.size()) {
        throw core::InvariantError("analysis::StringPool::str",
                                   "string id " + std::to_string(id) +
                                       " was never issued (pool has " + std::to_string(at_.size()) +
                                       ")",
                                   "ids come from this pool's intern(); do not mix pools");
    }
    return view(id);
}

} // namespace ulsp::analysis
