// How a file's facts name text: a string of their pool, bytes of the source, and
// where those are in lines.
#ifndef ULSP_ANALYSIS_EXTRACT_TEXT_REF_HPP
#define ULSP_ANALYSIS_EXTRACT_TEXT_REF_HPP

#include <cstdint>
#include <limits>

namespace ulsp::analysis::extract {

inline constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

struct StrRef {
    std::uint32_t offset = 0;
    std::uint32_t length = 0;
};

/// Byte span [begin, end) in the file. begin == end: absent.
struct Span {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;

    bool empty() const noexcept { return begin == end; }

    friend constexpr bool operator==(Span, Span) noexcept = default;
};

/// A span plus its 0-based line/column start and end (columns in bytes —
/// the internal encoding; UTF-16 exists only at the wire).
struct Range {
    Span bytes;
    std::uint32_t start_line = 0;
    std::uint32_t start_col = 0;
    std::uint32_t end_line = 0;
    std::uint32_t end_col = 0;
};

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_TEXT_REF_HPP
