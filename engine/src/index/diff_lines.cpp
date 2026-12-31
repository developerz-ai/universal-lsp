#include "index/diff_lines.hpp"

#include "analysis/support/strings.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {
namespace {

using Lines = std::vector<std::string_view>;

/// One side of a diff, by the mark of the lines that it alone has.
enum class Side : char { before = DiffMark::before, after = DiffMark::after };

const DiffSpan& span_of(const DiffHunk& hunk, Side side) {
    return side == Side::after ? hunk.after : hunk.before;
}

/// Without the space at its end, line ends too: an editor, a mail or an agent drops it.
std::string_view trimmed(std::string_view line) {
    const auto last = line.find_last_not_of(" \t\r");
    return line.substr(0, last == std::string_view::npos ? 0 : last + 1);
}

Lines lines_of(const DiffHunk& hunk, Side side) {
    Lines out;
    out.reserve(hunk.lines.size());
    for (const DiffLine& line : hunk.lines) {
        if (line.mark == DiffMark::both || line.mark == static_cast<char>(side)) {
            out.push_back(trimmed(line.text));
        }
    }
    return out;
}

bool blank(const Lines& lines) {
    return std::ranges::all_of(lines, &std::string_view::empty);
}

/// Whether `part` is all of `whole`, or its beginning, its end or what is between them.
bool is_part(const Lines& part, const Lines& whole) {
    return part.empty() || !std::ranges::search(whole, part).empty();
}

/// The lines of a text, and where some of them stand.
class TextLines {
public:
    explicit TextLines(std::string_view text) {
        lines_.reserve(static_cast<std::size_t>(std::ranges::count(text, '\n')) + 1);
        while (!text.empty()) {
            const auto nl = text.find('\n');
            lines_.push_back(trimmed(text.substr(0, nl)));
            text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
        }
    }

    /// Whether `hunk` has its lines of `side` at the numbers of its header, and `blank` ones after
    /// them.
    bool has(const DiffHunk& hunk, Side side, std::size_t blank = 0) const {
        Lines wanted = lines_of(hunk, side);
        wanted.resize(wanted.size() + blank);
        const std::size_t first = span_of(hunk, side).first - 1U;
        return first <= lines_.size() && wanted.size() <= lines_.size() - first &&
               std::ranges::equal(wanted, std::span(lines_).subspan(first, wanted.size()));
    }

    /// The same of every hunk.
    bool has(const DiffFile& diff, Side side) const {
        return std::ranges::all_of(diff.hunks,
                                   [&](const DiffHunk& hunk) { return has(hunk, side); });
    }

    struct Place {
        std::uint32_t first = 0; // 1-based; 0: there is none
        bool only = false;       // there is no other
    };

    /// Where `wanted` stands here. Nowhere if it is blank, which says nothing.
    Place place_of(const Lines& wanted) {
        if (blank(wanted)) {
            return {};
        }
        number_lines();
        // Looked for by the rarest line, and compared by number: a file may repeat one line, or a
        // few, a hundred thousand times.
        std::vector<std::uint32_t> numbers;
        numbers.reserve(wanted.size());
        const std::vector<std::uint32_t>* rarest = nullptr;
        std::uint32_t before = 0; // the lines of `wanted` above it
        for (const std::string_view line : wanted) {
            const auto known = number_.find(line);
            if (known == number_.end()) {
                return {};
            }
            const auto& places = places_[known->second];
            if (rarest == nullptr || places.size() < rarest->size()) {
                rarest = &places;
                before = static_cast<std::uint32_t>(numbers.size());
            }
            numbers.push_back(known->second);
        }
        Place found;
        if (rarest == nullptr) {
            return found; // no line at all
        }
        for (const std::uint32_t place : *rarest) {
            if (place < before || numbers.size() > text_.size() - (place - before) ||
                !std::ranges::equal(numbers,
                                    std::span(text_).subspan(place - before, numbers.size()))) {
                continue;
            }
            if (found.first != 0) {
                return {.first = found.first, .only = false};
            }
            found = {.first = place - before + 1, .only = true};
        }
        return found;
    }

private:
    /// Gives equal lines one number. Done for the first hunk that is not where it says.
    void number_lines() {
        if (!text_.empty()) {
            return;
        }
        text_.reserve(lines_.size());
        for (const std::string_view line : lines_) {
            const auto [known, added] =
                number_.try_emplace(line, static_cast<std::uint32_t>(places_.size()));
            if (added) {
                places_.emplace_back();
            }
            places_[known->second].push_back(static_cast<std::uint32_t>(text_.size()));
            text_.push_back(known->second);
        }
    }

