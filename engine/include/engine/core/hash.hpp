// Content hashing: XXH3 (third_party/xxhash, ADR 0011). One hash family for
// every "did these bytes change" question — file contents, cache keys — so a
// value computed in one place compares equal to one computed in another.
#ifndef ULSP_ENGINE_CORE_HASH_HPP
#define ULSP_ENGINE_CORE_HASH_HPP

#include <cstdint>
#include <string_view>

namespace ulsp::core {

struct Hash128 {
    std::uint64_t low = 0;
    std::uint64_t high = 0;

    friend constexpr bool operator==(Hash128, Hash128) noexcept = default;
};

/// XXH3-128 of `bytes`.
Hash128 hash128(std::string_view bytes) noexcept;

/// XXH3-64 of `bytes`.
std::uint64_t hash64(std::string_view bytes) noexcept;

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_HASH_HPP
