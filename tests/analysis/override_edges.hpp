// The `overrides` edges of a small project, as a test writes them.
#ifndef ULSP_TESTS_ANALYSIS_OVERRIDE_EDGES_HPP
#define ULSP_TESTS_ANALYSIS_OVERRIDE_EDGES_HPP

#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::test {

using Files = std::map<std::string, std::string>;

inline std::string edges_of(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    load(g, files);
    return reference_edges(g);
}

/// The overrides in `edges`, "Fake.step>Port.step" each and "?" behind a guess, in order.
inline std::string overrides(const std::string& edges) {
    std::string out;
    std::istringstream lines(edges);
    const auto name = [](std::string_view end) { return end.substr(end.find(':') + 1); };
    for (std::string line; std::getline(lines, line);) {
        const auto kind = line.find(" -overrides[");
        if (kind == std::string::npos) {
            continue;
        }
        const auto arrow = line.find("]-> ", kind);
        out += out.empty() ? "" : " ";
        out += name(std::string_view(line).substr(0, kind));
        out += ">";
        out += name(std::string_view(line).substr(arrow + 4));
        out += line.find("[resolved]", kind) == kind + 11 ? "" : "?";
    }
    return out;
}

struct OverrideCase {
    std::string why;
    Files files;
    std::string wanted;
};

inline void expect_overrides(const std::vector<OverrideCase>& cases) {
    for (const auto& [why, files, wanted] : cases) {
        const auto edges = edges_of(files);
        EXPECT_EQ(overrides(edges), wanted) << why << "\n" << edges;
    }
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_OVERRIDE_EDGES_HPP
