// What the routes of a project serve, one line each, for the route tests.
#ifndef ULSP_TESTS_ANALYSIS_ROUTES_SERVED_HPP
#define ULSP_TESTS_ANALYSIS_ROUTES_SERVED_HPP

#include "analysis/extract/vocabulary.hpp"
#include "project.hpp"

#include <map>
#include <string>

namespace ulsp::analysis::test {

using Files = std::map<std::string, std::string>;

inline const std::string& methods() {
    static const std::string all = " GET POST PUT PATCH DELETE ANY GET|POST PATCH|PUT PUT|PATCH ";
    return all;
}

/// The edges out of routes, as `GET /users -> file:target`, ` ~ ` for a
/// heuristic one and ` ? ` for a candidate; a route with none alone.
inline std::string served(const Files& files) {
    graph::CodeGraph g(kFixtureRoot);
    load(g, files);
    std::map<std::string, std::string> routes; // of every file: name -> its edges
    for (const auto& [path, text] : files) {
        const auto id = g.resolver().find(path);
        if (!id) {
            continue;
        }
        const auto& facts = g.resolver().surface(*id);
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            if (facts.defs.kind[d] == extract::DefKind::route) {
                routes.emplace(std::string(facts.str(facts.defs.name[d])), "");
            }
        }
    }
    for (const auto& line : g.dump_edges()) {
        const auto kind = line.find(" -calls");
        const auto from = line.find(':');
        if (kind == std::string::npos || from > kind) {
            continue;
        }
        const auto name = line.substr(from + 1, kind - from - 1);
        const auto method = name.substr(0, name.find(' '));
        if (methods().find(" " + method + " ") == std::string::npos) {
            continue;
        }
        const bool candidate = line.find("calls_candidate") != std::string::npos;
        const bool heuristic = line.find("[heuristic]") != std::string::npos;
        routes[name] += std::string(candidate   ? " ? "
                                    : heuristic ? " ~ "
                                                : " -> ") +
                        line.substr(line.find("]-> ") + 4);
    }
    std::string out;
    for (const auto& [name, to] : routes) {
        out += name + to + "\n";
    }
    return out;
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_ROUTES_SERVED_HPP
