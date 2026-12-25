// Fuzzy name scoring, run on candidates only (trigram / prefix hits), never
// on the whole table.
//
// match(): clangd FuzzyMatch-style dynamic programming. The pattern must be a
// subsequence of the name; a character matched at a segment head (camel,
// snake, digit boundary) or right after the previous match scores more, a
// skipped stretch costs. Normalized to [0, 1].
//
// typo(): bounded Damerau-Levenshtein on the normalized spellings, for the
// query that is not a subsequence at all (`Circel`, `parseConfg`). Only the
// diagonal band an allowed edit can reach is filled.
//
// One query token meets thousands of candidate names: FuzzyPattern normalizes
// it once, and neither match allocates.
#ifndef ULSP_ANALYSIS_SEARCH_FUZZY_HPP
#define ULSP_ANALYSIS_SEARCH_FUZZY_HPP

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::analysis::search {

/// How a name holds what was typed, worst to best.
enum class Match : std::uint8_t {
    letters, // its letters, in order: `leads_to` for `let`; or a typo of it
    inside,  // `delete`
    word,    // from one of the name's words on: `NOTE_LETTERS`
    start,   // `letterify`
    same,    // but for case and marks: `Let`, `let!`
    typed,   // `let`
};

class FuzzyPattern {
public:
    explicit FuzzyPattern(std::string_view pattern);

    struct Found {
        float score = 0;
        Match how = Match::letters; // `same` at best: the pattern as typed is not kept
    };

    /// Score against `name`; nullopt when the pattern is not a subsequence.
    std::optional<Found> match(std::string_view name) const;
    /// Similarity when the edit distance is small (<= 1, or <= 2 for 8+
    /// chars); nullopt otherwise.
    std::optional<float> typo(std::string_view name) const;

private:
    std::string norm_;
};

/// The score of FuzzyPattern(pattern).match(name), for a single pair.
std::optional<float> fuzzy_match(std::string_view pattern, std::string_view name);
/// FuzzyPattern(pattern).typo(name), for a single pair.
std::optional<float> typo_match(std::string_view pattern, std::string_view name);

} // namespace ulsp::analysis::search

#endif // ULSP_ANALYSIS_SEARCH_FUZZY_HPP
