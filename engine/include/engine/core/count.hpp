// Counts as people read them: "1 file", "2 files".
#ifndef ULSP_ENGINE_CORE_COUNT_HPP
#define ULSP_ENGINE_CORE_COUNT_HPP

#include <cstdint>
#include <string>
#include <string_view>

namespace ulsp::core {

/// What `n` things are called: `one`, or `many`, which is `one` and an s when left out.
inline std::string plural(std::uint64_t n, std::string_view one, std::string_view many = {}) {
    if (n == 1) {
        return std::string(one);
    }
    return many.empty() ? std::string(one) + "s" : std::string(many);
}

/// `n` and what it counts: "1 match", "2 matches".
inline std::string counted(std::uint64_t n, std::string_view one, std::string_view many = {}) {
    return std::to_string(n) + " " + plural(n, one, many);
}

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_COUNT_HPP
