// What the routes of a project serve, one line each, for the route tests.
#ifndef ULSP_TESTS_ANALYSIS_ROUTES_SERVED_HPP
#define ULSP_TESTS_ANALYSIS_ROUTES_SERVED_HPP

#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "project.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace ulsp::analysis::test {

using Files = std::map<std::string, std::string>;

/// `file:qualified.name`, as the edge dumps write a definition.
inline std::string describe(const graph::CodeGraph& g, graph::GraphId node) {
    const auto ref = g.materializer().symbol_of(node);
    if (!ref) {
        return "?" + std::to_string(node);
    }
    std::string out(g.resolver().path(ref->file));
    if (ref->def != extract::kNone) {
        const auto& facts = g.resolver().surface(ref->file);
        out += ':';
        out += facts.str(facts.defs.qualified_name[ref->def]);
    }
    return out;
}

/// The edges out of each route, as `GET /users -> file:target`, ` ~ ` for a
/// heuristic one and ` ? ` for a candidate; a route with none alone. Each route
/// is a line of its own: one whose name another route has too is followed by
/// where it is written, `GET /x @a.ts:3`, so which of them an edge leaves shows.
inline std::string served(const Files& files) {
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), kFixtureRoot);
    load(g, files);

    struct Route {
        std::string name;
        std::string file;
        std::uint32_t line = 0;
        std::string to;
    };

    std::vector<Route> routes;
    std::map<std::string, int> named;
    for (const auto& [path, text] : files) {
        const auto id = g.resolver().find(path);
        if (!id) {
            continue;
        }
        const auto& facts = g.resolver().surface(*id);
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            if (facts.defs.kind[d] != extract::DefKind::route) {
                continue;
            }
            const auto node = g.materializer().node({*id, d});
            std::vector<std::pair<std::string, std::string>> edges; // dump order, rendered
            for (const auto e : g.sink().incident_edges(node)) {
                const auto ends = g.sink().edge(e);
                const auto kind = std::string(graph::to_string(ends.kind));
                if (ends.from != node || !kind.starts_with("calls")) {
                    continue;
                }
                const bool candidate = kind != "calls";
                const bool heuristic = ends.provenance == graph::Provenance::heuristic;
                const auto target = describe(g, ends.to);
                edges.emplace_back(kind + std::string(graph::to_string(ends.provenance)) + target,
                                   std::string(candidate   ? " ? "
                                               : heuristic ? " ~ "
                                                           : " -> ") +
                                       target);
            }
            std::ranges::sort(edges);
            std::string to;
            for (const auto& [order, edge] : edges) {
                to += edge;
            }
            const auto name = std::string(facts.str(facts.defs.name[d]));
            ++named[name];
            routes.push_back({name, path, facts.defs.range[d].start_line + 1, std::move(to)});
        }
    }
    std::ranges::sort(routes, {}, [](const Route& r) { return std::tie(r.name, r.file, r.line); });
    std::string out;
    for (const auto& r : routes) {
        out += r.name;
        if (named[r.name] > 1) {
            out += " @" + r.file + ":" + std::to_string(r.line);
        }
        out += r.to + "\n";
    }
    return out;
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_ROUTES_SERVED_HPP
