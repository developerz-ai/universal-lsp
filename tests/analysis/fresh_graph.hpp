// Whether a graph that was updated in place says what a graph built afresh from the same files
// says: every edge with the lines it joins, and all that each file waits for.
#ifndef ULSP_TESTS_ANALYSIS_FRESH_GRAPH_HPP
#define ULSP_TESTS_ANALYSIS_FRESH_GRAPH_HPP

#include "project.hpp"

#include <algorithm>
#include <compare>
#include <cstdint>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::test {

using Project = std::map<std::string, std::string>; // path -> text

/// A file or a definition in it by what a graph built afresh gives it too: no id is that.
struct Place {
    std::string_view path;
    std::string_view name{}; // qualified; empty for the file
    std::uint32_t line = 0;
    std::uint32_t byte = 0;

    friend auto operator<=>(const Place&, const Place&) = default;
};

/// One edge, or the parameter a keyword label names (`number`: its row).
struct Edge {
    Place from;
    std::string_view kind;
    int provenance = 0;
    std::uint32_t number = 0; // of candidates
    Place to;

    friend auto operator<=>(const Edge&, const Edge&) = default;
};

inline std::string line_of(const Place& at) {
    return std::string(at.path) + ":" + std::string(at.name) + "@" + std::to_string(at.line) + "+" +
           std::to_string(at.byte);
}

inline std::string line_of(const Edge& e) {
    return line_of(e.from) + " -" + std::string(e.kind) + "/" + std::to_string(e.provenance) + "/" +
           std::to_string(e.number) + "-> " + line_of(e.to);
}

inline std::string line_of(const std::string& line) {
    return line;
}

/// What a graph answers, sorted. Compared some hundred thousand times a run, and written out
/// only where two differ: the edges stay in columns, and borrow from their graph.
struct Answers {
    std::vector<Edge> edges;
    std::vector<std::string> lines; // one an edge as the graph's sink has it, and one a file
};

/// The references that a file takes on trust (Resolver::trusted_refs), by path: of the files that a
/// graph was restored with and has not resolved since. It has none of them, and the engine goes by
/// its own records there (indexer::ResolvedTables), as they were when they were saved.
using Kept = std::map<std::string, std::vector<std::uint32_t>>;

/// Those of the file at `path`: what a rename asks about, whoever resolved it last.
inline std::vector<std::uint32_t> trusted(const graph::CodeGraph& g, const Kept& kept,
                                          const std::string& path) {
    if (const auto at = kept.find(path); at != kept.end()) {
        return at->second;
    }
    const auto file = g.resolver().find(path);
    if (!file) {
        return {}; // a build file, or one that is gone
    }
    const auto rows = g.resolver().trusted_refs(*file);
    return {rows.begin(), rows.end()};
}

/// What is kept of each of `files` when `g` is saved, which has `before` of its own.
inline Kept kept_of(const graph::CodeGraph& g, const Project& files, const Kept& before = {}) {
    Kept out;
    for (const auto& [path, text] : files) {
        out.emplace(path, trusted(g, before, path));
    }
    return out;
}

