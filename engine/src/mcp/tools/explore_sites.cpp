#include "mcp/tools/explore_sites.hpp"

#include "engine/index/reference_sites.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <tuple>

namespace ulsp::mcp::detail {
namespace {

using indexer::IndexSnapshot;
using indexer::Row;

constexpr std::size_t sites_shown = 12;
constexpr std::size_t test_files_shown = 4;
constexpr std::size_t test_lines_shown = 4;
constexpr std::size_t callees_shown = 8;
constexpr std::size_t code_chars = 160;

struct Site {
    std::string path;
    std::uint32_t line = 0; // 1-based
    std::string caller;
    std::string code;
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
    std::string out(text.substr(0, code_chars));
    if (text.size() > code_chars) {
        out += "…";
    }
    return out;
}

std::string quoted_code(const std::string& code) {
    return code.find('`') == std::string::npos ? "`" + code + "`" : code;
}

std::string test_summary(const std::vector<Site>& tests) {
    std::map<std::string, std::vector<std::uint32_t>> by_file;
    for (const auto& s : tests) {
        by_file[s.path].push_back(s.line);
    }
    std::string out;
    std::size_t shown = 0;
    for (const auto& [path, lines] : by_file) {
        if (shown++ == test_files_shown) {
            out +=
                "- tests: +" + std::to_string(by_file.size() - test_files_shown) + " more files\n";
            break;
        }
        out += "- tests: " + path + " (line" + (lines.size() == 1 ? " " : "s ");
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

std::string call_sites(const IndexSnapshot& snap, SourceCache& sources,
                       const std::vector<Row>& rows) {
    const auto& t = snap.symbols();
    std::vector<std::pair<std::string, std::string>> names; // (name, as shown: qualified)
    for (const Row r : rows) {
        if (std::find_if(names.begin(), names.end(),
                         [&](const auto& n) { return n.first == t.name(r); }) == names.end()) {
            names.emplace_back(t.name(r), t.qualified_name(r));
        }
    }
    std::string out;
    for (const auto& [name, shown_as] : names) {
        std::set<std::pair<std::uint32_t, std::uint32_t>> seen; // (file, line)
        std::vector<Site> sites;
        std::vector<Site> tests;
        for (const Row r : rows) {
            if (t.name(r) != name) {
                continue;
            }
            for (const auto& s : indexer::reference_sites(snap, snap.row_node(r))) {
                if (s.import || !seen.insert({s.file, s.line}).second) {
                    continue;
                }
                const auto& path = snap.files()[s.file]->path;
                const indexer::NodeView caller = indexer::view(snap, s.source);
                Site site{path, s.line + 1, caller.kind == "file" ? "top level" : caller.name,
                          code_at(sources, s.file, s.line + 1)};
                (is_test_path(path) ? tests : sites).push_back(std::move(site));
            }
        }
        if (sites.empty() && tests.empty()) {
            continue;
        }
        std::sort(sites.begin(), sites.end(), [](const Site& a, const Site& b) {
            return std::tie(a.path, a.line) < std::tie(b.path, b.line);
        });
        out += "**Uses of `" + shown_as + "`** (" + std::to_string(sites.size() + tests.size()) +
               (tests.empty() ? "" : "; " + std::to_string(tests.size()) + " in tests") + ")\n\n";
        for (std::size_t i = 0; i < sites.size() && i < sites_shown; ++i) {
            const auto& s = sites[i];
            out += "- " + s.path + ":" + std::to_string(s.line) + " in `" + s.caller + "`" +
                   (s.code.empty() ? "" : ": " + quoted_code(s.code)) + "\n";
        }
        if (sites.size() > sites_shown) {
            out += "- +" + std::to_string(sites.size() - sites_shown) + " more\n";
        }
        out += test_summary(tests) + "\n";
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
            if (!analysis::graph::is_call(e.kind) || !provenance(e).empty() || e.node == node ||
                !seen.insert(e.node).second) {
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
