// Properly nested spans (each two are apart or one holds the other), asked in
// source order which of them most closely holds a range: one pass over them,
// so a file's questions cost what its spans and questions do, never their
// product.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_NESTED_SPANS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_NESTED_SPANS_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ulsp::analysis::extract::detail {

class NestedSpans {
public:
    explicit NestedSpans(std::span<const Span> spans);
    ~NestedSpans();
    NestedSpans(const NestedSpans&) = delete;
    NestedSpans& operator=(const NestedSpans&) = delete;
    NestedSpans(NestedSpans&&) = delete;
    NestedSpans& operator=(NestedSpans&&) = delete;

    /// The innermost span holding [begin, end), or none. `begin` never
    /// decreases from one question to the next.
    std::optional<Span> innermost(std::uint32_t begin, std::uint32_t end);

    /// Spans looked at so far: the work, for the tests that bound it.
    std::uint64_t checks() const noexcept { return checks_; }

private:
    std::vector<Span> spans_; // by begin, outer before inner
    std::size_t next_ = 0;    // the first not begun
    /// Indices into spans_ of those begun and not ended, outer before inner;
    /// `depth_` of them are live.
    std::vector<std::size_t> open_;
    std::size_t depth_ = 0;
    std::uint64_t checks_ = 0;
};

/// For each of `items`, in source order, the indexes of the `regions` that hold
/// it, lowest first; an empty region holds nothing. One sweep: what is open is
/// only ever what holds the last region opened.
struct Holders {
    std::vector<std::vector<std::uint32_t>> of; // per item
    std::uint64_t checks = 0;                   // regions looked at: the work
};

Holders holders(std::span<const Span> regions, std::span<const Span> items);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_NESTED_SPANS_HPP
