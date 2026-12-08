// xxh3-64, from the vendored single-header xxHash (graph-lite/third_party).
// Inlined here and only here, so xxhash exports nothing and no other
// translation unit sees its macros.
#include "persistence.hpp"

#define XXH_INLINE_ALL
#define XXH_STATIC_LINKING_ONLY
#include <xxhash.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace graph_lite::internal {
namespace {

// RAII over a stack-resident streaming state: nothing to free, and nothing to
// allocate, so hashing stays noexcept. Reset is mandatory before the first update.
// Reached through `state_`, never `&storage_`: on the direct address clang-tidy
// >= 21's clang-analyzer-security.ArrayBound cannot relate the buffer to totalLen
// after update and reports a false out-of-bounds read in xxhash's short-input
// digest. Not copyable: a copy's pointer would alias the original's storage.
class Stream {
public:
    Stream() noexcept { XXH3_64bits_reset(state_); }

    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;
    Stream(Stream&&) = delete;
    Stream& operator=(Stream&&) = delete;
    ~Stream() = default;

    void update(const unsigned char* data, size_t length) noexcept {
        XXH3_64bits_update(state_, data, length);
    }

    [[nodiscard]] uint64_t digest() const noexcept { return XXH3_64bits_digest(state_); }

private:
    XXH3_state_t storage_;
    XXH3_state_t* const state_ = &storage_;
};

} // namespace

uint64_t hash_bytes(const unsigned char* data, size_t length) noexcept {
    return XXH3_64bits(data, length);
}

// One pass per block: the block is hashed from memory, then fed to the
// section stream while it is still in cache.
uint64_t hash_section(const unsigned char* data, uint64_t length, unsigned char* blocks) noexcept {
    Stream section;
    for (uint64_t block = 0, at = 0; at < length; ++block, at += kBlockBytes) {
        const auto n = static_cast<size_t>(std::min<uint64_t>(kBlockBytes, length - at));
        store64(blocks + 8 * block, XXH3_64bits(data + at, n));
        section.update(data + at, n);
    }
    return section.digest();
}

uint64_t verify_section(const unsigned char* data, uint64_t length,
                        const unsigned char* stored_blocks) noexcept {
    for (uint64_t block = 0, at = 0; at < length; ++block, at += kBlockBytes) {
        const auto n = static_cast<size_t>(std::min<uint64_t>(kBlockBytes, length - at));
        if (XXH3_64bits(data + at, n) != load64(stored_blocks + 8 * block))
            return block;
    }
    return kSectionIntact;
}

} // namespace graph_lite::internal
