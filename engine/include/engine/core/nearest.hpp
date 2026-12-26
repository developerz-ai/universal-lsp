// "Did you mean": how far two words are apart, and the known one closest to a misspelt one.
#ifndef ULSP_ENGINE_CORE_NEAREST_HPP
#define ULSP_ENGINE_CORE_NEAREST_HPP

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

namespace ulsp::core {

/// How many characters to insert, drop, change or swap with their neighbour to make `a` of `b`
/// (the optimal string alignment distance).
std::size_t edit_distance(std::string_view a, std::string_view b);

/// The one of `known` that `word` most likely is: the fewest inserted, dropped,
/// changed or swapped characters, at most one in three of the word's (and one for a
/// short word), the first of equals; or, when none is that close, the only one that
/// starts with `word`. Nullopt when nothing is.
std::optional<std::string_view> nearest(std::string_view word,
                                        std::span<const std::string_view> known);

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_NEAREST_HPP
