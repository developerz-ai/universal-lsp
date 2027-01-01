#include "index/unified_diff.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <optional>
#include <system_error>
#include <utility>

namespace ulsp::indexer {
namespace {

constexpr std::string_view nowhere = "/dev/null";

/// The most lines that a text may have here: a line and a count of them have a sum.
constexpr std::uint32_t most_lines = std::numeric_limits<std::int32_t>::max();

/// nullopt: `text` does not begin with a number of lines.
std::optional<std::uint32_t> parse_number(std::string_view text) {
    std::uint32_t value = 0;
    const auto read = std::from_chars(text.data(), text.data() + text.size(), value);
    if (read.ec != std::errc{} || value > most_lines) {
        return std::nullopt;
    }
    return value;
}

/// The first path of `text`: as git writes it, C-quoted when it holds a byte git
/// calls unusual (`"b/na\303\257ve.py"`); a tab ends a bare one (`x\t2024-...`).
std::string read_path(std::string_view text) {
    if (!text.starts_with('"')) {
        return std::string(text.substr(0, text.find('\t')));
    }
    std::string out;
    for (std::size_t i = 1; i < text.size() && text[i] != '"'; ++i) {
        if (text[i] != '\\' || i + 1 == text.size()) {
            out += text[i];
            continue;
        }
        const char c = text[++i];
        if (c >= '0' && c <= '3' && i + 2 < text.size()) {
            out +=
                static_cast<char>((c - '0') * 64 + (text[i + 1] - '0') * 8 + (text[i + 2] - '0'));
            i += 2;
            continue;
        }
        constexpr std::string_view escaped = "abtnvfr";
        constexpr std::string_view meant = "\a\b\t\n\v\f\r";
        const auto at = escaped.find(c);
        out += at == std::string_view::npos ? c : meant[at];
    }
    return out;
}

/// git's prefixes come in pairs of two different letters (`a/` `b/`, and with
/// diff.mnemonicPrefix `c/` `i/` `o/` `w/`): the same one on both sides is a
/// directory (diff.noprefix).
void strip_prefixes(std::string& before, std::string& after) {
    const auto prefixed = [](const std::string& path) {
        return path.size() > 2 && path[1] == '/' &&
               std::string_view("abciow").find(path[0]) != std::string_view::npos;
    };
    const bool one_side = before == nowhere || after == nowhere || before.empty();
    if (!(before == nowhere || before.empty() || prefixed(before)) ||
        !(after == nowhere || prefixed(after)) || (!one_side && before[0] == after[0])) {
        return;
    }
    for (std::string* path : {&before, &after}) {
        if (*path != nowhere && !path->empty()) {
            path->erase(0, 2);
        }
    }
}

/// The `-12,3` or `+12,4` of `@@ -12,3 +12,4 @@ ...`; `sign` is what stands before its numbers.
std::optional<DiffSpan> read_span(std::string_view header, std::string_view sign) {
    const auto at = header.find(sign);
    if (at == std::string_view::npos) {
        return std::nullopt;
    }
    auto spec = header.substr(at + sign.size());
    spec = spec.substr(0, spec.find(' '));
    const auto comma = spec.find(',');
    const auto first = parse_number(spec.substr(0, comma));
    const auto count =
        comma == std::string_view::npos ? std::optional(1U) : parse_number(spec.substr(comma + 1));
    if (!first || !count) {
        return std::nullopt;
    }
    // `+7,0`: what went stood after line 7.
    return DiffSpan{.first = *count == 0 ? *first + 1 : std::max(*first, 1U), .count = *count};
}

/// A hunk as its lines are read, until both sides have as many as its header counts.
class OpenHunk {
public:
    explicit OpenHunk(const DiffSpan& before, const DiffSpan& after)
        : hunk_{.before = before, .after = after, .lines = {}}, before_left_(before.count),
          after_left_(after.count) {}

    bool open() const noexcept { return before_left_ != 0 || after_left_ != 0; }

    /// Whether `--- x`, `+++ y` are the last two lines it counts, and not the head of a file.
    bool ends_with_two() const noexcept { return before_left_ == 1 && after_left_ == 1; }

