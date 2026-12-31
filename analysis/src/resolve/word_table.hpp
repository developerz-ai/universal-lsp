// A long list of words that is asked for every import of every file a question looks at: written as
// one text, for clang-format gives each element of a long table a line, and searched by halves.
//   constexpr std::string_view kText = "abc bcd cde";
//   constexpr auto kWords = word_table<word_count(kText)>(kText);
//   static_assert(std::ranges::is_sorted(kWords), "searched by halves");
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_WORD_TABLE_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_WORD_TABLE_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>

namespace ulsp::analysis::resolve {

consteval std::size_t word_count(std::string_view text) {
    return static_cast<std::size_t>(std::ranges::count(text, ' ')) + 1;
}

/// The words of `text`, with one space between them.
template <std::size_t N>
consteval std::array<std::string_view, N> word_table(std::string_view text) {
    std::array<std::string_view, N> out;
    for (auto& word : out) {
        word = text.substr(0, text.find(' '));
        text.remove_prefix(std::min(word.size() + 1, text.size()));
    }
    return out;
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_WORD_TABLE_HPP