/// What `g` answers. Not what the keyword labels of the files `kept` name, nor which of their
/// references are proven.
inline Answers answers(const graph::CodeGraph& g, const Project& files, const Kept& kept) {
    const auto& resolver = g.resolver();
    const auto place = [&](resolve::SymRef at) {
        if (at.file == resolve::kNoFile) {
            return Place{.path = "nothing"};
        }
        Place out{.path = resolver.path(at.file)};
        if (at.def != extract::kNone) {
            const auto& facts = resolver.surface(at.file);
            out.name = facts.str(facts.defs.qualified_name[at.def]);
            out.line = facts.defs.range[at.def].start_line;
            out.byte = facts.defs.name_range[at.def].bytes.begin;
        }
        return out;
    };
    Answers out{.edges = {}, .lines = g.dump_edges()};
    for (const auto& [path, text] : files) {
        const auto file = resolver.find(path);
        if (!file) {
            continue; // a build file
        }
        for (const auto& e : resolver.edges(*file)) {
            out.edges.push_back({.from = place({*file, e.from_def}),
                                 .kind = graph::to_string(e.kind),
                                 .provenance = static_cast<int>(e.provenance),
                                 .number = e.candidates,
                                 .to = place(e.to)});
        }
        for (const auto& k : resolver.keyword_targets(*file)) {
            if (kept.contains(path)) {
                break;
            }
            out.edges.push_back({.from = {.path = path, .line = k.reference},
                                 .kind = "label",
                                 .number = k.parameter,
                                 .to = place(k.callee)});
        }
        if (!kept.contains(path)) {
            for (const auto& row : resolver.proven_refs(*file)) {
                out.edges.push_back({.from = {.path = path, .line = row.reference},
                                     .kind = "means",
                                     .to = place(row.to)});
            }
        }
        for (const auto reference : trusted(g, kept, path)) {
            out.edges.push_back({.from = {.path = path, .line = reference},
                                 .kind = "trusted",
                                 .to = {.path = path}});
        }
        const auto its = resolver.resolution(*file);
        std::string line = path + " parked=" + std::to_string(its.parked) +
                           " over_cap=" + std::to_string(its.over_cap) +
                           " external=" + std::to_string(its.external);
        for (const auto& import : its.imports) {
            std::vector<std::string> targets;
            for (const auto t : import.targets) {
                targets.emplace_back(resolver.path(t));
            }
            std::ranges::sort(targets);
            line += " | import '" + import.original + "' as '" + import.implicit_binding + "'" +
                    (import.external ? " external" : "") + (import.wildcard ? " wildcard" : "") +
                    (import.declaring_only ? " declaring_only" : "") +
                    (import.perhaps ? " perhaps" : "");
            for (const auto& t : targets) {
                line += " " + t;
            }
        }
        out.lines.push_back(std::move(line));
    }
    std::ranges::sort(out.edges);
    std::ranges::sort(out.lines);
    return out;
}

/// Three of the entries of `left` that `right` has not, both sorted, each on a line after `said`.
template <class Entry>
std::string only_in(const std::vector<Entry>& left, const std::vector<Entry>& right,
                    const char* said) {
    std::vector<Entry> only;
    std::ranges::set_difference(left, right, std::back_inserter(only));
    std::string out;
    for (std::size_t i = 0; i < std::min<std::size_t>(only.size(), 3); ++i) {
        out += said + line_of(only[i]).substr(0, 300) + "\n";
    }
    return out;
}

/// What each file of `g` resolves again for, sorted: a name some file gains or loses, and
/// a stem a file that comes or goes has (no edge shows one that is missing).
inline std::vector<std::string> waits(const graph::CodeGraph& g, const Project& files) {
    std::vector<std::string> out;
    for (const auto& [path, text] : files) {
        if (const auto file = g.resolver().find(path)) {
            auto kept = g.resolver().resolution(*file);
            const auto add = [&](std::vector<std::string>& names, const std::string& said) {
                std::ranges::sort(names); // short, where the lines all begin alike
                const auto again = std::ranges::unique(names);
                names.erase(again.begin(), again.end());
                for (const auto& name : names) {
                    out.push_back(said + name);
                }
            };
            add(kept.import_stems, path + " waits for a file ");
            add(kept.consulted, path + " waits for the name ");
        }
    }
    if (!std::ranges::is_sorted(out)) { // a path with what sorts before a space in it
        std::ranges::sort(out);
    }
    return out;
}

/// How `updated` falls short of a graph built afresh from `files`: empty when it does not.
/// `kept`: of its files restored and not resolved since.
inline std::string differs(const graph::CodeGraph& updated, const Project& files, const Kept& kept,
                           ExtractedFiles& extracted) {
    graph::CodeGraph fresh{ulsp::analysis::parse::LanguageRegistry::builtin()};
    load(fresh, files, extracted);
    Kept own; // the same files
    for (const auto& [path, rows] : kept) {
        own.emplace(path, trusted(fresh, {}, path));
    }
    const auto mine = answers(updated, files, kept);
    const auto theirs = answers(fresh, files, own);
    return only_in(mine.edges, theirs.edges, "  stale   ") +
           only_in(mine.lines, theirs.lines, "  stale   ") +
           only_in(theirs.edges, mine.edges, "  missing ") +
           only_in(theirs.lines, mine.lines, "  missing ") +
           only_in(waits(fresh, files), waits(updated, files), "  missing ");
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_FRESH_GRAPH_HPP
