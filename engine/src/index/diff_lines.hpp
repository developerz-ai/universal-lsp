// Which lines of a file, as it was indexed, a diff is about. The numbers in a diff are those of two
// texts, and the index has the lines of one: the new side once the change is in it, the old one for
// an edit that came after or a patch that is not applied, and neither for a diff written by hand.
// So the lines themselves are held against the text, whose hash says that it is the indexed one.
#ifndef ULSP_ENGINE_SRC_INDEX_DIFF_LINES_HPP
#define ULSP_ENGINE_SRC_INDEX_DIFF_LINES_HPP

#include "engine/core/hash.hpp"
#include "engine/index/queries.hpp"
#include "index/unified_diff.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// A file as it was before a diff.
struct EarlierText {
    std::string text;
    /// False: the lines that the hunks have of it alone, for want of the others.
    bool whole = true;

    struct Line {
        /// Of a text that is not whole: between two hunks nobody knows what is missing.
        std::size_t hunk = 0;
        bool goes = false; // the diff takes it out

        friend bool operator==(const Line&, const Line&) = default;
    };

    /// Its lines, from the first one on: none of those after them goes.
    std::vector<Line> lines{};
    /// Beside a text that is not whole: what the hunks have of the one after the diff.
    std::string after{};

    friend bool operator==(const EarlierText&, const EarlierText&) = default;
};

struct ChangedLines {
    /// 1-based and inclusive. Of lines that are not in the text, those around the gap.
    LineRanges::mapped_type ranges;
    /// Something came or went above the first line: code of the file, whatever stands on that line.
    bool top = false;
    /// The file before the diff, where the text that was indexed has the diff in it. nullopt: that
    /// is the text before it, or the hunks are headers alone.
    std::optional<EarlierText> before;
};

/// What the hunks of `diff` have of the text before it, and of the one after.
EarlierText lines_before(const DiffFile& diff);

/// Whether `diff` has fewer lines than its headers count, so that it is cut there, or they are
/// wrong. Not where all it lacks are blank lines of context at the end of a hunk, as `text` has
/// them there: they are lost with the space at the end of a text, and changed nothing. That `text`
/// has blank lines there proves little: a cut hunk may have gone on with what they replace. So they
/// are no more than a hunk has of context, and a diff that ends with a line end lost no space.
bool cut_short(const DiffFile& diff, std::string_view text);

/// What `diff` changes in the text of the hash `indexed`: `text`, which is the file as it is now,
/// or what it was before `diff`. Lines, not hunks: context did not change.
///
/// By the numbers of one side where all of its lines stand at them, and of a diff that only takes
/// out, without context, also where that stands still. Else each hunk by the one place its lines
/// have. nullopt: some have none, or several, or the lines of the one side stand here and
/// those of the other there, or no line has a mark, and nobody knows what changed.
std::optional<ChangedLines> changed_lines(const DiffFile& diff, std::string_view text,
                                          const core::Hash128& indexed);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_DIFF_LINES_HPP
