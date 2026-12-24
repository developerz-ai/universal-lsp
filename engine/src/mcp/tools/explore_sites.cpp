#include "mcp/tools/explore_sites.hpp"

#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace ulsp::mcp::detail {
namespace {

using indexer::IndexSnapshot;
using indexer::Row;

constexpr std::size_t sites_shown = 12;
constexpr std::size_t test_files_shown = 4;
constexpr std::size_t test_lines_shown = 4;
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
};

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
           (caller.kind == "file" ? "top level" : caller.name) + "`" +
           (site.unread    ? " (unchecked)"
            : site.certain ? ""
                           : " (uncertain)") +
           (code.empty() ? "" : ": " + quoted_code(code)) + "\n";
}

std::string test_summary(const IndexSnapshot& snap, const std::vector<Site>& tests) {
    std::map<std::uint32_t, std::vector<std::uint32_t>> by_file; // by index: by path
    for (const auto& s : tests) {
        by_file[s.file].push_back(s.line);
    }
    std::string out;
    std::size_t shown = 0;
    for (const auto& [file, lines] : by_file) {
        if (shown++ == test_files_shown) {
            out +=
                "- tests: +" + std::to_string(by_file.size() - test_files_shown) + " more files\n";
            break;
        }
        out += "- tests: " + snap.files()[file]->path + " (line" + (lines.size() == 1 ? " " : "s ");
        for (std::size_t i = 0; i < lines.size() && i < test_lines_shown; ++i) {
            out += (i == 0 ? "" : ", ") + std::to_string(lines[i]);
        }
        if (lines.size() > test_lines_shown) {
            out += " +" + std::to_string(lines.size() - test_lines_shown);
        }
        out += ")\n";
    }
    return out;
}

} // namespace

std::string call_sites(const ToolEnv& env, SourceCache& sources, const std::vector<Row>& rows,
                       bool& cut) {
    const IndexSnapshot& snap = *env.snap;
    std::string out;
    std::set<std::uint32_t> canonical; // a C/C++ function once
    std::vector<Row> shown;
    std::vector<std::uint32_t> nodes;
    for (const Row row : rows) {
        const auto node = snap.row_node(row);
        if (canonical.insert(snap.graph().canonical(node)).second) {
            shown.push_back(row);
            nodes.push_back(node);
        }
    }
    auto scan = name_scan(env, 0);
    scan.most_parsed = indexer::beside_parses;
    auto settled = indexer::settled_sites(snap, nodes, scan, false);
    for (std::size_t n = 0; n < shown.size(); ++n) {
        const Row row = shown[n];
        const auto node = nodes[n];
        if (env.deadline.passed()) {
            cut = true;
            return out + "The deadline stopped the uses of the symbols that follow.\n\n";
        }
        const std::string shown_as(snap.symbols().qualified_name(row));
        const bool alone =
            std::ranges::count_if(rows, [&](Row other) {
                return snap.symbols().qualified_name(other) == shown_as &&
                       snap.graph().canonical(snap.row_node(other)) != snap.graph().canonical(node);
            }) == 0;
        std::set<std::pair<std::uint32_t, std::uint32_t>> seen; // (file, line)
        std::map<std::uint32_t, bool> is_test;
        std::vector<Site> sites;
        std::vector<Site> tests;
        auto uses = std::move(settled[n]);
        const auto types = indexer::types_made_by(snap, node);
        if (std::ranges::none_of(rows, [&](Row other) { // else they are the type's own uses
                return !types.empty() && snap.row_node(other) == types.front();
            })) {
            std::ranges::move(indexer::construction_sites(snap, node), std::back_inserter(uses));
        }
        std::ranges::move(indexer::alias_sites(snap, node), std::back_inserter(uses));
        for (const auto& s : uses) {
            if (s.import || !seen.insert({s.file, s.line}).second) {
                continue;
            }
            const auto [test, first] = is_test.try_emplace(s.file, false);
            if (first) {
                test->second = is_test_path(snap.files()[s.file]->path);
            }
            (test->second ? tests : sites)
                .push_back({s.file, s.line + 1, s.source, s.certain, s.unread});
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
        // Two symbols of one qualified name are told apart by where they are.
        out += "**Uses of `" + shown_as + "`**" +
               (alone ? "" : " at " + indexer::view(snap, node).path) + " (" +
               std::to_string(sites.size() + tests.size()) +
               (tests.empty() ? "" : "; " + std::to_string(tests.size()) + " in tests") +
               (guessed == 0 ? "" : "; " + std::to_string(guessed) + " uncertain") +
               (unread == 0 ? ""
                            : "; " + std::to_string(unread) +
                                  " unchecked: their files are past what `explore` reads") +
               ")\n\n";
        for (std::size_t i = 0; i < sites.size() && i < sites_shown; ++i) {
            out += site_line(snap, sources, sites[i]);
        }
        if (sites.size() > sites_shown) {
            out += "- +" + std::to_string(sites.size() - sites_shown) + " more\n";
        }
        out += test_summary(snap, tests) + "\n";
    }
    return out;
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