    /// Whether the hunk that `rest` begins with is the next one of the same file. Its numbers go on
    /// from this one, which has had nothing but lines that went: `diff -U0` writes those first,
    /// then what came, and no line around them, which any other hunk with one behind it ends in.
    bool goes_on_in(std::string_view rest) const {
        const auto nl = std::min(rest.find('\n'), rest.size());
        const auto before = read_span(rest.substr(0, nl), " -");
        const auto after = read_span(rest.substr(0, nl), " +");
        rest.remove_prefix(std::min(nl + 1, rest.size()));
        const bool has_lines = !hunk_.lines.empty() || rest.starts_with(DiffMark::after) ||
                               (rest.starts_with(DiffMark::before) && !rest.starts_with("--- "));
        if (!before || !after || !has_lines) { // a diff of headers alone has the next file there
            return false;
        }
        const auto between = [](const DiffSpan& one, const DiffSpan& next) {
            return std::int64_t{next.first} - one.first - one.count;
        };
        return between(hunk_.before, *before) >= 0 &&
               between(hunk_.before, *before) == between(hunk_.after, *after) &&
               std::ranges::all_of(
                   hunk_.lines, [](const DiffLine& line) { return line.mark == DiffMark::before; });
    }

    /// False: `line`, which has no '\n', is no line of the hunk.
    bool read(std::string_view line) {
        if (line.starts_with('\\')) { // "\ No newline at end of file"
            if (hunk_.lines.empty()) {
                return false;
            }
            hunk_.lines.back().ended = false;
            return true;
        }
        const bool bare = line.empty() || line == "\r"; // a blank line, cut short on its way
        const char mark = bare ? DiffMark::both : line.front();
        if ((mark != DiffMark::both && mark != DiffMark::before && mark != DiffMark::after) ||
            (mark != DiffMark::after && before_left_ == 0) ||
            (mark != DiffMark::before && after_left_ == 0)) {
            return false;
        }
        before_left_ -= mark == DiffMark::after ? 0U : 1U;
        after_left_ -= mark == DiffMark::before ? 0U : 1U;
        hunk_.lines.push_back({.mark = mark, .text = bare ? line : line.substr(1)});
        return true;
    }

    /// `broken_off`: DiffHunk::broken_off, where it is still open.
    DiffHunk take(bool broken_off) && {
        if (!hunk_.lines.empty()) { // a header alone stands for all its lines
            hunk_.missing_before = before_left_;
            hunk_.missing_after = after_left_;
            hunk_.broken_off = broken_off && open();
        }
        return std::move(hunk_);
    }

private:
    DiffHunk hunk_;
    std::uint32_t before_left_;
    std::uint32_t after_left_;
};

/// The path of `diff --git a/P b/P`, when both sides are the same one.
std::string same_path(std::string_view sides) {
    const auto half = sides.size() / 2; // one in quotes too: it is written the same twice
    const bool quoted = sides.starts_with('"');
    const auto first = sides.substr(0, half);
    const auto second = sides.substr(std::min(half + 1, sides.size()));
    std::string before = quoted ? read_path(first) : std::string(first);
    std::string after = quoted ? read_path(second) : std::string(second);
    strip_prefixes(before, after);
    return before == after ? after : std::string();
}

/// Of the sides of a `diff --git a/x b/x` that is cut in the second: the first.
std::string first_path(std::string_view sides) {
    std::string before = read_path(sides.substr(0, sides.find(" b/")));
    std::string after(nowhere);
    strip_prefixes(before, after);
    return before;
}

/// What the head of a file says of the lines after it, a line at a time.
class FileHead {
public:
    /// Whether more has to follow, so that a diff that ends here was cut.
    bool goes_on() const noexcept { return goes_on_; }

