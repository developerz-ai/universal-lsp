// How a person writes a quantity, in one place: every flag, config key and
// environment variable that is a time or a size is read here, so `7d` and
// `512M` mean the same wherever they are accepted.
#ifndef ULSP_ENGINE_CORE_UNITS_HPP
#define ULSP_ENGINE_CORE_UNITS_HPP

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

namespace ulsp::core {

/// What a duration setting accepts.
struct DurationRange {
    std::chrono::milliseconds min{1};
    std::chrono::milliseconds max = std::chrono::days{36'500};
    /// What a bare `0` means there ("never exit"); empty: 0 is refused.
    std::string_view zero = {};
};

/// `<n><ms|s|m|h|d|w>`: "500ms", "8s", "1h", "7d". A number without a unit is a
/// ConfigError naming `what`, the value and what to write instead; so is a sign,
/// a fraction, a zero (except the bare `0` of `DurationRange::zero`) or a value
/// outside `range`.
std::chrono::milliseconds parse_duration(std::string_view text, std::string_view what,
                                         const DurationRange& range = {});

/// `span` as `parse_duration` reads it, in the largest unit up to a day that is
/// exact: "2500ms", "10s", "7d"; zero is "0".
std::string duration_text(std::chrono::milliseconds span);

/// Bytes from "<n>", "<n>K", "<n>M", "<n>G" (binary units; an optional "iB" or
/// "B" suffix). Zero, an overflow or anything else is a ConfigError naming `what`.
std::uint64_t parse_size(std::string_view text, std::string_view what);

/// `bytes` for a person: "512 B", "1.5 GiB".
std::string size_text(std::uint64_t bytes);

/// How long something has gone on, for a person: its two largest units, "8s", "3m 20s", "2d 4h".
std::string elapsed_text(std::chrono::seconds span);

/// `n` for a person: "812", "46,217".
std::string count_text(std::uint64_t n);

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_UNITS_HPP
