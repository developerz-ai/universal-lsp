// The name of a function in a TermKind::external, and a place it is seen from: `kit`, and where the
// class around the call begins. `kit()` in one class and `kit()` in another may be two functions,
// and what each gives is of its own, wherever it is read (HiddenFunctions).
#ifndef ULSP_ANALYSIS_SRC_TYPES_SEEN_NAMES_HPP
#define ULSP_ANALYSIS_SRC_TYPES_SEEN_NAMES_HPP

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::analysis::types::detail {

/// Before the place. No name has it.
inline constexpr char kSeenAt = '\x1f';

inline std::string seen_name(std::string_view name, std::uint32_t at) {
    return std::string(name) + kSeenAt + std::to_string(at);
}

/// The name alone.
constexpr std::string_view bare_name(std::string_view name) noexcept {
    return name.substr(0, name.find(kSeenAt));
}

inline std::optional<std::uint32_t> seen_at(std::string_view name) {
    const auto mark = name.find(kSeenAt);
    if (mark == std::string_view::npos) {
        return std::nullopt;
    }
    std::uint32_t at = 0;
    std::from_chars(name.data() + mark + 1, name.data() + name.size(), at);
    return at;
}

} // namespace ulsp::analysis::types::detail

#endif // ULSP_ANALYSIS_SRC_TYPES_SEEN_NAMES_HPP
