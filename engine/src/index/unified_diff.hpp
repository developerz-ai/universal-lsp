// A unified diff as it is written: its files, and the lines of each hunk. Where those lines are in
// the text that was indexed is another question (index/diff_lines.hpp).
#ifndef ULSP_ENGINE_SRC_INDEX_UNIFIED_DIFF_HPP
#define ULSP_ENGINE_SRC_INDEX_UNIFIED_DIFF_HPP

#include <concepts>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// The mark of a line in a hunk, which says the side of the diff that has it.
struct DiffMark {
    static constexpr char both = ' ';
    static constexpr char before = '-';
    static constexpr char after = '+';
};

struct DiffLine {
    char mark = DiffMark::both;
    /// Without the mark and the '\n'. A '\r' is part of it.
    std::string_view text;
    /// False: `\ No newline at end of file`.
    bool ended = true;
};

/// The lines of one side that a hunk is about, by its header.
struct DiffSpan {
    std::uint32_t first = 1; // 1-based; of no lines, the one after the place where they were
    std::uint32_t count = 0;
};

struct DiffHunk {
    DiffSpan before;
    DiffSpan after;
    std::vector<DiffLine> lines; // none: a header alone, which stands for all it covers
    /// How many lines of each side its header counts, and the hunk has not.
    std::uint32_t missing_before = 0;
    std::uint32_t missing_after = 0;
    /// The diff ends in it, behind the end of a line, as `| head` leaves one: what is missing may
    /// be anything. Without that line end it may be the space that somebody cut off.
    bool broken_off = false;
};

struct DiffFile {
    /// Deleted, renamed, binary, or its mode alone changed.
    bool whole = false;
    /// A hunk has no numbers, or more lines than its header counts: some of it was not read.
    bool torn = false;
    /// The diff ends in the head of the file, or of a hunk: `--- a/x` with nothing after it, an
    /// `index 1..2` that no hunk follows. Within one that is DiffHunk::missing_before (`cut_short`,
    /// index/diff_lines.hpp).
    bool cut = false;
    /// What it was called before, where the diff renames it; "" where it does not.
    std::string from;
    std::vector<DiffHunk> hunks;
};

/// By path. The lines are views into the text that was read.
using UnifiedDiff = std::map<std::string, DiffFile>;

/// `git diff` output, any prefixes and quoting git is configured to give. Empty when `diff` holds
/// no file: it is then no diff at all.
UnifiedDiff parse_unified_diff(std::string_view diff);

/// Of a text that is gone after the call the lines would be views into nothing.
template <class Text>
    requires std::same_as<Text, std::string>
UnifiedDiff parse_unified_diff(Text&& diff) = delete;

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_UNIFIED_DIFF_HPP
