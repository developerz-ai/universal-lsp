// Where a change starts: "these lines changed" (a unified diff), or whole
// files, as graph nodes for impact.cpp to walk from.
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/trace.hpp"

#include <algorithm>
#include <charconv>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

constexpr std::string_view nowhere = "/dev/null";

std::uint32_t parse_number(std::string_view text) {
    std::uint32_t value = 0;
    std::from_chars(text.data(), text.data() + text.size(), value);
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

/// One hunk's lines as they are read.
class Hunk {
public:
    /// `@@ -12,3 +12,4 @@ ...`
    explicit Hunk(std::string_view header) {
        const auto side = [&](std::string_view sign) {
            const auto at = header.find(sign);
            auto spec =
                at == std::string_view::npos ? std::string_view{} : header.substr(at + sign.size());
            spec = spec.substr(0, spec.find(' '));
            const auto comma = spec.find(',');
            return std::pair(
                parse_number(spec.substr(0, comma)),
                comma == std::string_view::npos ? 1U : parse_number(spec.substr(comma + 1)));
        };
        old_left_ = side(" -").second;
        std::tie(first_, new_left_) = side(" +");
        // `+7,0`: what went stood after line 7.
        line_ = new_left_ == 0 ? first_ + 1 : std::max(first_, 1U);
        count_ = new_left_;
    }

    bool open() const noexcept { return old_left_ != 0 || new_left_ != 0; }

    /// False: `line` is no line of a hunk.
    bool read(std::string_view line) {
        const char mark = line.empty() ? ' ' : line.front();
        if (mark == '\\') {
            return true; // "\ No newline at end of file"
        }
        if (mark == '+' && new_left_ != 0) {
            ++added_;
            --new_left_;
            ++line_;
        } else if (mark == '-' && old_left_ != 0) {
            ++removed_;
            --old_left_;
        } else if (mark == ' ' && old_left_ != 0 && new_left_ != 0) {
            flush();
            --old_left_;
            --new_left_;
            ++line_;
        } else {
            return false;
        }
        read_ = true;
        return true;
    }

    std::vector<std::pair<std::uint32_t, std::uint32_t>> take() {
        flush();
        if (!read_) { // a header alone: all it covers
            const auto first = std::max(first_, 1U);
            ranges_.emplace_back(first, count_ == 0 ? first : first_ + count_ - 1);
        }
        return std::move(ranges_);
    }

private:
    /// Ends a run of changed lines.
    void flush() {
        if (added_ != 0) {
            ranges_.emplace_back(line_ - added_, line_ - 1);
        }
        if (removed_ > added_) { // the lines the gap is between
            ranges_.emplace_back(std::max(line_, 2U) - 1, line_);
        }
        added_ = removed_ = 0;
    }

    std::uint32_t old_left_ = 0;
    std::uint32_t new_left_ = 0;
    std::uint32_t first_ = 0;
    std::uint32_t count_ = 0;
    std::uint32_t line_ = 0; // the next new-side line
    std::uint32_t added_ = 0;
    std::uint32_t removed_ = 0;
    bool read_ = false;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges_;
};

/// The path of `diff --git a/P b/P`, when both sides are the same one.
std::string same_path(std::string_view sides) {
    if (sides.starts_with('"')) {
        std::string before = read_path(sides);
        std::string after(nowhere);
        strip_prefixes(before, after);
        return before;
    }
    const auto half = sides.size() / 2;
    std::string before(sides.substr(0, half));
    std::string after(sides.substr(std::min(half + 1, sides.size())));
    strip_prefixes(before, after);
    return before == after ? after : std::string();
}

} // namespace

LineRanges parse_unified_diff(std::string_view diff) {
    LineRanges out;
    std::string before;
    std::string current;
    std::string headless; // named by `diff --git`, no `+++` line yet
    std::optional<Hunk> hunk;
    const auto end_hunk = [&] {
        if (hunk) {
            auto ranges = hunk->take();
            auto& into = out[current];
            into.insert(into.end(), ranges.begin(), ranges.end());
            hunk.reset();
        }
    };
    const auto end_file = [&] {
        end_hunk();
        if (!headless.empty()) {
            out[headless].emplace_back(0, 0); // binary, renamed, or its mode alone changed
        }
        headless.clear();
        current.clear();
    };
    while (!diff.empty()) {
        const auto nl = diff.find('\n');
        std::string_view line = diff.substr(0, nl);
        diff.remove_prefix(nl == std::string_view::npos ? diff.size() : nl + 1);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        // Inside a hunk `--- x` is a removed line that reads `-- x`.
        if (hunk && hunk->open() && hunk->read(line)) {
            continue;
        }
        if (line.starts_with("diff --git ")) {
            end_file();
            headless = same_path(line.substr(11));
        } else if (line.starts_with("rename to ") || line.starts_with("copy to ")) {
            headless = read_path(line.substr(line.find(" to ") + 4));
        } else if (line.starts_with("--- ")) {
            end_hunk();
            before = read_path(line.substr(4));
        } else if (line.starts_with("+++ ")) {
            end_hunk();
            headless.clear();
            current = read_path(line.substr(4));
            strip_prefixes(before, current);
            if (current == nowhere) { // deleted: the whole old file changed
                current.clear();
                if (!before.empty() && before != nowhere) {
                    out[before].emplace_back(0, 0);
                }
            } else {
                out[current]; // a file with no hunks still counts
            }
        } else if (line.starts_with("@@") && !current.empty()) {
            end_hunk();
            hunk.emplace(line);
        }
    }
    end_file();
    return out;
}

