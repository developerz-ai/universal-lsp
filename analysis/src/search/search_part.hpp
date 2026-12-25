// The index of a search, for the files that read it: what SymbolSearch declares and does
// not show.
#ifndef ULSP_ANALYSIS_SRC_SEARCH_SEARCH_PART_HPP
#define ULSP_ANALYSIS_SRC_SEARCH_SEARCH_PART_HPP

#include "analysis/search/fuzzy.hpp"
#include "analysis/search/symbol_search.hpp"

#include <compare>
#include <cstddef>

namespace ulsp::analysis::search {

// Fuzzy DP runs on at most this many trigram candidates per token: a
// 2-3 character token can match a large share of a big workspace, and the
// prefix array already serves those best.
inline constexpr std::size_t kMaxFuzzyCandidates = 4000;

/// How a row's name holds the names typed, and how well: the best of them. One number, for a
/// search keeps one for each of thousands of rows.
class Named {
public:
    Named() = default;

    /// `score`: 0 to 1, of rank::score; in answer to a question, how much of it.
    Named(float score, Match how) noexcept : both_(step * static_cast<float>(how) + score) {}

    Match how() const noexcept { return static_cast<Match>(both_ / step); }

    float score() const noexcept { return both_ - step * static_cast<float>(how()); }

    auto operator<=>(const Named&) const = default;

private:
    static constexpr float step = 2.0F; // above any score: 1 is the best there is
    float both_ = 0;
};

/// An index of the live rows [first, end); inside, a row counts from `first`.
struct SymbolSearch::Part {
    index::Row first = 0;
    index::Row end = 0;
    std::size_t rows = 0;
    TrigramIndex trigrams;
    PrefixIndex prefix;
    Bm25Index bm25;
};

template <class Fn>
void SymbolSearch::each_part(Fn&& fn) const {
    fn(*base_);
    if (added_ != nullptr) {
        fn(*added_);
    }
}

} // namespace ulsp::analysis::search

#endif // ULSP_ANALYSIS_SRC_SEARCH_SEARCH_PART_HPP
