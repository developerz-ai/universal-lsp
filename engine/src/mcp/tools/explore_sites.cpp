#include "mcp/tools/explore_sites.hpp"

#include "analysis/index/beside_code.hpp"
#include "engine/core/count.hpp"
#include "engine/core/helpers.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/render/uses.hpp"
#include "mcp/tools/explore_source.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <tuple>
#include <utility>

namespace ulsp::mcp::detail {
namespace {

using indexer::IndexSnapshot;
using indexer::Row;

/// The places of an answer have their line of code while that is no longer than this: about what
/// the text search costs that it saves. Longer ones are a line for each file, all of it: a list
/// that ends in "+8 more" sends whoever reads it to that search, for all of it again.
constexpr std::size_t code_total = 5000;
/// Of a section, about what its first and last line take.
constexpr std::size_t frame = 200;
/// A hub is used in thousands of files.
constexpr std::size_t files_shown = 40;
constexpr std::size_t lines_shown = 40;
/// Unexplained uses named, and looked for.
constexpr std::size_t unexplained_shown = 6;
constexpr std::size_t unexplained_wanted = 50;
constexpr std::size_t callees_shown = 8;
constexpr std::size_t code_chars = 160;

/// Where a symbol is used. A hub has tens of thousands: what is said of a site is made for
/// those that are shown.
struct Site {
    std::uint32_t file = 0;
    std::uint32_t line = 0; // 1-based
    std::uint32_t source = 0;
    bool certain = true;
    bool unread = false;
    std::uint32_t fits = 0;  // how many definitions a guess may mean; 0: not known
    std::uint32_t begin = 0; // the byte that the name begins at
};

/// `, 1 of 3 fits`; "" where it is not known.
std::string among(std::uint32_t fits) {
    return fits == 0   ? ""
           : fits == 1 ? ", the only fit"
                       : ", 1 of " + std::to_string(fits) + " fits";
}

/// ` (uncertain, 1 of 3 fits)`: why the site is no proven use; "" of one that is.
std::string doubt(const Site& site) {
    if (site.unread) {
        return " (unchecked)";
    }
    return site.certain ? "" : " (uncertain" + among(site.fits) + ")";
}

/// `Site::fits` of most of the guesses in both lists, where there are many: the heading has it for
/// them, and a line says only another.
struct UsualFits {
    std::uint32_t fits = 0; // 0: each says it of its own
    bool each = false;      // all of them have it
};

UsualFits usual_fits(std::span<const Site> sites, std::span<const Site> tests) {
    constexpr std::size_t many = 4;
    std::map<std::uint32_t, std::size_t> having;
    std::size_t guesses = 0;
    for (const auto list : {sites, tests}) {
        for (const Site& site : list) {
            if (!site.certain && !site.unread) {
                ++having[site.fits];
                ++guesses;
            }
        }
    }
    if (guesses < many) {
        return {};
    }
    const auto most =
        std::ranges::max_element(having, {}, &std::pair<const std::uint32_t, std::size_t>::second);
    return most->second * 4 < guesses * 3 ? UsualFits{}
                                          : UsualFits{most->first, most->second == guesses};
}

/// The site's line as a grep shows it: indentation dropped, long lines cut.
std::string code_at(SourceCache& sources, std::uint32_t file, std::uint32_t line) {
    const auto& src = sources.get(file);
    if (src.state() != render::SourceFile::State::fresh || line > src.line_count()) {
        return {}; // drifted: its line numbers are not the index's
    }
    std::string_view text = src.line(line);
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    const auto shown = core::utf8::head(text, code_chars);
    std::string out = core::one_line(std::string(shown));
    if (shown.size() < text.size()) {
        out += "…";
    }
    return out;
}

std::string quoted_code(const std::string& code) {
    return code.find('`') == std::string::npos ? "`" + code + "`" : code;
}

std::string site_line(const IndexSnapshot& snap, SourceCache& sources, const Site& site) {
    const indexer::NodeView caller = indexer::view(snap, site.source);
    const std::string code = code_at(sources, site.file, site.line);
    return "- " + snap.files()[site.file]->path + ":" + std::to_string(site.line) + " in `" +
           (caller.kind == "file" ? "top level" : caller.name) + "`" + doubt(site) +
           (code.empty() ? "" : ": " + quoted_code(code)) + "\n";
}

/// A line with its code for each of `sites`; nullopt where that is longer than `most`.
std::optional<std::string> code_lines(const IndexSnapshot& snap, SourceCache& sources,
                                      const std::vector<Site>& sites, std::size_t most) {
    constexpr std::size_t shortest = 20; // no line is shorter: a hub's are not made to be counted
    if (sites.size() * shortest > most) {
        return std::nullopt;
    }
    std::string out;
    for (const Site& site : sites) {
        out += site_line(snap, sources, site);
        if (out.size() > most) {
            return std::nullopt;
        }
    }
    return out;
}

/// `- lib/a.rb:3,17,40`: a line for each file, and for each doubt in it. What it has no room for
/// is taken off `listed`.
std::string file_lines(const IndexSnapshot& snap, const std::vector<Site>& sites,
                       std::string_view label, std::size_t& listed) {
    std::map<std::pair<std::uint32_t, std::string>, std::vector<std::uint32_t>> files;
    for (const Site& site : sites) { // files are in the order of their paths
        files[{site.file, doubt(site)}].push_back(site.line);
    }
    std::string out;
    std::size_t lines = 0;
    for (const auto& [file, at] : files) {
        if (lines++ >= files_shown) {
            listed -= at.size();
            continue;
        }
        out.append("- ").append(label) += snap.files()[file.first]->path;
        for (std::size_t i = 0; i < at.size() && i < lines_shown; ++i) {
            out += (i == 0 ? ":" : ",") + std::to_string(at[i]);
        }
        if (at.size() > lines_shown) {
            out += " +" + std::to_string(at.size() - lines_shown);
            listed -= at.size() - lines_shown;
        }
        out += file.second + "\n";
    }
    return out;
}

/// The guesses that a section has listed. One that may mean several of the symbols asked about
/// would stand in the section of each. By the name that is written: `x.open() + y.shut()` is a line
/// with a guess for each, and neither is one of the other.
class ListedGuesses {
public:
    /// Takes those that a section before has off the lists: how many, by the section. A few are
    /// listed again, for the line that names the other symbol is as long.
    std::map<std::size_t, std::size_t> taken_off(std::vector<Site>& sites,
                                                 std::vector<Site>& tests) const {
        std::map<std::size_t, std::size_t> out;
        if (section_.empty()) {
            return out;
        }
        for (const auto* list : {&sites, &tests}) {
            for (const Site& site : *list) {
                if (const auto section = section_of(site)) {
                    ++out[*section];
                }
            }
        }
        std::erase_if(out, [](const auto& each) { return each.second < few; });
        for (auto* list : {&sites, &tests}) {
            std::erase_if(*list, [&](const Site& site) {
                const auto section = section_of(site);
                return section && out.contains(*section);
            });
        }
        return out;
    }

