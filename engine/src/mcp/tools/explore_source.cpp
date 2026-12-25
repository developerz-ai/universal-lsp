#include "mcp/tools/explore_source.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <string_view>

namespace ulsp::mcp::detail {
namespace {

using indexer::RankedSymbol;
using indexer::Row;

/// A body longer than this shows its head and its last line.
constexpr std::uint32_t max_body_lines = 60;
constexpr std::uint32_t body_head_lines = 40;

} // namespace

bool container(const analysis::index::SymbolTable& t, Row row) {
    return t.kind[row] == analysis::graph::NodeKind::module;
}

std::size_t run_chars(const render::SourceFile& src, std::uint32_t first, std::uint32_t last) {
    std::size_t n = 0;
    for (std::uint32_t l = first; l <= last && l <= src.line_count(); ++l) {
        n += std::to_string(l).size() + 2 + src.line(l).size();
    }
    return n;
}

std::vector<render::LineRun> body_runs(const analysis::index::SymbolTable& t, Row row) {
    const std::uint32_t first = t.start_line[row] + 1;
    const std::uint32_t last = t.end_line[row] + 1;
    if (last - first + 1 <= max_body_lines) {
        return {{first, last}};
    }
    return {{first, first + body_head_lines - 1}, {last, last}};
}

std::string fit_uses(const std::string& uses, std::size_t room) {
    constexpr std::string_view heading = "**Uses of ";
    constexpr std::size_t named = 3;
    if (uses.size() <= room) {
        return uses;
    }
    std::string out;
    std::string kept; // what is no section: the deadline cut them short
    std::vector<std::string> cut;
    std::string_view rest = uses;
    while (!rest.empty()) {
        const auto next = rest.find(std::string("\n\n").append(heading));
        const auto section = rest.substr(0, next == rest.npos ? next : next + 2);
        rest.remove_prefix(section.size());
        if (!section.starts_with(heading)) {
            kept += section;
            continue;
        }
        // The heading, an empty line, and a line for each place.
        const auto first = section.find('\n', section.find("\n\n") + 2);
        auto lines = section;
        while (out.size() + lines.size() + 1 > room && lines.size() > first + 1) {
            lines = lines.substr(0, lines.rfind('\n', lines.size() - 2) + 1);
        }
        if (lines.size() + 1 < section.size()) { // more than the empty line at its end
            const auto name = section.substr(heading.size());
            cut.emplace_back(name.substr(0, name.find("**")));
        }
        if (out.size() + lines.size() + 1 <= room) {
            out.append(lines).append(lines.ends_with("\n\n") ? "" : "\n");
        }
    }
    for (std::size_t i = 0; i < cut.size() && i < named; ++i) {
        out += (i == 0 ? "The budget cuts the uses of " : ", ") + cut[i];
    }
    if (cut.size() > named) {
        out += " +" + std::to_string(cut.size() - named) + " more";
    }
    return out + (cut.empty() ? "" : ": `relations` lists them.\n\n") + kept;
}

std::string fit_lines(const std::string& text, std::size_t room) {
    if (text.size() <= room) {
        return text;
    }
    const auto end = room < 2 ? text.npos : text.rfind('\n', room - 2);
    return end == text.npos ? std::string() : text.substr(0, end + 1) + "\n";
}

std::vector<FileGroup> files_of(const indexer::IndexSnapshot& snap,
                                const std::vector<RankedSymbol>& ranked) {
    std::map<std::uint32_t, FileGroup> groups;
    for (std::size_t i = 0; i < ranked.size(); ++i) {
        const auto file = snap.row_file(ranked[i].row);
        auto& g = groups[file];
        g.file = file;
        g.best = std::max(g.best, ranked[i].score);
        g.sum += ranked[i].score;
        g.code = g.code || (ranked[i].named && !ranked[i].beside);
        g.symbols.push_back(i);
    }
    std::vector<FileGroup> files;
    files.reserve(groups.size());
    for (auto& [file, g] : groups) {
        files.push_back(std::move(g));
    }
    std::ranges::stable_sort(files, [](const FileGroup& a, const FileGroup& b) {
        return a.code != b.code ? a.code : a.best != b.best ? a.best > b.best : a.sum > b.sum;
    });
    return files;
}

SourceChoice::SourceChoice(const ToolEnv& env, const indexer::ExploreRanking& ranking,
                           std::vector<FileGroup> files, const std::set<std::size_t>& focus)
    : files_(std::move(files)), focused_(!focus.empty()),
      neighbours_(ranking.question || !ranking.unmatched.empty()), shown_(files_.size()) {
    const auto& t = env.snap->symbols();
    const bool code_named = std::ranges::any_of(files_, &FileGroup::code);
    sources_.reserve(files_.size());
    constexpr std::size_t file_frame = 64; // **`path`** — name(kind), fences, line ends
    for (std::size_t s = 0; s < files_.size(); ++s) {
        std::size_t named = 0;
        sources_.push_back(render::SourceFile::read(env.root, *env.snap->files()[files_[s].file]));
        for (const std::size_t i : files_[s].symbols) {
            const RankedSymbol& symbol = ranking.symbols[i];
            if (container(t, symbol.row)) {
                continue;
            }
            std::size_t chars = 0;
            if (sources_.back().state() == render::SourceFile::State::fresh) {
                for (const auto& run : body_runs(t, symbol.row)) {
                    chars += run_chars(sources_.back(), run.first, run.last);
                }
            }
            Pool& pool = focused_ && !focus.contains(i) ? walked_
                         : code_named && symbol.beside  ? beside_
                                                        : named_;
            pool.candidates.push_back({symbol.score, chars});
            pool.owner.emplace_back(s, i);
            named += &pool == &walked_ ? 0 : chars + t.qualified_name(symbol.row).size() + 12;
        }
        wanted_ +=
            named == 0 ? 0 : named + env.snap->files()[files_[s].file]->path.size() + file_frame;
    }
}

std::size_t SourceChoice::left(std::size_t budget) const noexcept {
    return budget > filled_ ? budget - filled_ : 0;
}

void SourceChoice::take(const Pool& pool, const std::vector<std::size_t>& chosen) {
    for (const std::size_t c : chosen) {
        if (pool.candidates[c].chars != 0) {
            const auto& [file, rank] = pool.owner[c];
            shown_[file].push_back(rank);
            shown_rank_.insert(rank);
            filled_ += pool.candidates[c].chars;
        }
    }
}

void SourceChoice::fill(std::size_t budget) {
    take(named_, focused_ ? render::best_fill(named_.candidates, budget)
                          : render::greedy_fill(named_.candidates, budget));
    take(beside_, render::greedy_fill(beside_.candidates, left(budget)));
    if (focused_ && neighbours_) {
        take(walked_, render::greedy_fill(walked_.candidates, std::min(left(budget), budget / 4)));
    }
}

} // namespace ulsp::mcp::detail