    Lines lines_;
    std::vector<std::uint32_t> text_; // the number of each line
    analysis::FlatMap<std::string_view, std::uint32_t> number_;
    std::vector<std::vector<std::uint32_t>> places_; // 0-based lines, by number
};

/// Whether each side of `hunk` has lines to be known by that the other one does not explain. Where
/// a hunk only adds at one end of its context, that stands wherever all of it does.
bool sides_exclude(const Lines& before, const Lines& after) {
    return !blank(before) && !blank(after) && !is_part(before, after) && !is_part(after, before);
}

/// The side of `hunk` that `text` has, and the first line of the one place where it has it.
/// nullopt: nowhere, in several places, or one side here and the other there. A change of `return
/// 1` in one function to the `return 2` that another one has, in a diff without context whose
/// numbers are old: nobody knows whether it was made.
std::optional<std::pair<Side, std::uint32_t>> found_side(const DiffHunk& hunk, TextLines& text) {
    const Lines before = lines_of(hunk, Side::before);
    const Lines after = lines_of(hunk, Side::after);
    const auto old_place = text.place_of(before);
    const auto new_place = text.place_of(after);
    if (old_place.first != 0 && new_place.first != 0 && sides_exclude(before, after)) {
        return std::nullopt;
    }
    // Of a hunk that only takes out, the new side stands wherever the old one does.
    const bool old_side = new_place.first == 0 || (old_place.first != 0 && is_part(after, before));
    const auto& place = old_side ? old_place : new_place;
    return place.only ? std::optional(std::pair(old_side ? Side::before : Side::after, place.first))
                      : std::nullopt;
}

/// Adds what `hunk` changes of `side`, whose lines begin at line `first`.
void add_changed(const DiffHunk& hunk, Side side, std::uint32_t first, ChangedLines& out) {
    if (hunk.lines.empty()) { // a header alone: all it covers
        const auto count = span_of(hunk, side).count;
        out.ranges.emplace_back(count == 0 ? std::max(first, 2U) - 1 : first,
                                count == 0 ? first : first + count - 1);
        return;
    }
    std::uint32_t line = first; // the next one of this side
    std::uint32_t here = 0;     // lines of this side alone, one after another
    std::uint32_t there = 0;    // and of the other one
    bool apart = false;         // the last of those is blank
    const auto end_run = [&] {
        if (here != 0) {
            out.ranges.emplace_back(line - here, line - 1);
        }
        // What is only on the other side changes what is around it. Of more lines that went than
        // came some may have been a definition; of those to come nothing here can depend on one.
        // The next line is not touched where a blank one kept it apart.
        if (side == Side::after ? there > here : there != 0 && here == 0) {
            out.top = out.top || line == 1;
            const std::uint32_t from = line == 1 ? 1 : line - 1;
            const std::uint32_t to = apart ? line - 1 : line;
            if (from <= to) {
                out.ranges.emplace_back(from, to);
            }
        }
        here = there = 0;
    };
    for (const DiffLine& each : hunk.lines) {
        if (each.mark == DiffMark::both) {
            end_run();
            ++line;
        } else if (each.mark == static_cast<char>(side)) {
            ++here;
            ++line;
        } else {
            ++there;
            apart = trimmed(each.text).empty();
        }
    }
    end_run();
}

ChangedLines at_its_numbers(const DiffFile& diff, Side side) {
    ChangedLines out;
    for (const DiffHunk& hunk : diff.hunks) {
        add_changed(hunk, side, span_of(hunk, side).first, out);
    }
    return out;
}

/// `text`, the new side of `diff`, as it was before it; its caller asks the hash whether that is
/// so. nullopt: the hunks are not in order, or past the end.
std::optional<EarlierText> undone(const DiffFile& diff, std::string_view text) {
    // With core.autocrlf git writes the lines of such a file without the '\r'.
    const auto nl = text.find('\n');
    const bool crlf = nl != std::string_view::npos && text.substr(0, nl).ends_with('\r');
    EarlierText before;
    auto& out = before.text;
    out.reserve(text.size());
    std::uint32_t at = 1; // the line that `text` begins with
    const auto next = [&] {
        const auto end = text.find('\n');
        const auto line = text.substr(0, end == std::string_view::npos ? end : end + 1);
        text.remove_prefix(line.size());
        ++at;
        return line;
    };
    for (const DiffHunk& hunk : diff.hunks) {
        while (at < hunk.after.first && !text.empty()) {
            out += next();
            before.lines.emplace_back();
        }
        if (at != hunk.after.first) {
            return std::nullopt;
        }
        for (const DiffLine& line : hunk.lines) {
            if (line.mark == DiffMark::before) {
                out += line.text;
                out += !line.ended ? "" : crlf && !line.text.ends_with('\r') ? "\r\n" : "\n";
                before.lines.push_back({.goes = true});
            } else if (text.empty()) {
                return std::nullopt;
            } else if (const auto held = next(); line.mark == DiffMark::both) {
                out += held;
                before.lines.emplace_back();
            }
        }
    }
    out += text;
    return before;
}

/// How many lines of context a hunk has at the end that `from_there` begins at.
template <class Range>
static std::size_t context_at(Range&& from_there) {
    const auto end = std::ranges::find_if(
        from_there, [](const DiffLine& line) { return line.mark != DiffMark::both; });
    return static_cast<std::size_t>(std::ranges::distance(from_there.begin(), end));
}

} // namespace

