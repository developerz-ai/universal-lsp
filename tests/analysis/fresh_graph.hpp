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
    std::uint32_t name_end = 0;
    std::uint32_t name_line = 0;
    std::uint32_t name_end_line = 0;
    std::uint32_t name_col = 0;
    std::uint32_t name_end_col = 0;
    std::uint32_t end_line = 0;
    std::uint32_t extent_begin = 0;
    std::uint32_t extent_end = 0;
    std::uint32_t start_col = 0;
    std::uint32_t end_col = 0;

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
    const auto pos = [](unsigned line, unsigned col) {
        return std::to_string(line) + ":" + std::to_string(col);
    };
    return std::string(at.path) + ":" + std::string(at.name) + " at " +
           pos(at.name_line, at.name_col) + ".." + pos(at.name_end_line, at.name_end_col) + " [" +
           std::to_string(at.byte) + ".." + std::to_string(at.name_end) + "] extent " +
           pos(at.line, at.start_col) + ".." + pos(at.end_line, at.end_col) + " [" +
           std::to_string(at.extent_begin) + ".." + std::to_string(at.extent_end) + "]";
}

inline std::string line_of(const Edge& e) {
    return line_of(e.from) + " -" + std::string(e.kind) + "/" + std::to_string(e.provenance) + "/" +
           std::to_string(e.number) + "-> " + line_of(e.to);
}

inline std::string line_of(const std::string& line) {
    return line;
}

/// Sorted answers, including isolated definitions. The places and edges borrow from the graph
/// (and label paths from the input project), so compare them before either owner changes.
struct Answers {
    std::vector<Place> definitions;
    std::vector<Edge> edges;
    std::vector<std::string> lines; // one an edge as the graph's sink has it, and one a file
};

inline Place place_of(const resolve::Resolver& resolver, resolve::SymRef at) {
    if (at.file == resolve::kNoFile) {
        return Place{.path = "nothing"};
    }
    Place out{.path = resolver.path(at.file)};
    if (at.def != extract::kNone) {
        const auto& facts = resolver.surface(at.file);
        out.name = facts.str(facts.defs.qualified_name[at.def]);
        const auto range = facts.defs.range[at.def];
        const auto name = facts.defs.name_range[at.def];
        out.line = range.start_line;
        out.byte = name.bytes.begin;
        out.name_end = name.bytes.end;
        out.name_line = name.start_line;
        out.name_end_line = name.end_line;
        out.name_col = name.start_col;
        out.name_end_col = name.end_col;
        out.end_line = range.end_line;
        out.extent_begin = range.bytes.begin;
        out.extent_end = range.bytes.end;
        out.start_col = range.start_col;
        out.end_col = range.end_col;
    }
    return out;
}

/// What only resolving a file tells of it (indexer::ResolvedTables): the parameters that its
/// keyword labels name, what it keeps of single references, and those it takes on trust. By node,
/// as the engine has it: a definition moves, and its node stays the one it was.
struct Tables {
    struct Row {
        std::uint32_t reference = 0;
        graph::GraphId node = 0; // 0: nothing is proven
        std::uint32_t parameter = 0;
    };

    std::vector<Row> labels;
    std::vector<Row> proven;
    std::vector<std::uint32_t> trusted;
};

/// Those of the files that a graph was restored with and has not resolved since, by path. It has
/// none of them, and the engine goes by its own records there, as they were when they were saved.
using Kept = std::map<std::string, Tables>;

/// Those of the file at `path`: what a rename goes by, whoever resolved it last.
inline Tables tables_of(const graph::CodeGraph& g, const Kept& kept, const std::string& path) {
    if (const auto at = kept.find(path); at != kept.end()) {
        return at->second;
    }
    Tables out;
    const auto file = g.resolver().find(path);
    if (!file) {
        return out; // a build file, or one that is gone
    }
    const auto& nodes = g.materializer();
    for (const auto& k : g.resolver().keyword_targets(*file)) {
        out.labels.push_back(
            {.reference = k.reference, .node = nodes.node(k.callee), .parameter = k.parameter});
    }
    for (const auto& [reference, to] : g.resolver().proven_refs(*file)) {
        const bool proven = to.file != resolve::kNoFile;
        out.proven.push_back({.reference = reference, .node = proven ? nodes.node(to) : 0});
    }
    const auto trusted = g.resolver().trusted_refs(*file);
    out.trusted.assign(trusted.begin(), trusted.end());
    return out;
}

/// What is kept of each of `files` when `g` is saved, which has `before` of its own.
inline Kept kept_of(const graph::CodeGraph& g, const Project& files, const Kept& before = {}) {
    Kept out;
    for (const auto& [path, text] : files) {
        out.emplace(path, tables_of(g, before, path));
    }
    return out;
}

/// What `g` answers, and the engine by what is `kept`.
inline Answers answers(const graph::CodeGraph& g, const Project& files, const Kept& kept) {
    const auto& resolver = g.resolver();
    const auto place = [&](resolve::SymRef at) { return place_of(resolver, at); };
    Answers out{.definitions = {}, .edges = {}, .lines = g.dump_edges()};
    for (const auto& [path, text] : files) {
        const auto file = resolver.find(path);
        if (!file) {
            continue; // a build file
        }
        const auto& defs = resolver.surface(*file).defs;
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            out.definitions.push_back(place({*file, d}));
        }
        for (const auto& e : resolver.edges(*file)) {
            out.edges.push_back({.from = place({*file, e.from_def}),
                                 .kind = graph::to_string(e.kind),
                                 .provenance = static_cast<int>(e.provenance),
                                 .number = e.candidates,
                                 .to = place(e.to)});
        }
        const auto tables = tables_of(g, kept, path);
        for (const auto& row : tables.labels) {
            if (const auto callee = g.materializer().symbol_of(row.node)) { // else it names none
                out.edges.push_back({.from = {.path = path, .line = row.reference},
                                     .kind = "label",
                                     .number = row.parameter,
                                     .to = place(*callee)});
            }
        }
        for (const auto& row : tables.proven) {
            const auto to = g.materializer().symbol_of(row.node);
            out.edges.push_back({.from = {.path = path, .line = row.reference},
                                 .kind = "means",
                                 .to = to ? place(*to) : Place{.path = "nothing"}});
        }
        for (const auto reference : tables.trusted) {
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
    std::ranges::sort(out.definitions);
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
        out += said + line_of(only[i]) + "\n";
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
/// `kept`: of its files restored and not resolved since. `backwards`: the other one is built from
/// the last file to the first, which nothing may hang on.
inline std::string differs(const graph::CodeGraph& updated, const Project& files, const Kept& kept,
                           ExtractedFiles& extracted, bool backwards = false) {
    graph::CodeGraph fresh{ulsp::analysis::parse::LanguageRegistry::builtin()};
    if (backwards) {
        load_backwards(fresh, files, extracted);
    } else {
        load(fresh, files, extracted);
    }
    const auto mine = answers(updated, files, kept);
    const auto theirs = answers(fresh, files, {});
    return only_in(mine.definitions, theirs.definitions, "  stale   definition ") +
           only_in(theirs.definitions, mine.definitions, "  missing definition ") +
           only_in(mine.edges, theirs.edges, "  stale   ") +
           only_in(mine.lines, theirs.lines, "  stale   ") +
           only_in(theirs.edges, mine.edges, "  missing ") +
           only_in(theirs.lines, mine.lines, "  missing ") +
           only_in(waits(fresh, files), waits(updated, files), "  missing ");
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_FRESH_GRAPH_HPP
