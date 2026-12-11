#include "engine/index/history.hpp"

#include "engine/core/hash.hpp"
#include "engine/edit/text_edit.hpp"
#include "index/history_text.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <optional>

namespace ulsp::indexer {
namespace {

using history_text::each_line;
using history_text::number;

namespace fs = std::filesystem;

constexpr std::string_view cochange_file = "cochange.tsv";
constexpr std::string_view blame_dir = "blame"; // one file per blamed source
constexpr std::string_view samples_file = "samples.tsv";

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

void write(const fs::path& cache_dir, std::string_view name, const std::string& text) {
    fs::create_directories(cache_dir / "history");
    edit::atomic_write(cache_dir / "history" / name, text);
}

[[noreturn]] void corrupt(const fs::path& file, std::string_view ingest) {
    throw core::ConfigError("indexer::History", file.string() + " is not ulsp's history format",
                            "rerun `ulsp " + std::string(ingest) + "` to rewrite it");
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
    return load_files(cache_dir, parts, std::nullopt);
}

History History::for_symbols(const fs::path& cache_dir, const IndexSnapshot& snap,
                             std::span<const analysis::index::Row> rows) {
    if (cache_dir.empty() || rows.empty()) {
        return {};
    }
    std::vector<std::string_view> paths;
    paths.reserve(rows.size());
    for (const auto row : rows) {
        paths.push_back(snap.symbols().path(row));
    }
    std::ranges::sort(paths);
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    return load_files(cache_dir, Part::all, std::span<const std::string_view>(paths));
}

History History::load_files(const fs::path& cache_dir, Part parts,
                            std::optional<std::span<const std::string_view>> blame_paths) {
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
    if (wants(Part::blame)) {
        const auto read_blame = [&](const fs::path& path) {
            const auto text = workspace::read_text_if_exists(path);
            if (!text) {
                return;
            }
            each_line(*text, [&](std::string_view line) {
                auto b = blame_row(line);
                if (!b) {
                    corrupt(path, "ingest-blame");
                }
                const std::string handle = b->handle;
                h.blame_[handle] = std::move(*b);
            });
        };
        if (blame_paths) {
            for (const auto path : *blame_paths) {
                read_blame(blame_path(cache_dir, path));
            }
        } else if (fs::is_directory(dir / blame_dir, ec)) {
            for (const auto& entry : fs::directory_iterator(dir / blame_dir, ec)) {
                if (entry.path().extension() == ".tsv") {
                    read_blame(entry.path());
                }
            }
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
