// The one pass of nested_spans.hpp. Out of line: the vectors live and die
// here, never in the walk that asks.
#include "nested_spans.hpp"

#include <algorithm>
#include <tuple>
#include <utility>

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

Holders holders(std::span<const Span> regions, std::span<const Span> items) {
    std::vector<std::uint32_t> order;
    for (std::uint32_t i = 0; i < regions.size(); ++i) {
        if (!regions[i].empty()) {
            order.push_back(i);
        }
    }
    // Outer before inner: a region opens before those in it.
    std::ranges::stable_sort(
        order, {}, [&](std::uint32_t i) { return std::pair{regions[i].begin, ~regions[i].end}; });
    Holders out;
    out.of.resize(items.size());
    std::vector<std::uint32_t> open; // each in the one before it
    std::size_t next = 0;
    for (std::size_t r = 0; r < items.size(); ++r) {
        const auto at = items[r].begin;
        for (; next < order.size() && regions[order[next]].begin <= at; ++next) {
            // What has ended before this one opens is let go of first, or it
            // is buried under it and looked at for every item after.
            while (!open.empty() && regions[open.back()].end <= regions[order[next]].begin) {
                ++out.checks;
                open.pop_back();
            }
            open.push_back(order[next]);
        }
        while (!open.empty() && regions[open.back()].end <= at) {
            ++out.checks;
            open.pop_back(); // ends before this item, and so before every later one
        }
        for (const auto i : open) {
            ++out.checks;
            if (regions[i].begin <= items[r].begin && items[r].end <= regions[i].end) {
                out.of[r].push_back(i);
            }
        }
        std::ranges::sort(out.of[r]);
    }
    return out;
}

} // namespace ulsp::analysis::extract::detail
