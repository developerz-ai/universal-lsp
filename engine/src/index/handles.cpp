#include "engine/index/handles.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cstddef>
#include <span>

namespace ulsp::indexer {
namespace {

using analysis::index::Row;
using analysis::index::SymbolTable;

constexpr unsigned min_digits = 6;
constexpr unsigned max_digits = 32;   // the whole hash
constexpr unsigned column_digits = 8; // of SymbolTable::key_prefix
constexpr unsigned digit_bits = 4;
constexpr unsigned handle_bits = min_digits * digit_bits;
constexpr unsigned rest_bits = (column_digits - min_digits) * digit_bits;

/// Calls `fn(prefix, row)` for each live row.
template <class F>
void each_live(const SymbolTable& table, F&& fn) {
    Row row = 0;
    table.key_prefix.for_each_span([&](std::span<const std::uint32_t> prefixes) {
        for (const std::uint32_t prefix : prefixes) {
            if (table.live(row)) {
                fn(prefix, row);
            }
            ++row;
        }
    });
}

/// What two entries share when the handles of six digits are the same.
std::uint32_t first_digits(const std::pair<std::uint32_t, Row>& entry) {
    return entry.first >> rest_bits;
}

/// How many digits two hashes have in common from the start.
unsigned shared_digits(core::Hash128 a, core::Hash128 b) {
    const auto high = static_cast<unsigned>(std::countl_zero(a.high ^ b.high));
    const auto bits =
        a.high != b.high ? high : high + static_cast<unsigned>(std::countl_zero(a.low ^ b.low));
    return bits / digit_bits;
}

} // namespace

Handles::Handles(const SymbolTable& table) {
    // A bit per value of the first six digits, or fewer in a small table, where a few rows
    // then share a bit and not the digits: they are dropped once sorted.
    const std::size_t bits =
        std::min(std::size_t{1} << handle_bits, std::bit_ceil(64 * (table.live_count() + 1)));
    std::vector<bool> seen(bits);
    std::vector<bool> twice(bits);
    const auto bit = [&](std::uint32_t prefix) { return (prefix >> rest_bits) & (bits - 1); };
    each_live(table, [&](std::uint32_t prefix, Row) {
        if (seen[bit(prefix)]) {
            twice[bit(prefix)] = true;
        }
        seen[bit(prefix)] = true;
    });
    std::vector<std::pair<std::uint32_t, Row>> rows;
    each_live(table, [&](std::uint32_t prefix, Row row) {
        if (twice[bit(prefix)]) {
            rows.emplace_back(prefix, row);
        }
    });
    std::ranges::sort(rows);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto alike = [&](std::size_t other) {
            return other < rows.size() && first_digits(rows[other]) == first_digits(rows[i]);
        };
        if (alike(i - 1) || alike(i + 1)) { // 0 - 1 is past the end
            clashing_.push_back(rows[i]);
        }
    }
}

std::string Handles::of(const SymbolTable& table, Row row) const {
    const auto key = table.key(row);
    const auto hash = key.hash();
    unsigned digits = min_digits;
    for (const auto& [prefix, other] : std::ranges::equal_range(
             clashing_, table.key_prefix[row] >> rest_bits, {}, first_digits)) {
        if (other != row) {
            digits = std::max(digits, shared_digits(hash, table.key(other).hash()) + 1);
        }
    }
    return key.handle(std::min(digits, max_digits));
}

std::vector<Row> with_handle(const SymbolTable& table, std::string_view hex) {
    const auto is_hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
    if (hex.empty() || hex.size() > max_digits || !std::ranges::all_of(hex, is_hex)) {
        return {};
    }
    // The digits the column has, as the first value that starts so and how many more do.
    const std::size_t digits = std::min<std::size_t>(hex.size(), column_digits);
    std::uint32_t value = 0;
    std::from_chars(hex.data(), hex.data() + digits, value, 16);
    const auto spare = static_cast<unsigned>((column_digits - digits) * digit_bits);
    const std::uint32_t first = value << spare;
    const std::uint32_t more = (std::uint32_t{1} << spare) - 1;
    std::vector<Row> out;
    const auto starts_so = [&](std::uint32_t prefix) { return prefix - first <= more; };
    // Every row, but 64 at a time and by one column: `impact` takes 100 handles, and row by
    // row they cost 70 ms among 500 000 symbols. An index of handles costs memory for good.
    constexpr std::size_t block = 64;
    Row row = 0;
    table.key_prefix.for_each_span([&](std::span<const std::uint32_t> prefixes) {
        for (; !prefixes.empty(); prefixes = prefixes.subspan(std::min(block, prefixes.size()))) {
            const auto some = prefixes.first(std::min(block, prefixes.size()));
            bool any = false;
            for (const std::uint32_t prefix : some) {
                any |= starts_so(prefix);
            }
            for (std::size_t i = 0; any && i < some.size(); ++i) {
                const Row at = row + static_cast<Row>(i);
                if (starts_so(some[i]) && table.live(at) &&
                    (hex.size() <= column_digits ||
                     table.key(at).handle(static_cast<unsigned>(hex.size())).substr(1) == hex)) {
                    out.push_back(at);
                }
            }
            row += static_cast<Row>(some.size());
        }
    });
    return out;
}

} // namespace ulsp::indexer
