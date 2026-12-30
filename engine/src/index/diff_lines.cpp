#include "index/diff_lines.hpp"

#include "analysis/support/strings.hpp"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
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

    /// The first line of the only place that `wanted` has here, 1-based. nullopt: there is none,
    /// there are several, or `wanted` is blank, which says nothing.
    std::optional<std::uint32_t> only_place(const Lines& wanted) {
        if (std::ranges::all_of(wanted, &std::string_view::empty)) {
            return std::nullopt;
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
                return std::nullopt;
            }
            const auto& places = places_[known->second];
            if (rarest == nullptr || places.size() < rarest->size()) {
                rarest = &places;
                before = static_cast<std::uint32_t>(numbers.size());
            }
            numbers.push_back(known->second);
        }
        if (rarest == nullptr) {
            return std::nullopt; // no line at all
        }
        std::optional<std::uint32_t> found;
        for (const std::uint32_t place : *rarest) {
            if (place < before || numbers.size() > text_.size() - (place - before) ||
                !std::ranges::equal(numbers,
                                    std::span(text_).subspan(place - before, numbers.size()))) {
                continue;
            }
            if (found) {
                return std::nullopt;
            }
            found = place - before + 1;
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
std::optional<std::string> undone(const DiffFile& diff, std::string_view text) {
    // With core.autocrlf git writes the lines of such a file without the '\r'.
    const auto nl = text.find('\n');
    const bool crlf = nl != std::string_view::npos && text.substr(0, nl).ends_with('\r');
    std::string out;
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
        }
        if (at != hunk.after.first) {
            return std::nullopt;
        }
        for (const DiffLine& line : hunk.lines) {
            if (line.mark == DiffMark::before) {
                out += line.text;
                out += !line.ended ? "" : crlf && !line.text.ends_with('\r') ? "\r\n" : "\n";
            } else if (text.empty()) {
                return std::nullopt;
            } else if (const auto held = next(); line.mark == DiffMark::both) {
                out += held;
            }
        }
    }
    out += text;
    return out;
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
    const TextLines lines(text);
    return std::ranges::any_of(diff.hunks, [&](const DiffHunk& hunk) {
        return lacks(hunk) && (hunk.missing_before != hunk.missing_after ||
                               !(lines.has(hunk, Side::after, hunk.missing_after) ||
                                 lines.has(hunk, Side::before, hunk.missing_before)));
    });
}

EarlierText lines_before(const DiffFile& diff) {
    EarlierText out{.text = {}, .whole = false};
    for (const DiffHunk& hunk : diff.hunks) {
        for (const DiffLine& line : hunk.lines) {
            if (line.mark != DiffMark::after) {
                out.text.append(line.text).append("\n");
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
        if (!before || core::hash128(*before) != indexed ||
            !TextLines(*before).has(diff, Side::before)) {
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
        return whole ? EarlierText{.text = std::move(*whole)} : lines_before(applied);
    };
    if (lines.has(diff, Side::after) && (says || !before)) {
        ChangedLines out = at_its_numbers(diff, Side::after);
        out.before = text_before(diff);
        return out;
    }
    if (before) {
        return at_its_numbers(diff, Side::before);
    }
    ChangedLines out;
    DiffFile applied; // the hunks that the text has, where it has them
    for (const DiffHunk& hunk : diff.hunks) {
        Side side = Side::after;
        auto place = lines.only_place(lines_of(hunk, side));
        if (!place) {
            side = Side::before;
            place = lines.only_place(lines_of(hunk, side));
        }
        if (!place) {
            return std::nullopt;
        }
        add_changed(hunk, side, *place, out);
        if (side == Side::after) {
            applied.hunks.push_back(hunk);
            applied.hunks.back().after.first = *place;
        }
    }
    if (!applied.hunks.empty()) {
        std::ranges::sort(applied.hunks, {}, [](const DiffHunk& hunk) { return hunk.after.first; });
        out.before = text_before(applied);
    }
    return out;
}

} // namespace ulsp::indexer