    void read(std::string_view line) {
        constexpr std::string_view similar = "similarity index ";
        constexpr std::string_view index = "index ";
        const auto begins = [&](std::string_view with) { return line.starts_with(with); };
        if (begins("diff --git ")) {
            goes_on_ = true;
            changed_ = false;
        } else if (begins("--- ") || begins("+++ ") || begins("old mode ") ||
                   begins("new file mode ") || begins("deleted file mode ")) {
            goes_on_ = true; // of a file that came or went, an empty one too, git says its `index`
        } else if (begins(similar)) {
            changed_ = line.substr(similar.size()) != "100%";
            goes_on_ = true;
        } else if (begins("rename to ") || begins("copy to ")) {
            goes_on_ = changed_;
        } else if (begins(index)) {
            goes_on_ = !of_an_empty_file(line.substr(index.size()));
        } else if (begins("new mode ") || begins("Binary files ") || begins("GIT binary patch") ||
                   begins("@@")) {
            goes_on_ = false;
        }
    }

private:
    /// Whether `0000000..e69de29`, or that turned round, is all there is to say: a file came, or
    /// went, that had nothing in it. By git's names of the empty blob, of SHA-1 and of SHA-256.
    static bool of_an_empty_file(std::string_view blobs) {
        const auto dots = blobs.find("..");
        if (dots == std::string_view::npos) {
            return false;
        }
        const auto before = blobs.substr(0, dots);
        const auto after = blobs.substr(dots + 2);
        const auto none = [](std::string_view blob) {
            return blob.find_first_not_of('0') == std::string_view::npos;
        };
        const auto empty = [](std::string_view blob) {
            return blob.starts_with("e69de29") || blob.starts_with("473a0f4");
        };
        return (none(before) && empty(after)) || (empty(before) && none(after));
    }

