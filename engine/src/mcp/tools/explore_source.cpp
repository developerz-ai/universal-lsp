#include "mcp/tools/explore_source.hpp"

#include "index/explore_walk.hpp"

#include <algorithm>
#include <map>
#include <ranges>
#include <set>
#include <string>
#include <string_view>

namespace ulsp::mcp::detail {
namespace {

using indexer::RankedSymbol;
using indexer::Row;

/// What a body of more than indexer::whole_body_lines shows: its head and its last line, or where
/// the query's words are in it, with some lines around each.
constexpr std::uint32_t body_head_lines = 40;
constexpr std::uint32_t head_before_words = 12;
constexpr std::uint32_t lines_around_words = 6;

/// One "**Uses of `name`** (N; ...)" of call_sites.
struct UseSection {
    std::string_view name;    // as the heading has it, in its backticks
    std::string_view place;   // ` at a.py`, of one of two that are called so; else ""
    std::string_view heading; // with the empty line after it
    std::vector<std::string_view> places;
    std::string_view whole; // what the list ends with: that it is all, and what no edge explains
    std::string cut;        // the same of a list that is not
};

/// `whole`, of a list of which some was left out: "- that is all 20; unexplained: none" is not
/// so any more, but what it says of the unexplained is.
std::string cut_line(std::string_view heading, std::string_view whole) {
    const auto count = heading.rfind(" (") + 2;
    const auto unexplained = whole.find("; unexplained: ");
    return "- cut to the budget: `relations` with direction references has all " +
           std::string(
               heading.substr(count, heading.find_first_not_of("0123456789", count) - count)) +
           (unexplained == whole.npos ? "\n" : std::string(whole.substr(unexplained)));
}

/// The symbol whose section has the places that `line` is for: `- 4 of the uncertain uses of `x` at
/// a.py: each may mean this one too`. "" for a line that has its place itself.
std::string_view listed_with(std::string_view line) {
    constexpr std::string_view of = " of the uncertain uses of ";
    constexpr std::string_view end = ": each may mean this one too\n";
    const auto digits = line.find_first_not_of("0123456789", 2);
    if (!line.starts_with("- ") || !line.ends_with(end) || digits == line.npos ||
        !line.substr(digits).starts_with(of)) {
        return {};
    }
    line.remove_suffix(end.size());
    return line.substr(digits + of.size());
}

std::vector<UseSection> sections_of(std::string_view uses) {
    constexpr std::string_view opens = "**Uses of ";
    std::vector<UseSection> out;
    while (!uses.empty()) {
        const auto next = uses.find("\n\n", uses.find("\n\n") + 2);
        const auto text = uses.substr(0, next == uses.npos ? next : next + 1);
        uses.remove_prefix(std::min(uses.size(), text.size() + 1));
        UseSection section;
        section.heading = text.substr(0, text.find("\n\n") + 2);
        // To the backtick that closes it: an operator may be called `**` itself.
        section.name = text.substr(opens.size(), text.find("`**", opens.size()) + 1 - opens.size());
        const auto behind = section.heading.substr(opens.size() + section.name.size() + 2);
        section.place = behind.substr(0, behind.rfind(" ("));
        for (auto lines = text.substr(section.heading.size()); !lines.empty();) {
            const auto line = lines.substr(0, lines.find('\n') + 1);
            lines.remove_prefix(line.size());
            const bool last = lines.empty() && (line.starts_with("- that is ") ||
                                                line.find(" listed: `relations`") != line.npos);
            (last ? section.whole : section.places.emplace_back()) = line;
        }
        section.cut = cut_line(section.heading, section.whole);
        out.push_back(std::move(section));
    }
    return out;
}

} // namespace

std::vector<RankedOne> symbols_of(const indexer::IndexSnapshot& snap,
                                  const std::vector<Row>& rows) {
    std::vector<RankedOne> out;
    std::set<Row> placed;
    for (const Row row : rows) {
        if (placed.contains(row)) {
            continue;
        }
        const auto places = indexer::whole_symbol(snap, {row});
        placed.insert(places.begin(), places.end());
        out.push_back({row, indexer::nodes_of(snap, places)});
    }
    return out;
}

std::size_t run_chars(const render::SourceFile& src, std::uint32_t first, std::uint32_t last) {
    std::size_t n = 0;
    for (std::uint32_t l = first; l <= last && l <= src.line_count(); ++l) {
        n += std::to_string(l).size() + 2 + src.line(l).size();
    }
    return n;
}

std::vector<render::LineRun> body_runs(const analysis::index::SymbolTable& t,
                                       const RankedSymbol& symbol) {
    const std::uint32_t first = t.start_line[symbol.row] + 1;
    const std::uint32_t last = t.end_line[symbol.row] + 1;
    if (last - first + 1 <= indexer::whole_body_lines) {
        return {{first, last}};
    }
    const auto past_the_head = [&](std::uint32_t line) {
        return line >= first + body_head_lines && line < last;
    };
    if (std::ranges::none_of(symbol.lines, past_the_head)) {
        return {{first, first + body_head_lines - 1}, {last, last}};
    }
    std::vector<render::LineRun> out{{first, first + head_before_words - 1}, {last, last}};
    for (const auto line : symbol.lines) {
        if (line >= first && line <= last) { // else it is in the comment over the definition
            out.push_back({std::max(first, line - std::min(line, lines_around_words)),
                           std::min(last, line + lines_around_words)});
        }
    }
    return render::merge_runs(std::move(out));
}

namespace {

/// `line` of the blast radius without the last of its parts, where it is longer than `room`: who
/// uses the symbol and its handle are kept.
std::string shortened(std::string_view line, std::size_t room) {
    constexpr std::size_t enough = 300;
    const auto handle = line.rfind("  #");
    const auto users = line.find(" — ");
    if (line.size() <= std::max(room, enough) || handle == line.npos || users == line.npos) {
        return std::string(line);
    }
    auto end = line.rfind("; ", std::max(room, enough));
    if (end == line.npos || end < users) {
        end = line.find("; ", users);
    }
    return end >= handle
               ? std::string(line)
               : std::string(line.substr(0, end)) + "; cut to the budget: `impact` has the rest" +
                     std::string(line.substr(handle));
}

} // namespace

std::string fit_blast(const std::string& blast, std::size_t room) {
    if (blast.size() <= room) {
        return blast;
    }
    const auto first = blast.find("\n- ");
    const std::size_t begin = first == blast.npos ? blast.size() : first + 1;
    std::size_t end = first == blast.npos ? blast.size() : blast.find('\n', begin) + 1;
    const auto leading =
        blast.substr(0, begin) + shortened(std::string_view(blast).substr(begin, end - begin),
                                           room > begin ? room - begin : 0);
    const auto leading_end = end;
    while (end < blast.size()) {
        const auto next = blast.find('\n', end) + 1;
        if (next == 0 || next > room) {
            break;
        }
        end = next;
    }
    const auto left =
        std::count(blast.begin() + static_cast<std::ptrdiff_t>(end), blast.end(), '\n');
    return leading + blast.substr(leading_end, end - leading_end) +
           (left == 0 ? "" : "- +" + std::to_string(left) + " more\n");
}

std::string fit_uses(const std::string& uses, std::size_t room) {
    constexpr std::size_t named = 3;
    if (uses.size() <= room) {
        return uses;
    }
    const auto sections = sections_of(uses);
    // Later sections take half of the room at most from the first one's places.
    std::size_t frames = 0;
    std::size_t framed = 0;
    for (const UseSection& section : sections) {
        const std::size_t frame =
            section.heading.size() + std::max(section.whole.size(), section.cut.size()) + 1;
        if (framed != 0 && frames + frame > room / 2) {
            break;
        }
        frames += frame;
        ++framed;
    }
    std::size_t spare = room > frames ? room - frames : 0;
    std::string out;
    std::set<std::string> cut; // the symbols of which not every place is here
    const auto has_all = [&](std::string_view line) {
        return !cut.contains(std::string(listed_with(line)));
    };
    for (const UseSection& section : sections | std::views::take(framed)) {
        out += section.heading;
        std::size_t listed = 0;
        for (; listed < section.places.size() && section.places[listed].size() <= spare; ++listed) {
            out += section.places[listed];
            spare -= section.places[listed].size();
        }
        // A place that another section is said to list, and that was cut there, is nowhere.
        const bool whole =
            listed == section.places.size() && std::ranges::all_of(section.places, has_all);
        out.append(whole ? section.whole : section.cut).append("\n");
        if (!whole) {
            cut.insert(std::string(section.name).append(section.place));
        }
    }
    for (std::size_t i = framed; i < sections.size() && i < framed + named; ++i) {
        out += i == framed ? "The budget leaves out the uses of " : ", ";
        out += sections[i].name;
    }
    if (sections.size() > framed + named) {
        out += " +" + std::to_string(sections.size() - framed - named) + " more";
    }
    return out + (sections.size() > framed ? ": `relations` has them.\n\n" : "");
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
            if (indexer::container(t, symbol.row)) {
                continue;
            }
            std::size_t chars = 0;
            if (sources_.back().state() == render::SourceFile::State::fresh) {
                for (const auto& run : body_runs(t, symbol)) {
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
