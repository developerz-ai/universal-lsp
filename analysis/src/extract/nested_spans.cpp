// The one pass of nested_spans.hpp. Out of line: the vectors live and die
// here, never in the walk that asks.
#include "nested_spans.hpp"

#include <algorithm>
#include <tuple>

namespace ulsp::analysis::extract::detail {

NestedSpans::NestedSpans(std::span<const Span> spans)
    : spans_(spans.begin(), spans.end()), open_(spans.size()) {
    // Outer before inner where two begin together.
    std::ranges::sort(spans_, [](Span a, Span b) {
        return std::tuple{a.begin, b.end} < std::tuple{b.begin, a.end};
    });
}

NestedSpans::~NestedSpans() = default;

std::optional<Span> NestedSpans::innermost(std::uint32_t begin, std::uint32_t end) {
    // The live ones are a chain, each holding the next: what has ended is
    // behind every later question too.
    const auto close_before = [&](std::uint32_t at) {
        while (depth_ > 0 && spans_[open_[depth_ - 1]].end <= at) {
            ++checks_;
            --depth_;
        }
    };
    while (next_ < spans_.size() && spans_[next_].begin <= begin) {
        ++checks_;
        close_before(spans_[next_].begin);
        open_[depth_++] = next_++;
    }
    close_before(begin);
    // Innermost first; a range past the end of one may lie in an outer one.
    for (auto i = depth_; i-- > 0;) {
        ++checks_;
        if (spans_[open_[i]].end >= end) {
            return spans_[open_[i]];
        }
    }
    return std::nullopt;
}

} // namespace ulsp::analysis::extract::detail