    bool goes_on_ = false;
    bool changed_ = false; // the file is renamed, and is not what it was
};

/// The path of a `--- a/x` that the diff ends in; "" for a line that is no such head, but words.
std::string cut_head(std::string_view line) {
    constexpr std::string_view mark = "--- ";
    if (!line.starts_with(mark)) {
        return {};
    }
    std::string before = read_path(line.substr(mark.size()));
    const std::string written = before;
    std::string after(nowhere);
    strip_prefixes(before, after);
    return before == nowhere || (before == written && written.find(' ') != std::string::npos)
               ? std::string()
               : before;
}

/// A header without lines stands for all that it covers where the diff has headers alone, and is
/// where it was cut where others have theirs.
void find_cut_headers(UnifiedDiff& diff) {
    const auto bare = [](const DiffHunk& hunk) {
        return hunk.lines.empty() && hunk.before.count + hunk.after.count != 0;
    };
    const bool lines = std::ranges::any_of(
        diff, [&](const auto& file) { return !std::ranges::all_of(file.second.hunks, bare); });
    for (auto& [path, file] : diff) {
        file.cut = file.cut || (lines && std::ranges::any_of(file.hunks, bare));
    }
}

/// The first hunk of the file that a line `--- a/x` is the head of, and all behind it: `rest` is
/// what stands after that line. "" where that does not go on as the head of a file does.
std::string_view hunk_of_head(std::string_view rest) {
    const auto nl = rest.find('\n');
    if (!rest.starts_with("+++ ") || nl == std::string_view::npos) {
        return {};
    }
    rest.remove_prefix(nl + 1);
    return rest.starts_with("@@") ? rest : std::string_view{};
}

/// Whether the two lines of such a head say one path, or none on one side. The last two that a hunk
/// counts may read alike, `-- old` that went and `++ new` that came, but hardly so.
bool names_one_file(std::string_view line, std::string_view next) {
    const auto path = [](std::string_view of) {
        const auto text = of.substr(4, of.find('\n') - 4); // behind `--- `, `+++ `
        return read_path(text.ends_with('\r') ? text.substr(0, text.size() - 1) : text);
    };
    std::string before = path(line);
    std::string after = path(next);
    strip_prefixes(before, after);
    return before == after || before == nowhere || after == nowhere;
}

} // namespace

UnifiedDiff parse_unified_diff(std::string_view diff) {
    UnifiedDiff out;
    std::string before;
    std::string current;
    std::string headless;      // named by `diff --git`, no `+++` line yet
    std::string from;          // of `rename from`
    std::string unnamed;       // by `diff --git`, whose sides are not the same
    bool named_by_git = false; // the next `+++` is of a file that `diff --git` began
    bool of_git = false;       // so is the one whose hunks are read, and the one after it will be
    std::string_view last;
    const bool line_ended = diff.ends_with('\n');
    FileHead head;
    std::optional<OpenHunk> hunk;
    const auto end_hunk = [&](bool broken_off = false) {
        if (hunk) {
            out[current].hunks.push_back(std::move(*hunk).take(broken_off));
            hunk.reset();
        }
    };
    const auto end_file = [&](bool broken_off = false) {
        end_hunk(broken_off);
        if (!headless.empty()) { // binary, renamed, or its mode alone changed
            out[headless].whole = true;
            out[headless].from = from;
        }
        if (headless.empty() && current.empty() && !unnamed.empty()) {
            out[unnamed].whole = out[unnamed].cut = true;
        }
        headless.clear();
        current.clear();
        from.clear();
        unnamed.clear();
    };
    while (!diff.empty()) {
        const auto nl = diff.find('\n');
        const std::string_view raw = diff.substr(0, nl);
        diff.remove_prefix(nl == std::string_view::npos ? diff.size() : nl + 1);
        // Inside a hunk `--- x` is a removed line that reads `-- x`. One written by hand may count
        // more lines than it has, and the next file begins there: that hunk is cut short.
        const auto its_hunk =
            hunk && !of_git && raw.starts_with("--- ") ? hunk_of_head(diff) : std::string_view{};
        const bool next_file =
            hunk && !its_hunk.empty() &&
            (!hunk->ends_with_two() || (names_one_file(raw, diff) && !hunk->goes_on_in(its_hunk)));
        if (hunk && !next_file && (hunk->open() || raw.starts_with('\\')) && hunk->read(raw)) {
            continue;
        }
        const std::string_view line = raw.ends_with('\r') ? raw.substr(0, raw.size() - 1) : raw;
        head.read(line);
        last = line.empty() ? last : line;
        if (line.starts_with("diff --git ")) {
            end_file();
            headless = same_path(line.substr(11));
            unnamed = headless.empty() ? first_path(line.substr(11)) : "";
            named_by_git = true;
        } else if (line.starts_with("rename to ") || line.starts_with("copy to ")) {
            headless = read_path(line.substr(line.find(" to ") + 4));
        } else if (line.starts_with("rename from ")) {
            from = read_path(line.substr(12));
        } else if (line.starts_with("--- ")) {
            end_hunk();
            before = read_path(line.substr(4));
        } else if (line.starts_with("+++ ")) {
            end_hunk();
            const std::string of_both = std::exchange(headless, {});
            of_git = std::exchange(named_by_git, false);
            current = read_path(line.substr(4));
            strip_prefixes(before, current);
            const bool deleted = current == nowhere;
            const bool one_side = deleted || before == nowhere;
            if (deleted) {
                current = before == nowhere ? "" : before;
            }
            if (one_side && !of_both.empty()) { // `b/new.py` alone may have a prefix, or none
                current = of_both;
            }
            if (!current.empty()) { // a file with no hunks still counts
                out[current].whole = out[current].whole || deleted;
                out[current].from = from;
            }
        } else if (line.starts_with("@@") && !current.empty()) {
            end_hunk();
            const auto was = read_span(line, " -");
            const auto is = read_span(line, " +");
            // `@@@`: of a merge, whose lines have a mark for each parent.
            if (was && is && !line.starts_with("@@@")) {
                hunk.emplace(*was, *is);
                out[current].cut = out[current].cut || line.find(" @@") == std::string_view::npos;
            } else {
                out[current].torn = true;
            }
        } else if (hunk &&
                   (line.starts_with(DiffMark::before) || line.starts_with(DiffMark::after)) &&
                   line != "-- " && line != "--") { // `git format-patch` signs so
            out[current].torn = true;
        } else if (hunk && !line.empty() && !line.starts_with(DiffMark::both)) {
            end_hunk(); // what follows is no part of it: the next commit of `git log -p`
        }
    }
    if (head.goes_on()) {
        // The head of a plain diff is two lines: with no more after them, one of those is the last.
        const std::string cut = !headless.empty()          ? headless
                                : last.starts_with("+++ ") ? current
                                                           : cut_head(last);
        if (!cut.empty()) { // else end_file() has the two names that `diff --git` says
            out[cut].cut = true;
            out[cut].whole = out[cut].whole || out[cut].hunks.empty();
        }
    }
    end_file(line_ended);
    find_cut_headers(out);
    return out;
}

} // namespace ulsp::indexer
