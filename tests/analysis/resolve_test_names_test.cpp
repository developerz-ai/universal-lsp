// What a test is called after: `def test_load` is a test of `load` (synthesize.cpp).
#include "project.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;

std::string edges_of(const std::string& path) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{path, "class Runs\n  def order\n    1\n  end\n\n"
                          "  def test_order = :random\nend\n"}});
    return test::reference_edges(g);
}

// A method of a program that only its name calls a test is one below `test/` alone.
TEST(TestNames, OnlyATestIsCalledAfterWhatItTests) {
    EXPECT_EQ(edges_of("test/runs.rb"),
              "test/runs.rb:Runs::test_order -tests[synthesized]-> test/runs.rb:Runs::order\n");
    EXPECT_EQ(edges_of("lib/runs.rb"), "");
}

} // namespace
