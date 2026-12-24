// The files one C/C++ translation unit is made of, in the order the
// preprocessor reads them. Two places in different files compare by that
// order, never by byte offset: it is what decides whether a header's
// declaration precedes a reference in the file that includes it.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_TRANSLATION_UNIT_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_TRANSLATION_UNIT_HPP

#include "file_record.hpp"

#include <compare>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

struct Workspace;

/// A place in a translation unit. `segment` numbers the stretches of text
/// between #include lines, in reading order.
struct TuPoint {
    std::uint32_t segment = 0;
    std::uint32_t offset = 0;

    friend auto operator<=>(const TuPoint&, const TuPoint&) = default;
};

class TranslationUnit {
public:
    /// Inclusions followed before giving up: past it the unit is not
    /// `complete()` and nothing is concluded from what it does not show.
    static constexpr std::size_t kMaxInclusions = 2048;
    /// The same for the stretches of text between their lines, each of which is kept.
    static constexpr std::uint32_t kMaxSegments = 1U << 18U;

    /// Throws core::Cancelled where the time of the file being resolved is out (WorkCount).
    TranslationUnit(const Workspace& ws, FileId root);

    /// Every file of the unit, in first-read order; the root first.
    std::span<const FileId> files() const noexcept { return files_; }

    bool complete() const noexcept { return complete_; }

    /// An inclusion under some `#if`.
    struct Conditional {
        /// The root's #include it comes through, when a branch holds that line.
        std::uint32_t root_line = extract::kNone;
        /// A branch of a header on the way holds it too.
        bool nested = false;

        friend bool operator==(const Conditional&, const Conditional&) = default;
    };

    /// The ways the file is included up to `limit` when all of them are
    /// conditional; empty when one is not.
    std::span<const Conditional> conditional(FileId file, TuPoint limit) const;

    /// Where `offset` of `file` is first read; nullopt outside the unit.
    std::optional<TuPoint> first(FileId file, std::uint32_t offset) const;
    /// The same for the root or another of `files()`: InvariantError when it is neither.
    TuPoint first_in(FileId file, std::uint32_t offset) const;
    /// Where it is last read up to `limit`: a header with no include guard
    /// is read again at each #include.
    std::optional<TuPoint> last(FileId file, std::uint32_t offset, TuPoint limit) const;
    /// Every reading of it up to `limit`, in order.
    std::vector<TuPoint> reads(FileId file, std::uint32_t offset, TuPoint limit) const;
    /// The same for a place that is read by then: InvariantError when it is not.
    TuPoint last_in(FileId file, std::uint32_t offset, TuPoint limit) const;

    bool before(FileId file, std::uint32_t offset, TuPoint limit) const {
        const auto at = first(file, offset);
        return at && *at <= limit;
    }

private:
    struct Visit {
        std::uint32_t first_mark = 0;
        std::uint32_t marks = 0;
    };

    struct Entry {
        std::vector<std::uint32_t> visits;
        std::vector<Conditional> conditional;
        /// The segment each of them starts at, ascending.
        std::vector<std::uint32_t> since;
        /// That of the first unconditional inclusion.
        std::uint32_t certain = extract::kNone;
        /// One of them is `{kNone, nested}`.
        bool nested = false;
        /// While the walk is in it: what it includes may name it again.
        bool open = false;
    };

    TuPoint at(const Visit& visit, std::uint32_t offset) const;

    std::vector<FileId> files_;
    FlatMap<FileId, Entry> entries_;
    std::vector<Visit> visits_;
    /// (first offset of the segment, its number), ascending per visit.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> marks_;
    bool complete_ = true;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_TRANSLATION_UNIT_HPP
