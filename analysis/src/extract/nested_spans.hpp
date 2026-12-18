// Properly nested spans (each two are apart or one holds the other), asked in
// source order which of them most closely holds a range: one pass over them,
// so a file's questions cost what its spans and questions do, never their
// product.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_NESTED_SPANS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_NESTED_SPANS_HPP

#include "analysis/extract/file_facts.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <tuple>
#include <vector>

namespace ulsp::analysis::extract::detail {

class NestedSpans {
public:
    explicit NestedSpans(std::span<const Span> spans) : spans_(spans.begin(), spans.end()) {
        // Outer before inner where two begin together.
        std::ranges::sort(spans_, [](Span a, Span b) {
            return std::tuple{a.begin, b.end} < std::tuple{b.begin, a.end};
        });
    }

    /// The innermost span holding [begin, end), or none. `begin` never
    /// decreases from one question to the next.
    std::optional<Span> innermost(std::uint32_t begin, std::uint32_t end) {
        // The open ones are a chain, each holding the next: what has ended is
        // behind every later question too.
        const auto close_before = [&](std::uint32_t at) {
            while (!open_.empty() && open_.back().end <= at) {
                ++checks_;
                open_.pop_back();
            }
        };
        while (next_ < spans_.size() && spans_[next_].begin <= begin) {
            ++checks_;
            close_before(spans_[next_].begin);
            open_.push_back(spans_[next_++]);
        }
        close_before(begin);
        // Innermost first; a range past the end of one may lie in an outer one.
        for (auto i = open_.size(); i-- > 0;) {
            ++checks_;
            if (open_[i].end >= end) {
                return open_[i];
            }
        }
        return std::nullopt;
    }

    /// Spans looked at so far: the work, for the tests that bound it.
    std::uint64_t checks() const noexcept { return checks_; }

private:
    std::vector<Span> spans_;
    std::size_t next_ = 0;
    std::vector<Span> open_; // those begun, outer below inner
    std::uint64_t checks_ = 0;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_NESTED_SPANS_HPP
