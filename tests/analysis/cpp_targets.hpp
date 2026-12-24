// What a C++ definition's calls and uses mean, by line: two overloads in one
// file print the same in dump_edges(), and a test has to say which it wants.
#ifndef ULSP_TESTS_ANALYSIS_CPP_TARGETS_HPP
#define ULSP_TESTS_ANALYSIS_CPP_TARGETS_HPP

#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace ulsp::analysis::test {

using Files = std::map<std::string, std::string>;
using Targets = std::vector<std::string>;

/// Everything `from` ("main.cpp:run") calls, reads or names, sorted: "f.hpp:2"
/// for a certain edge to what f.hpp's second line defines, "? f.hpp:2" for a
/// candidate. What it holds (a macro defined in its body) and what it is the
/// definition of (`defines`) are none of them.
inline Targets targets(const graph::CodeGraph& g, const std::string& from = "main.cpp:run") {
    const auto& r = g.resolver();
    const auto cut = from.find(':');
    const auto file = r.find(from.substr(0, cut));
    Targets out;
    if (!file) {
        ADD_FAILURE() << "no file of " << from;
        return out;
    }
    const auto& facts = r.surface(*file);
    for (const auto& e : r.edges(*file)) {
        const bool structure =
            e.kind == graph::EdgeKind::contains || e.kind == graph::EdgeKind::defines;
        if (structure || e.from_def == extract::kNone || e.to.def == extract::kNone ||
            facts.str(facts.defs.qualified_name[e.from_def]) != from.substr(cut + 1)) {
            continue;
        }
        const auto line = r.surface(e.to.file).defs.name_range[e.to.def].start_line + 1;
        out.push_back((e.candidates == 0 ? "" : "? ") + std::string(r.path(e.to.file)) + ":" +
                      std::to_string(line));
    }
    std::ranges::sort(out);
    const auto again = std::ranges::unique(out);
    out.erase(again.begin(), again.end());
    return out;
}

inline Targets targets(const Files& files, const std::string& from = "main.cpp:run") {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    load(g, files);
    return targets(g, from);
}

/// Of one file, `main.cpp`.
inline Targets targets_in(const std::string& main, const std::string& from = "main.cpp:run") {
    return targets(Files{{"main.cpp", main}}, from);
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_CPP_TARGETS_HPP
