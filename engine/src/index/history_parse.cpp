// The parsers of piped-in history (ADR 0017): `git log --format=tformat:%x00%H --name-only`,
// `git blame --line-porcelain`, folded profile stacks. Storage: history.cpp.
#include "engine/index/history.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/trace.hpp"
#include "index/history_text.hpp"

#include <map>
#include <set>
#include <tuple>

namespace ulsp::indexer {
namespace {

using history_text::each_line;
using history_text::hex;
using history_text::number;
using history_text::trim;

/// A repository-relative path (git's) as the index names it: `repo_prefix`
/// (the workspace root relative to the repository root, '/'-terminated, ""
/// when they coincide) stripped; nullopt outside the workspace or unindexed.
std::optional<std::uint32_t> indexed(const IndexSnapshot& snap, std::string_view path,
                                     std::string_view repo_prefix) {
    if (!path.starts_with(repo_prefix)) {
        return std::nullopt; // a sibling of the workspace in the same repository
    }
    return snap.file_index(path.substr(repo_prefix.size()));
}

/// A frame's definition: `(path:line)` / ` path:line` first, else its name.
std::optional<Row> frame_row(const IndexSnapshot& snap, std::string_view frame) {
    for (const auto& f : resolve_trace(snap, {}, parse_trace(frame))) {
        if (f.symbol) {
            return f.symbol;
        }
    }
    std::string_view name = trim(frame);
    if (const auto paren = name.find('('); paren != std::string_view::npos && paren > 0) {
        name = name.substr(0, paren);
    }
    if (const auto space = name.rfind(' '); space != std::string_view::npos) {
        name = name.substr(space + 1); // `[lib] name`, `ret name`
    }
    if (name.empty()) {
        return std::nullopt;
    }
    const auto rows = resolve_symbol(snap, name);
    if (rows.size() != 1) {
        return std::nullopt;
    }
    return rows.front();
}

/// A path as git prints it: C-quoted (`"caf\303\251.ts"`) when it holds
/// bytes outside printable ASCII (core.quotePath, the default), else as is.
std::string git_path(std::string_view text) {
    if (text.size() < 2 || text.front() != '"' || text.back() != '"') {
        return std::string(text);
    }
    text = text.substr(1, text.size() - 2);
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\\' || i + 1 == text.size()) {
            out += text[i];
            continue;
        }
        const char c = text[++i];
        if (c >= '0' && c <= '7' && i + 2 < text.size()) {
            out += static_cast<char>(((c - '0') << 6) | ((text[i + 1] - '0') << 3) |
                                     (text[i + 2] - '0'));
            i += 2;
            continue;
        }
        constexpr std::string_view escaped = "abfnrtv";
        constexpr std::string_view decoded = "\a\b\f\n\r\t\v";
        const auto escape = escaped.find(c);
        out += escape == std::string_view::npos ? c : decoded[escape];
    }
    return out;
}

} // namespace

CoChangeLog parse_cochange(std::string_view git_log, const IndexSnapshot& snap,
                           std::string_view repo_prefix) {
    CoChangeLog log;
    std::set<std::string> files;
    std::size_t changed = 0; // every path of the commit, indexed or not
    bool open = false;
    const auto close = [&] {
        if (open) {
            if (changed > max_commit_files) {
                ++log.skipped_commits;
            } else {
                ++log.commits;
                for (auto a = files.begin(); a != files.end(); ++a) {
                    for (auto b = std::next(a); b != files.end(); ++b) {
                        ++log.pairs[{*a, *b}];
                    }
                }
            }
        }
        files.clear();
        changed = 0;
        open = false;
    };
    const auto invalid = [] {
        return core::ConfigError(
            "indexer::parse_cochange", "expected a NUL-prefixed Git commit hash before file paths",
            "pipe `git log --format=tformat:%x00%H --name-only --no-color --no-decorate`");
    };
    each_line(git_log, [&](std::string_view line) {
        if (line.starts_with('\0')) {
            const auto hash = line.substr(1);
            if ((hash.size() != 40 && hash.size() != 64) || !hex(hash)) {
                throw invalid();
            }
            close();
            open = true;
            return;
        }
        if (line.empty()) {
            return;
        }
        if (!open || line.find('\0') != std::string_view::npos) {
            throw invalid();
        }
        ++changed;
        if (const auto f = indexed(snap, git_path(line), repo_prefix)) {
            files.insert(snap.files()[*f]->path);
        }
    });
    close();
    return log;
}

