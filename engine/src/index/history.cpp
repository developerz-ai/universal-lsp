#include "engine/index/history.hpp"

#include "engine/core/hash.hpp"
#include "engine/edit/text_edit.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/trace.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <optional>
#include <set>

namespace ulsp::indexer {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view cochange_file = "cochange.tsv";
constexpr std::string_view blame_dir = "blame"; // one file per blamed source
constexpr std::string_view samples_file = "samples.tsv";

/// Splits `text` into lines without their `\r\n` / `\n`.
template <class F>
void each_line(std::string_view text, F&& fn) {
    while (!text.empty()) {
        const auto nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        fn(line);
    }
}

bool hex(std::string_view s) {
    return std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    });
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
    }
    return s;
}

template <class T>
std::optional<T> number(std::string_view s) {
    T n{};
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
    if (ec != std::errc{} || end != s.data() + s.size()) {
        return std::nullopt;
    }
    return n;
}

/// A TSV cell, escaped losslessly: `\\`, `\t`, `\n`, `\r` (a path may hold any).
std::string cell(std::string_view s) {
    std::string out;
    for (const char c : s) {
        switch (c) {
        case '\\':
            out += "\\\\";
            break;
        case '\t':
            out += "\\t";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        default:
            out += c;
            break;
        }
    }
    return out;
}

/// The cells of a row, unescaped.
std::vector<std::string> cells(std::string_view line) {
    std::vector<std::string> out(1);
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\t') {
            out.emplace_back();
        } else if (line[i] == '\\' && i + 1 < line.size()) {
            const char e = line[++i];
            out.back() += e == 't' ? '\t' : e == 'n' ? '\n' : e == 'r' ? '\r' : e;
        } else {
            out.back() += line[i];
        }
    }
    return out;
}

/// The blame file of one source: named by a hash of its path, so two
/// ingests of different files never write the same file.
fs::path blame_path(const fs::path& cache_dir, std::string_view path) {
    const auto h = core::hash128(path);
    std::array<char, 33> name{};
    std::snprintf(name.data(), name.size(), "%016llx%016llx",
                  static_cast<unsigned long long>(h.high), static_cast<unsigned long long>(h.low));
    return cache_dir / "history" / blame_dir / (std::string(name.data()) + ".tsv");
}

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

void write(const fs::path& cache_dir, std::string_view name, const std::string& text) {
    fs::create_directories(cache_dir / "history");
    edit::atomic_write(cache_dir / "history" / name, text);
}

[[noreturn]] void corrupt(const fs::path& file, std::string_view ingest) {
    throw core::ConfigError("indexer::History", file.string() + " is not ulsp's history format",
                            "rerun `ulsp " + std::string(ingest) + "` to rewrite it");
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
        out += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c;
    }
    return out;
}

/// Ingested text as it may reach a terminal: control characters (an escape
/// sequence in an author name) become `?`.
std::string printable(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7f) {
            c = '?';
        }
    }
    return out;
}

/// One row of a blame file; nullopt when malformed.
std::optional<Blame> blame_row(std::string_view line) {
    const auto c = cells(line);
    const auto time = c.size() == 6 ? number<std::int64_t>(c[1]) : std::nullopt;
    if (!time) {
        return std::nullopt;
    }
    return Blame{std::string(c[0]), std::string(c[4]), std::string(c[5]), std::string(c[3]), *time,
                 std::string(c[2])};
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
    // Where in a commit's record a line falls: headers until the first blank
    // line, then the (indented) message, then one changed path per line.
    // Only a header can be `Author: ...`; only `commit <hash>` or a bare hash
    // starts a commit — a file named `commit notes.ts` stays a file.
    enum class At : std::uint8_t { headers, message, paths };
    At at = At::paths;
    const auto starts_commit = [](std::string_view line) {
        const auto rest = line.starts_with("commit ") ? line.substr(7) : line;
        const auto hash = rest.substr(0, rest.find(' ')); // `commit <hash> (HEAD -> main)`
        return hash.size() >= 7 && hash.size() <= 64 && hex(hash) &&
               (hash.size() == rest.size() || line.starts_with("commit "));
    };
    each_line(git_log, [&](std::string_view line) {
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        if (starts_commit(line)) {
            close();
            open = true;
            at = At::headers;
            return;
        }
        if (trim(line).empty()) {
            if (at == At::headers) {
                at = At::message;
            } else if (at == At::paths && changed != 0) {
                close();
            }
            return;
        }
        if (at == At::headers) {
            return; // Author:, Date:, Merge:, ...
        }
        if (at == At::message && (line.front() == ' ' || line.front() == '\t')) {
            return; // git indents the message by four spaces
        }
        at = At::paths;
        open = true;
        ++changed;
        if (const auto f = indexed(snap, git_path(line), repo_prefix)) {
            files.insert(snap.files()[*f]->path);
        }
    });
    close();
    return log;
}

