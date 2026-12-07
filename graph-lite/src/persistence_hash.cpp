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
#include <memory>

namespace graph_lite::internal {
namespace {

// RAII over a streaming state; reset is mandatory before the first update.
// Heap, not stack: clang-tidy >= 21's clang-analyzer-security.ArrayBound cannot
// relate a stack state's buffer to its totalLen after update, and reports a
// false out-of-bounds read in xxhash's short-input digest. One allocation per
// section; failure throws through the noexcept callers, i.e. terminates.
class Stream {
public:
    Stream() { XXH3_64bits_reset(state_.get()); }

    void update(const unsigned char* data, size_t length) noexcept {
        XXH3_64bits_update(state_.get(), data, length);
    }

    [[nodiscard]] uint64_t digest() const noexcept { return XXH3_64bits_digest(state_.get()); }

private:
    std::unique_ptr<XXH3_state_t> state_ = std::make_unique<XXH3_state_t>();
};

// One pass per block: the block is hashed from memory, then fed to the
// section stream while it is still in cache.
template <typename Fn>
uint64_t walk_blocks(const unsigned char* data, uint64_t length, Fn&& per_block) noexcept {
    Stream section;
    for (uint64_t block = 0, at = 0; at < length; ++block, at += kBlockBytes) {
        const auto n = static_cast<size_t>(std::min<uint64_t>(kBlockBytes, length - at));
        if (!per_block(block, XXH3_64bits(data + at, n)))
            return kSectionIntact; // the caller already knows the answer
        section.update(data + at, n);
    }
    return section.digest();
}

} // namespace

uint64_t hash_bytes(const unsigned char* data, size_t length) noexcept {
    return XXH3_64bits(data, length);
}

uint64_t hash_section(const unsigned char* data, uint64_t length, unsigned char* blocks) noexcept {
    return walk_blocks(data, length, [&](uint64_t block, uint64_t hash) {
        store64(blocks + 8 * block, hash);
        return true;
    });
}

uint64_t verify_section(const unsigned char* data, uint64_t length,
                        const unsigned char* stored_blocks, uint64_t section_hash) noexcept {
    uint64_t bad = kSectionIntact;
    const uint64_t digest = walk_blocks(data, length, [&](uint64_t block, uint64_t hash) {
        if (hash == load64(stored_blocks + 8 * block))
            return true;
        bad = block;
        return false;
    });
    if (bad != kSectionIntact)
        return bad;
    return digest == section_hash ? kSectionIntact : kSectionHashOnly;
}

} // namespace graph_lite::internal