std::vector<Blame> parse_blame(std::string_view porcelain, const IndexSnapshot& snap,
                               std::uint32_t file, std::string_view source) {
    std::vector<std::string_view> source_lines;
    each_line(source, [&](std::string_view line) { source_lines.push_back(line); });

    struct Line {
        std::string commit;
        std::string author;
        std::int64_t author_time = 0;
        std::optional<std::int64_t> committer_time;

        std::int64_t time() const { return committer_time.value_or(author_time); }
    };

    // Every line belongs to `file` at its FINAL line number; porcelain's
    // `filename` is where the line came from (before a rename), not where it is.
    std::map<std::uint32_t, Line> by_line; // 0-based final line
    Line current;
    std::uint32_t final_line = 0;
    each_line(porcelain, [&](std::string_view line) {
        if (line.starts_with('\t')) {
            if (final_line == 0 || final_line > source_lines.size() ||
                line.substr(1) != source_lines[final_line - 1]) {
                throw core::ConfigError("indexer::parse_blame",
                                        "blame porcelain does not match source at line " +
                                            std::to_string(final_line),
                                        "run git blame --line-porcelain again on the indexed file");
            }
            by_line[final_line - 1] = current;
            return;
        }
        const auto space = line.find(' ');
        const std::string_view head = line.substr(0, space);
        const std::string_view rest = space == std::string_view::npos ? "" : line.substr(space + 1);
        if ((head.size() == 40 || head.size() == 64) && hex(head)) { // SHA-1 or SHA-256
            current = {.commit = std::string(head), .author = {}, .committer_time = std::nullopt};
            const auto second = rest.find(' ');
            const std::string_view after =
                second == std::string_view::npos ? "" : rest.substr(second + 1);
            final_line = number<std::uint32_t>(after.substr(0, after.find(' '))).value_or(0);
        } else if (head == "author") {
            current.author = std::string(rest);
        } else if (head == "author-time") {
            current.author_time = number<std::int64_t>(rest).value_or(0);
        } else if (head == "committer-time") {
            current.committer_time = number<std::int64_t>(rest);
        }
    });
    std::vector<Blame> out;
    const auto& t = snap.symbols();
    {
        for (const auto r : snap.rows_of_file(file)) {
            if (!t.live(r)) {
                continue;
            }
            const Line* newest = nullptr;
            for (auto it = by_line.lower_bound(t.start_line[r]);
                 it != by_line.end() && it->first <= t.end_line[r]; ++it) {
                if (newest == nullptr || it->second.time() > newest->time()) {
                    newest = &it->second;
                }
            }
            if (newest != nullptr) {
                out.push_back({symbol_handle(snap, r), std::string(t.path(r)),
                               std::string(t.qualified_name(r)), newest->author, newest->time(),
                               newest->commit});
            }
        }
    }
    return out;
}

ProfileLog parse_folded(std::string_view folded, const IndexSnapshot& snap) {
    ProfileLog log;
    std::map<Row, Samples> by_row;
    std::map<std::string, std::optional<Row>, std::less<>> memo;
    each_line(folded, [&](std::string_view line) {
        const auto space = line.rfind(' ');
        if (space == std::string_view::npos) {
            return;
        }
        const auto count = number<std::uint64_t>(trim(line.substr(space + 1)));
        if (!count) {
            return;
        }
        log.samples += *count;
        std::vector<std::optional<Row>> stack;
        std::string_view frames = line.substr(0, space);
        while (!frames.empty()) {
            const auto semi = frames.find(';');
            const std::string_view frame = frames.substr(0, semi);
            frames = semi == std::string_view::npos ? std::string_view{} : frames.substr(semi + 1);
            auto it = memo.find(frame);
            if (it == memo.end()) {
                it = memo.emplace(std::string(frame), frame_row(snap, frame)).first;
            }
            stack.push_back(it->second);
        }
        std::set<Row> seen;
        for (const auto& row : stack) {
            if (row && seen.insert(*row).second) {
                by_row[*row].total += *count;
            }
        }
        if (stack.empty() || !stack.back()) {
            log.unmapped += *count;
        } else {
            by_row[*stack.back()].self += *count;
        }
    });
    const auto& t = snap.symbols();
    for (auto& [row, s] : by_row) {
        s.handle = symbol_handle(snap, row);
        s.path = std::string(t.path(row));
        s.name = std::string(t.qualified_name(row));
        log.rows.push_back(s);
    }
    std::sort(log.rows.begin(), log.rows.end(), [](const Samples& a, const Samples& b) {
        return std::tie(b.total, b.self, a.handle) < std::tie(a.total, a.self, b.handle);
    });
    return log;
}

} // namespace ulsp::indexer