std::vector<Blame> parse_blame(std::string_view porcelain, const IndexSnapshot& snap,
                               std::uint32_t file) {
    struct Line {
        std::string commit;
        std::string author;
        std::int64_t time = 0;
    };

    // Every line belongs to `file` at its FINAL line number; porcelain's
    // `filename` is where the line came from (before a rename), not where it is.
    std::map<std::uint32_t, Line> by_line; // 0-based final line
    Line current;
    std::uint32_t final_line = 0;
    each_line(porcelain, [&](std::string_view line) {
        if (line.starts_with('\t')) {
            if (final_line > 0) {
                by_line[final_line - 1] = current;
            }
            return;
        }
        const auto space = line.find(' ');
        const std::string_view head = line.substr(0, space);
        const std::string_view rest = space == std::string_view::npos ? "" : line.substr(space + 1);
        if ((head.size() == 40 || head.size() == 64) && hex(head)) { // SHA-1 or SHA-256
            current.commit = std::string(head);
            const auto second = rest.find(' ');
            const std::string_view after =
                second == std::string_view::npos ? "" : rest.substr(second + 1);
            final_line = number<std::uint32_t>(after.substr(0, after.find(' '))).value_or(0);
        } else if (head == "author") {
            current.author = std::string(rest);
        } else if (head == "author-time") {
            current.time = number<std::int64_t>(rest).value_or(0);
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
                if (newest == nullptr || it->second.time > newest->time) {
                    newest = &it->second;
                }
            }
            if (newest != nullptr) {
                out.push_back({symbol_handle(snap, r), std::string(t.path(r)),
                               std::string(t.qualified_name(r)), newest->author, newest->time,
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

void History::save(const fs::path& cache_dir, const CoChangeLog& log) {
    std::string text;
    for (const auto& [pair, n] : log.pairs) {
        text += std::to_string(n) + "\t" + cell(pair.first) + "\t" + cell(pair.second) + "\n";
    }
    write(cache_dir, cochange_file, text);
}

void History::save(const fs::path& cache_dir, const std::vector<Blame>& blame,
                   std::string_view path) {
    // One file per blamed source, replaced whole: concurrent ingests of
    // different files touch different files, and re-ingesting a file is how
    // a corrupt one is repaired.
    std::string text;
    for (const auto& b : blame) {
        text += cell(b.handle) + "\t" + std::to_string(b.time) + "\t" + cell(b.commit) + "\t" +
                cell(b.author) + "\t" + cell(b.path) + "\t" + cell(b.name) + "\n";
    }
    const fs::path file = blame_path(cache_dir, path);
    fs::create_directories(file.parent_path());
    edit::atomic_write(file, text);
}

void History::save(const fs::path& cache_dir, const ProfileLog& profile) {
    std::string text;
    for (const auto& s : profile.rows) {
        text += cell(s.handle) + "\t" + std::to_string(s.self) + "\t" + std::to_string(s.total) +
                "\t" + cell(s.path) + "\t" + cell(s.name) + "\n";
    }
    write(cache_dir, samples_file, text);
}

History History::load(const fs::path& cache_dir, Part parts) {
    History h;
    const fs::path dir = cache_dir / "history";
    const auto wants = [&](Part p) {
        return (static_cast<unsigned>(parts) & static_cast<unsigned>(p)) != 0;
    };
    if (const auto text = wants(Part::cochange)
                              ? workspace::read_text_if_exists(dir / cochange_file)
                              : std::nullopt) {
        each_line(*text, [&](std::string_view line) {
            const auto c = cells(line);
            const auto n = c.size() == 3 ? number<std::uint32_t>(c[0]) : std::nullopt;
            if (!n) {
                corrupt(dir / cochange_file, "ingest-cochange");
            }
            h.cochange_[std::string(c[1])].emplace_back(std::string(c[2]), *n);
            h.cochange_[std::string(c[2])].emplace_back(std::string(c[1]), *n);
        });
    }
    std::error_code ec;
    if (wants(Part::blame) && fs::is_directory(dir / blame_dir, ec)) {
        for (const auto& entry : fs::directory_iterator(dir / blame_dir, ec)) {
            const auto text = workspace::read_text_if_exists(entry.path());
            if (!text || entry.path().extension() != ".tsv") {
                continue; // an atomic write's staging file, or gone meanwhile
            }
            each_line(*text, [&](std::string_view line) {
                auto b = blame_row(line);
                if (!b) {
                    corrupt(entry.path(), "ingest-blame");
                }
                const std::string handle = b->handle;
                h.blame_[handle] = std::move(*b);
            });
        }
    }
    if (const auto text = wants(Part::samples) ? workspace::read_text_if_exists(dir / samples_file)
                                               : std::nullopt) {
        each_line(*text, [&](std::string_view line) {
            const auto c = cells(line);
            const auto self = c.size() == 5 ? number<std::uint64_t>(c[1]) : std::nullopt;
            const auto total = c.size() == 5 ? number<std::uint64_t>(c[2]) : std::nullopt;
            if (!self || !total) {
                corrupt(dir / samples_file, "ingest-profile");
            }
            h.samples_[std::string(c[0])] = {std::string(c[0]), std::string(c[3]),
                                             std::string(c[4]), *self, *total};
        });
    }
    return h;
}

std::vector<std::pair<std::string, std::uint32_t>> History::cochanges(std::string_view path,
                                                                      std::size_t limit) const {
    const auto it = cochange_.find(path);
    if (it == cochange_.end()) {
        return {};
    }
    auto out = it->second;
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    if (out.size() > limit) {
        out.resize(limit);
    }
    return out;
}

const Blame* History::blame(std::string_view handle) const {
    const auto it = blame_.find(handle);
    return it == blame_.end() ? nullptr : &it->second;
}

const Samples* History::samples(std::string_view handle) const {
    const auto it = samples_.find(handle);
    return it == samples_.end() ? nullptr : &it->second;
}

std::string History::describe(std::string_view handle, std::string_view path,
                              std::string_view prefix) const {
    std::string out;
    if (const Blame* b = blame(handle)) {
        const std::chrono::sys_seconds at{std::chrono::seconds{b->time}};
        const std::chrono::year_month_day day{std::chrono::floor<std::chrono::days>(at)};
        const auto two = [](unsigned v) { return (v < 10 ? "0" : "") + std::to_string(v); };
        out += std::string(prefix) + "last changed " + std::to_string(int(day.year())) + "-" +
               two(unsigned(day.month())) + "-" + two(unsigned(day.day())) + " by " +
               printable(b->author) + " (" + printable(b->commit.substr(0, 7)) + ")\n";
    }
    if (const Samples* s = samples(handle)) {
        out += std::string(prefix) + "profile: " + std::to_string(s->total) + " samples (" +
               std::to_string(s->self) + " self)\n";
    }
    const auto with = cochanges(path, 5);
    if (!with.empty()) {
        out += std::string(prefix) + "changes with:";
        for (std::size_t i = 0; i < with.size(); ++i) {
            out +=
                (i == 0 ? " " : ", ") + with[i].first + " (" + std::to_string(with[i].second) + ")";
        }
        out += "\n";
    }
    return out;
}

std::vector<std::string> History::hottest(std::size_t limit) const {
    std::vector<const Samples*> all;
    all.reserve(samples_.size());
    for (const auto& [handle, s] : samples_) {
        all.push_back(&s);
    }
    std::stable_sort(all.begin(), all.end(),
                     [](const Samples* a, const Samples* b) { return a->total > b->total; });
    std::vector<std::string> out;
    for (std::size_t i = 0; i < all.size() && i < limit; ++i) {
        out.push_back(all[i]->handle);
    }
    return out;
}

} // namespace ulsp::indexer
