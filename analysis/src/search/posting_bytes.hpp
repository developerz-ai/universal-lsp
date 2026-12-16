// Checked reading of saved posting bytes (trigram.cpp, bm25.cpp): a loaded
// list keeps the bytes it was saved as, and a query decodes them with no
// checks at all, so load() must prove every one of them first.
#ifndef ULSP_ANALYSIS_SRC_SEARCH_POSTING_BYTES_HPP
#define ULSP_ANALYSIS_SRC_SEARCH_POSTING_BYTES_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ulsp::analysis::search {

/// One past the last row of a table of `rows` that a query can name: rows are 32 bits.
constexpr std::size_t row_limit(std::size_t rows) {
    return std::min(rows, std::size_t{1} << 32U);
}

/// Reads one LEB128 value into `v` and moves `p` past it. False when it is
/// truncated, over five bytes (no 32-bit value needs more), or longer than
/// its shortest coding — what a save never writes.
inline bool read_posting(const std::uint8_t*& p, const std::uint8_t* end, std::uint64_t& v) {
    if (p == end) {
        return false;
    }
    v = *p++;
    if (v < 0x80U) [[likely]] {
        return true;
    }
    v &= 0x7fU;
    for (unsigned shift = 7; shift < 35 && p != end; shift += 7) {
        const std::uint64_t byte = *p++;
        v |= (byte & 0x7fU) << shift;
        if (byte < 0x80U) {
            return byte != 0;
        }
    }
    return false;
}

/// Skips gaps of one or two bytes, none of them zero or longer than needed, a
/// 64-bit word at a time: `gaps` falls by as many, and what they add up to is
/// returned. Stops before the first word with any other byte pattern, or with
/// fewer than eight gaps or bytes left.
inline std::uint64_t skip_small_gaps(const std::uint8_t*& p, const std::uint8_t* end,
                                     std::uint64_t& gaps) {
    constexpr std::uint64_t ones = 0x0101010101010101ULL;
    constexpr std::uint64_t high = ones * 0x80U;
    // Adds up the eight bytes of a word (below 2^16: they go in pairs first).
    const auto bytes_sum = [](std::uint64_t word) {
        constexpr std::uint64_t even = 0x00ff00ff00ff00ffULL;
        return (((word & even) + ((word >> 8U) & even)) * 0x0001000100010001ULL) >> 48U;
    };
    std::uint64_t sum = 0;
    while (gaps >= 8 && end - p >= 8) {
        std::uint64_t word = 0;
        std::memcpy(&word, p, sizeof(word)); // little-endian (support/bytes.hpp)
        // A zero byte is a zero gap or a padded one; a byte that continues a
        // byte that continues is a gap of three.
        const std::uint64_t more = word & high;
        if (((word - ones) & ~word & high) != 0 || (more & (more << 8U)) != 0) {
            break;
        }
        // A gap cut by the end of the word waits for the next one.
        const std::uint64_t cut = more >> 63U;
        const std::uint64_t whole = ~std::uint64_t{0} >> (8 * cut);
        const std::uint64_t first_of_two = (more & whole) >> 7U; // 1 in each such byte
        const std::uint64_t second = (first_of_two << 8U) * 0xffU;
        const std::uint64_t value = word & ~high & whole;
        sum += bytes_sum(value & ~second) + 128 * bytes_sum(value & second);
        p += 8 - cut;
        gaps -= 8 - cut - bytes_sum(first_of_two);
    }
    return sum;
}

} // namespace ulsp::analysis::search

#endif // ULSP_ANALYSIS_SRC_SEARCH_POSTING_BYTES_HPP
