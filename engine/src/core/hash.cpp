#include "engine/core/hash.hpp"

#include <xxhash.h>

namespace ulsp::core {

Hash128 hash128(std::string_view bytes) noexcept {
    const XXH128_hash_t h = XXH3_128bits(bytes.data(), bytes.size());
    return {h.low64, h.high64};
}

std::uint64_t hash64(std::string_view bytes) noexcept {
    return XXH3_64bits(bytes.data(), bytes.size());
}

} // namespace ulsp::core
