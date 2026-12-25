// The lists a search keeps its hits in, and how they become one.
#ifndef ULSP_ANALYSIS_SRC_SEARCH_HIT_LISTS_HPP
#define ULSP_ANALYSIS_SRC_SEARCH_HIT_LISTS_HPP

#include "analysis/search/symbol_search.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

namespace ulsp::analysis::search {

/// The best `limit` hits so far, the worst of them on top.
class Best {
public:
    /// `candidates`: how many there are to add at most. The limit alone says nothing of
    /// that: who asks for all there is passes the size of the table.
    Best(std::size_t limit, std::size_t candidates)
        : limit_(limit), most_(std::min(limit, candidates)) {}

    /// Whether nothing that scores `ceiling` at most gets in.
    bool turns_away(float ceiling) const {
        return hits_.size() == limit_ && ceiling < hits_.front().score;
    }

    bool empty() const noexcept { return hits_.empty(); }

    void add(const Hit& hit);

    std::vector<Hit> sorted() &&;

private:
    std::size_t limit_;
    std::size_t most_;
    std::vector<Hit> hits_;
};

/// Code and what stands beside it as one list, best first: what a topic is called in a
/// document comes after what does it. `counts`: for names typed, the score from which code
/// matches by more than chance. When some does, headings and config keys come after all of
/// it. None, for a question: when code matches, and not by a trace only, no heading is above
/// half of the best of it.
std::vector<Hit> code_first(std::vector<Hit> code, std::vector<Hit> beside,
                            std::optional<float> counts);

/// Puts what the words of the query name when joined where it belongs among `hits`, best
/// first: before all others when it is all that was asked, else close to the best of them.
void lead(const std::vector<SymbolSearch::Joined>& joined, std::vector<Hit>& hits);

} // namespace ulsp::analysis::search

#endif // ULSP_ANALYSIS_SRC_SEARCH_HIT_LISTS_HPP