    void add(std::size_t section, std::span<const Site> sites) {
        for (const Site& site : sites) {
            if (is_guess(site)) {
                section_.try_emplace({site.file, site.begin}, section);
            }
        }
    }

private:
    static constexpr std::size_t few = 3;

    static bool is_guess(const Site& site) { return !site.certain && !site.unread; }

    std::optional<std::size_t> section_of(const Site& site) const {
        const auto at = is_guess(site) ? section_.find({site.file, site.begin}) : section_.end();
        return at == section_.end() ? std::nullopt : std::optional(at->second);
    }

    std::map<std::pair<std::uint32_t, std::uint32_t>, std::size_t> section_; // by file and byte
};

/// The last line of a list: whether it is all of them, and what else may be one.
std::string how_whole(const IndexSnapshot& snap, std::size_t listed, std::size_t total,
                      const indexer::NameUses& uses, AsAbove& said) {
    const std::string all = std::to_string(total);
    // "All" beside uses nobody explains would be read as all there are.
    const std::string known = uses.none() && uses.complete ? "" : " known";
    return (listed < total ? "- " + std::to_string(listed) + " of " + all +
                                 " listed: `relations` with direction references has the rest"
            : total == 1 ? "- that is the only one" + known
                         : "- that is all " + all + known) +
           "; unexplained: " + said(render::unexplained(snap, uses, unexplained_shown)) + "\n";
}

} // namespace

void read_users(const ToolEnv& env, const std::vector<Row>& rows) {
    const IndexSnapshot& snap = *env.snap;
    std::set<std::uint32_t> files;
    for (const auto& symbol : symbols_of(snap, rows)) {
        for (const auto node : symbol.nodes) {
            for (const auto& e : snap.graph().entity_in(node)) {
                const auto file = snap.graph().ref(e.node).file;
                if (indexer::is_dependency(e.kind) && !snap.files()[file]->is_config()) {
                    files.insert(file);
                }
            }
        }
    }
    const std::vector<std::uint32_t> each(files.begin(), files.end());
    core::Helpers helpers(std::min(env.threads_to_use(), each.size()));
    helpers.each(each.size(),
                 [&](std::size_t i) { (void)snap.files()[each[i]]->extracted->facts(); });
}

std::string call_sites(const ToolEnv& env, SourceCache& sources, const std::vector<Row>& rows,
                       std::size_t room, std::atomic<bool>& cut) {
    const IndexSnapshot& snap = *env.snap;
    std::string out;
    std::set<std::uint32_t> canonical; // a C/C++ function once
    auto shown = symbols_of(snap, rows);
    std::erase_if(shown, [&](const RankedOne& symbol) {
        return !canonical.insert(snap.graph().canonical(symbol.nodes.front())).second;
    });
    std::vector<std::uint32_t> fronts; // of each: a scan knows the other places
    std::vector<std::uint32_t> nodes;  // of all of them, and for each its symbol's
    std::vector<indexer::SymbolNodes> together;
    for (const auto& symbol : shown) {
        fronts.push_back(symbol.nodes.front());
        nodes.insert(nodes.end(), symbol.nodes.begin(), symbol.nodes.end());
        together.resize(nodes.size(), symbol.nodes);
    }
    // Whole and short beats cut: past this the lines are without their code.
    const std::size_t frames = frame * shown.size();
    const std::size_t code_room = std::min(code_total, room - std::min(room, frames)) /
                                  std::max(shown.size(), std::size_t{1});
    auto scan = name_scan_step(env, unexplained_wanted, cut);
    scan.most_parsed = indexer::named_parses;
    auto settled = indexer::settled_sites(snap, nodes, scan, false, together);
    const auto unexplained = indexer::unexplained_uses(snap, fronts, scan);
    AsAbove said;
    ListedGuesses above;
    std::vector<std::string> headed; // the symbol of each section, as its heading has it
    std::size_t at = 0;              // in `nodes`
    for (std::size_t n = 0; n < shown.size(); ++n) {
        const Row row = shown[n].row;
        const std::string shown_as(snap.symbols().qualified_name(row));
        const bool alone = std::ranges::count_if(shown, [&](const RankedOne& other) {
                               return snap.symbols().qualified_name(other.row) == shown_as;
                           }) == 1;
        std::map<std::uint32_t, std::uint32_t> fits;            // by who guesses
        std::set<std::pair<std::uint32_t, std::uint32_t>> seen; // (file, line)
        std::map<std::uint32_t, bool> is_test;
        std::vector<Site> sites;
        std::vector<Site> tests;
        std::vector<indexer::ReferenceSite> uses;
        for (const auto node : shown[n].nodes) {
            for (const auto& e : snap.graph().entity_in(node)) {
                fits.try_emplace(e.node, e.candidates);
            }
            std::ranges::move(settled[at++], std::back_inserter(uses));
            const auto types = indexer::types_made_by(snap, node);
            if (std::ranges::none_of(rows, [&](Row other) { // else they are the type's own uses
                    return !types.empty() && snap.row_node(other) == types.front();
                })) {
                std::ranges::move(indexer::construction_sites(snap, node),
                                  std::back_inserter(uses));
            }
            std::ranges::move(indexer::alias_sites(snap, node), std::back_inserter(uses));
        }
        if (shown[n].nodes.size() > 1) { // what is certain of one place is of them all
            std::ranges::stable_partition(uses, &indexer::ReferenceSite::certain);
        }
        for (const auto& s : uses) {
            if (s.import || !seen.insert({s.file, s.line}).second) {
                continue;
            }
            const auto [test, first] = is_test.try_emplace(s.file, false);
            if (first) {
                test->second = is_test_path(snap.files()[s.file]->path);
            }
            (test->second ? tests : sites)
                .push_back({s.file, s.line + 1, s.source, s.certain, s.unread,
                            fits.contains(s.source) ? fits.at(s.source) : 0, s.begin});
        }
        if (sites.empty() && tests.empty()) {
            continue;
        }
        // Files are in the order of their paths; no guess takes a proven use's room.
        std::ranges::sort(sites, {},
                          [](const Site& s) { return std::tuple(!s.certain, s.file, s.line); });
        std::ranges::sort(tests, {}, [](const Site& s) { return std::pair(s.file, s.line); });
        const auto counted = [&](auto is) {
            return std::ranges::count_if(sites, is) + std::ranges::count_if(tests, is);
        };
        const auto unread = counted([](const Site& s) { return s.unread; });
        const auto guessed = counted([](const Site& s) { return !s.certain && !s.unread; });
        const auto usual = usual_fits(sites, tests);
        const std::size_t total = sites.size() + tests.size();
        const std::size_t in_tests = tests.size();
        const auto under = above.taken_off(sites, tests);
        for (auto* list : {&sites, &tests}) {
            for (Site& s : *list) {
                s.fits = s.fits == usual.fits ? 0 : s.fits;
            }
        }
        // Two symbols of one qualified name are told apart by where they are.
        const std::string place = alone ? "" : " at " + indexer::view(snap, fronts[n]).path;
        out.append("**Uses of `").append(shown_as).append("`**").append(place);
        out += " (" + std::to_string(total) +
               (in_tests == 0 ? "" : "; " + std::to_string(in_tests) + " in tests") +
               (guessed == 0 ? ""
                             : "; " + std::to_string(guessed) + " uncertain" +
                                   (usual.fits == 0 ? ""
                                                    : (usual.each ? ", each" : ", most") +
                                                          among(usual.fits).substr(1))) +
               (unread == 0 ? ""
                            : "; " + std::to_string(unread) +
                                  " unchecked: their files are past what `explore` reads") +
               ")\n\n";
        std::size_t listed = total;
        const auto code = code_lines(snap, sources, sites, code_room);
        out += code ? *code : file_lines(snap, sites, "", listed);
        out += file_lines(snap, tests, "tests: ", listed);
        for (const auto& [section, guesses] : under) {
            out += "- " + std::to_string(guesses) + " of the uncertain uses of ";
            out.append(headed[section]).append(": each may mean this one too\n");
        }
        out += how_whole(snap, listed, total, unexplained[n], said) + "\n";
        if (listed == total) { // else some of them stand nowhere
            above.add(headed.size(), sites);
            above.add(headed.size(), tests);
        }
        headed.push_back(std::string("`").append(shown_as).append("`").append(place));
    }
    return out;
}

std::string namesakes(const IndexSnapshot& snap, const std::vector<Row>& rows) {
    constexpr std::size_t places_shown = 3;
    const auto& t = snap.symbols();
    std::set<std::uint32_t> told;
    std::set<std::string_view> whole; // a module opened in five files is one, not five
    for (const Row row : rows) {
        told.insert(snap.graph().canonical(snap.row_node(row)));
        whole.insert(t.qualified_name(row));
    }
    std::string out;
    std::set<std::string_view> names;
    for (const Row row : rows) {
        const auto name = t.name(row);
        if (!names.insert(name).second) {
            continue;
        }
        std::vector<std::pair<std::uint32_t, std::uint32_t>> others; // (file, line): by path
        for (const Row other : snap.exact(name)) {
            if (t.name(other) == name && t.language(other) == t.language(row) &&
                !analysis::index::beside_code(t, other) &&
                !whole.contains(t.qualified_name(other)) &&
                told.insert(snap.graph().canonical(snap.row_node(other))).second) {
                others.emplace_back(snap.row_file(other), t.start_line[other] + 1);
            }
        }
        if (others.empty()) {
            continue;
        }
        std::ranges::sort(others);
        out += core::counted(others.size(), "other definition") + " of `" + std::string(name) +
               "`, whose uses are not above: ";
        for (std::size_t i = 0; i < others.size() && i < places_shown; ++i) {
            out += (i == 0 ? "" : ", ") + snap.files()[others[i].first]->path + ":" +
                   std::to_string(others[i].second);
        }
        out += others.size() > places_shown
                   ? " +" + std::to_string(others.size() - places_shown) + " more\n"
                   : "\n";
    }
    return out.empty() ? out : out + "\n";
}

std::string callees(const IndexSnapshot& snap, const std::vector<Row>& rows) {
    std::string out;
    std::set<std::string> lines;
    for (const Row r : rows) {
        const auto node = snap.row_node(r);
        std::vector<std::string> called;
        std::set<std::uint32_t> seen;
        for (const auto& e : snap.graph().entity_out(node)) {
            if (!analysis::graph::is_call(e.kind) || !render::provenance(e).empty() ||
                e.node == node || !seen.insert(e.node).second) {
                continue;
            }
            const indexer::NodeView v = indexer::view(snap, e.node);
            called.push_back("`" + v.name + "` " + v.path + ":" + std::to_string(v.line));
        }
        if (called.empty()) {
            continue;
        }
        std::string line = "`" + std::string(snap.symbols().qualified_name(r)) + "` calls ";
        for (std::size_t i = 0; i < called.size() && i < callees_shown; ++i) {
            line += (i == 0 ? "" : ", ") + called[i];
        }
        if (called.size() > callees_shown) {
            line += " +" + std::to_string(called.size() - callees_shown) + " more";
        }
        if (lines.insert(line).second) {
            out += line + "\n";
        }
    }
    return out.empty() ? out : out + "\n";
}

} // namespace ulsp::mcp::detail
