// Where the edges of one definition lead in a small project, as a test writes them.
#ifndef ULSP_TESTS_ANALYSIS_EDGES_FROM_HPP
#define ULSP_TESTS_ANALYSIS_EDGES_FROM_HPP

#include "project.hpp"

#include <map>
#include <sstream>
#include <string>
#include <string_view>

namespace ulsp::analysis::test {

/// "b.py:Point.empty" for each edge of `kind` (`calls`) from the definitions whose full name is
/// `from`, in order, and "?" behind a guess.
inline std::string edges_from(const std::map<std::string, std::string>& files,
                              std::string_view from, std::string_view kind = "calls") {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    load(g, files);
    std::string out;
    std::istringstream lines(reference_edges(g));
    const std::string head = ":" + std::string(from) + " -" + std::string(kind);
    for (std::string line; std::getline(lines, line);) {
        const auto at = line.find(head);
        const auto arrow = line.find("]-> ");
        if (at == std::string::npos || arrow == std::string::npos ||
            line.find(' ') != at + head.find(' ')) {
            continue;
        }
        const bool sure = line.find("[heuristic") == std::string::npos;
        out += (out.empty() ? "" : " ") + line.substr(arrow + 4) + (sure ? "" : "?");
    }
    return out;
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_EDGES_FROM_HPP
