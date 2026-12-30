// One claim about one edge of a small project, for the tables that hold several languages
// to one rule.
#ifndef ULSP_TESTS_ANALYSIS_EDGE_CASES_HPP
#define ULSP_TESTS_ANALYSIS_EDGE_CASES_HPP

#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <ostream>
#include <string>

namespace ulsp::analysis::test {

struct EdgeCase {
    const char* what;
    std::map<std::string, std::string> files;
    /// The ids the edge leaves and lands on (`path:Qualified.name`). Its structure
    /// (`contains`) and what it writes are no claims here.
    std::string from;
    std::string to;
    /// "certain", "candidate" (one of several, or a guess) or "none".
    std::string expected;
};

inline void PrintTo(const EdgeCase& c, std::ostream* out) {
    *out << c.what;
}

/// What `g` says of it.
inline std::string edge(const EdgeCase& c, const graph::CodeGraph& g) {
    std::string found = "none";
    for (const auto& e : g.dump_edges()) {
        if (e.starts_with(c.from + " -") && e.ends_with("-> " + c.to) &&
            e.find(" -contains[") == std::string::npos) {
            if (e.find("_candidate[") == std::string::npos &&
                e.find("[heuristic]") == std::string::npos) {
                return "certain";
            }
            found = "candidate";
        }
    }
    return found;
}

inline std::string edge(const EdgeCase& c) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), kFixtureRoot);
    load(g, c.files);
    return edge(c, g);
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_EDGE_CASES_HPP
