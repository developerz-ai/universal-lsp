// Fuzzy name scoring, run on candidates only (trigram / prefix hits), never
// on the whole table.
//
// match(): clangd FuzzyMatch-style dynamic programming. The pattern must be a
// subsequence of the name; a character matched at a segment head (camel,
// snake, digit boundary) or right after the previous match scores more, a
// skipped stretch costs. Normalized to [0, 1].
//
// typo(): bounded Damerau-Levenshtein on the normalized spellings, for the
// query that is not a subsequence at all (`Circel`, `parseConfg`).
#ifndef ULSP_ANALYSIS_SEARCH_FUZZY_HPP
#define ULSP_ANALYSIS_SEARCH_FUZZY_HPP

#include <optional>
#include <string_view>

namespace ulsp::analysis::search {

/// Score of `pattern` against `name`; nullopt when it is not a subsequence.
std::optional<float> fuzzy_match(std::string_view pattern, std::string_view name);

/// Similarity when the edit distance is small (<= 1, or <= 2 for 8+ chars);
/// nullopt otherwise.
std::optional<float> typo_match(std::string_view pattern, std::string_view name);

} // namespace ulsp::analysis::search

#endif // ULSP_ANALYSIS_SEARCH_FUZZY_HPP
