// The edge that a use of a member has where its type decides whose it is: what one line of a
// table of cases says (resolve_nested_types_test.cpp, resolve_written_types_test.cpp).
#ifndef ULSP_TESTS_ANALYSIS_TYPE_USES_HPP
#define ULSP_TESTS_ANALYSIS_TYPE_USES_HPP

#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <ostream>
#include <string>

namespace ulsp::analysis::test {

struct Use {
    const char* what;
    std::map<std::string, std::string> files;
    std::string edge; // from and to, and in between how sure it is
};

inline void PrintTo(const Use& u, std::ostream* out) {
    *out << u.what;
}

inline void expect_edge(const Use& use) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), kFixtureRoot);
    load(g, use.files);
    std::string all;
    for (const auto& e : g.dump_edges()) {
        all += e + "\n";
    }
    EXPECT_NE(all.find(use.edge + "\n"), std::string::npos)
        << use.what << ": " << use.edge << "\n in\n"
        << all;
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_TYPE_USES_HPP