bool cut_short(const DiffFile& diff, std::string_view text) {
    if (diff.cut) {
        return true;
    }
    const auto lacks = [](const DiffHunk& hunk) {
        return hunk.missing_before != 0 || hunk.missing_after != 0;
    };
    if (std::ranges::none_of(diff.hunks, lacks)) {
        return false;
    }
    std::size_t context = 3; // git's, and more where a hunk begins with more
    for (const DiffHunk& hunk : diff.hunks) {
        context = std::max(context, context_at(hunk.lines | std::views::all));
    }
    const TextLines lines(text);
    return std::ranges::any_of(diff.hunks, [&](const DiffHunk& hunk) {
        return lacks(hunk) &&
               (hunk.broken_off || hunk.missing_before != hunk.missing_after ||
                context_at(hunk.lines | std::views::reverse) + hunk.missing_after > context ||
                !(lines.has(hunk, Side::after, hunk.missing_after) ||
                  lines.has(hunk, Side::before, hunk.missing_before)));
    });
}

EarlierText lines_before(const DiffFile& diff) {
    EarlierText out{.text = {}, .whole = false};
    for (std::size_t i = 0; i < diff.hunks.size(); ++i) {
        for (const DiffLine& line : diff.hunks[i].lines) {
            if (line.mark != DiffMark::after) {
                out.text.append(line.text).append("\n");
                out.lines.push_back({.hunk = i, .goes = line.mark == DiffMark::before});
            }
            if (line.mark != DiffMark::before) {
                out.after.append(line.text).append("\n");
            }
        }
    }
    return out;
}

std::optional<ChangedLines> changed_lines(const DiffFile& diff, std::string_view text,
                                          const core::Hash128& indexed) {
    const auto changes = [](const DiffHunk& hunk) {
        return hunk.lines.empty() || std::ranges::any_of(hunk.lines, [](const DiffLine& line) {
                   return line.mark != DiffMark::both;
               });
    };
    if (diff.torn || std::ranges::none_of(diff.hunks, changes)) {
        return std::nullopt;
    }
    if (std::ranges::all_of(diff.hunks, [](const DiffHunk& hunk) { return hunk.lines.empty(); })) {
        return at_its_numbers(diff, Side::after); // no line to hold against anything
    }
    if (core::hash128(text) != indexed) {
        const auto before = undone(diff, text);
        if (!before || core::hash128(before->text) != indexed ||
            !TextLines(before->text).has(diff, Side::before)) {
            return std::nullopt;
        }
        return at_its_numbers(diff, Side::before);
    }
    TextLines lines(text);
    const bool before = lines.has(diff, Side::before);
    // Of lines that were only taken out, without context, the new side has none to be right about.
    const bool says = std::ranges::any_of(
        diff.hunks, [](const DiffHunk& hunk) { return !lines_of(hunk, Side::after).empty(); });
    const auto text_before = [text](const DiffFile& applied) {
        auto whole = undone(applied, text);
        return whole ? std::move(*whole) : lines_before(applied);
    };
    // Both sides at their numbers, and not for what they have in common: of a part of a diff.
    if (before && lines.has(diff, Side::after) &&
        std::ranges::any_of(diff.hunks, [](const DiffHunk& hunk) {
            return sides_exclude(lines_of(hunk, Side::before), lines_of(hunk, Side::after));
        })) {
        return std::nullopt;
    }
    // Where a hunk only takes out what is at the end of its context, the lines that stay stand
    // there before it too (found_side()): that the new side fits shows nothing.
    const bool comes = std::ranges::any_of(diff.hunks, [](const DiffHunk& hunk) {
        return !is_part(lines_of(hunk, Side::after), lines_of(hunk, Side::before));
    });
    if (lines.has(diff, Side::after) && (comes || !before)) {
        ChangedLines out = at_its_numbers(diff, Side::after);
        out.before = text_before(diff);
        if (says) {
            return out;
        }
        // Nothing shows that they were taken out. Where they stand in one other place, that is one
        // more of the same, or the diff is not applied and has old numbers: both places changed.
        for (const DiffHunk& hunk : diff.hunks) {
            if (const auto place = lines.place_of(lines_of(hunk, Side::before)); place.only) {
                add_changed(hunk, Side::before, place.first, out);
            }
        }
        return out;
    }
    if (before) {
        return at_its_numbers(diff, Side::before);
    }
    ChangedLines out;
    DiffFile applied; // the hunks that the text has, where it has them
    for (const DiffHunk& hunk : diff.hunks) {
        const auto found = found_side(hunk, lines);
        if (!found) {
            return std::nullopt;
        }
        const auto [side, place] = *found;
        add_changed(hunk, side, place, out);
        if (side == Side::after) {
            applied.hunks.push_back(hunk);
            applied.hunks.back().after.first = place;
        }
    }
    if (!applied.hunks.empty()) {
        std::ranges::sort(applied.hunks, {}, [](const DiffHunk& hunk) { return hunk.after.first; });
        out.before = text_before(applied);
    }
    return out;
}

} // namespace ulsp::indexer