std::vector<std::uint32_t> seeds_for_files(const IndexSnapshot& snap,
                                           const std::vector<std::string>& paths,
                                           std::vector<std::string>& unknown) {
    std::vector<std::uint32_t> seeds;
    for (const std::string& path : paths) {
        const auto file = snap.file_index(path);
        if (!file || snap.file_node(*file) == kNoIndex) {
            unknown.push_back(path);
            continue;
        }
        seeds.push_back(snap.file_node(*file));
        for (const Row r : snap.rows_of_file(*file)) {
            seeds.push_back(snap.row_node(r));
        }
    }
    return seeds;
}

std::vector<std::uint32_t> seeds_for_changes(const IndexSnapshot& snap, const LineRanges& changes,
                                             std::vector<std::string>& unknown) {
    constexpr Row top = analysis::index::SymbolTable::kNoRow;
    const auto& t = snap.symbols();
    std::set<std::uint32_t> seeds;
    for (const auto& [path, ranges] : changes) {
        const auto file = snap.file_index(path);
        const bool whole = ranges.empty() ||
                           std::ranges::any_of(ranges, [](const auto& r) { return r.first == 0; });
        if (whole || !file) {
            const auto more = seeds_for_files(snap, {path}, unknown);
            seeds.insert(more.begin(), more.end());
            continue;
        }

        struct Children {
            std::vector<Row> rows; // in line order, as rows are
            /// Per row: the last line (1-based) of it and all before it.
            std::vector<std::uint32_t> reach;
        };

        std::map<Row, Children> children;
        for (const Row r : snap.rows_of_file(*file)) {
            auto& [rows, reach] = children[t.parent[r]];
            rows.push_back(r);
            reach.push_back(std::max(reach.empty() ? 0U : reach.back(), t.end_line[r] + 1));
        }

        // Down to the definitions that hold each line, a level at a time.
        struct Part {
            Row owner;
            std::uint32_t first; // 1-based
            std::uint32_t last;
        };

        std::vector<Part> parts;
        for (const auto& [first, last] : ranges) {
            parts.push_back({top, first, last});
        }
        while (!parts.empty()) {
            const Part part = parts.back();
            parts.pop_back();
            std::uint32_t next = part.first; // the first line no child has yet
            bool own = false;
            const auto& [rows, reach] = children[part.owner];
            const auto first = std::ranges::lower_bound(reach, part.first) - reach.begin();
            for (const Row child : std::span(rows).subspan(static_cast<std::size_t>(first))) {
                if (t.start_line[child] + 1 > part.last) {
                    break;
                }
                const std::uint32_t begin = std::max(t.start_line[child] + 1, part.first);
                const std::uint32_t end = std::min(t.end_line[child] + 1, part.last);
                if (begin > end) {
                    continue;
                }
                own = own || begin > next;
                next = std::max(next, end + 1);
                parts.push_back({child, begin, end});
            }
            if (own || next <= part.last) {
                seeds.insert(part.owner == top ? snap.file_node(*file) : snap.row_node(part.owner));
            }
        }
    }
    seeds.erase(kNoIndex);
    return {seeds.begin(), seeds.end()};
}

std::vector<std::uint32_t> seeds_to_test(const IndexSnapshot& snap,
                                         std::vector<std::uint32_t> seeds, const NameScan& scan) {
    std::vector<std::uint32_t> symbols;
    std::ranges::copy_if(seeds, std::back_inserter(symbols), [&](std::uint32_t node) {
        return snap.graph().ref(node).row != kNoIndex;
    });
    const auto uses = unexplained_uses(snap, symbols, scan);
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> around; // one use of many
    for (std::size_t i = 0; i < symbols.size(); ++i) {
        const bool all_known = uses[i].complete && !uses[i].more;
        if (proven_uses(snap, symbols[i]).none() || !all_known) {
            seeds.push_back(snap.file_node(snap.graph().ref(symbols[i]).file));
        }
        for (const auto* found : {&uses[i].unexplained, &uses[i].along, &uses[i].aliases}) {
            for (const auto& use : *found) {
                const auto [it, fresh] = around.try_emplace({use.file, use.begin}, kNoIndex);
                if (fresh) {
                    const auto row = enclosing_definition(snap, use.file, use.line, use.begin);
                    it->second = row ? snap.row_node(*row) : snap.file_node(use.file);
                }
                seeds.push_back(it->second);
            }
        }
    }
    std::erase(seeds, kNoIndex);
    std::ranges::sort(seeds);
    seeds.erase(std::unique(seeds.begin(), seeds.end()), seeds.end());
    return seeds;
}

} // namespace ulsp::indexer
