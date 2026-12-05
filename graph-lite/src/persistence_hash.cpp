#include "persistence.hpp"

#include <cstddef>
#include <cstdint>

namespace graph_lite::internal {

uint64_t hash_bytes(const unsigned char* data, size_t len) {
    constexpr uint64_t kOffset = 14695981039346656037ULL;
    constexpr uint64_t kPrime = 1099511628211ULL;
    uint64_t hash = kOffset;
    for (size_t i = 0; i < len; ++i) {
        hash ^= static_cast<uint64_t>(data[i]);
        hash *= kPrime;
    }
    return hash;
}

} // namespace graph_lite::internal
