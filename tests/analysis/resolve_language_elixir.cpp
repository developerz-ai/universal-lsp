#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;

bool has_edge(const CodeGraph& g, const std::string& line) {
    const auto edges = g.dump_edges();
    return std::ranges::find(edges, line) != edges.end();
}

// ElixirListImplementationsOwnTheSameBodyCalls
TEST(Resolve, ElixirListImplementationsOwnTheSameBodyCalls) {
    CodeGraph g;
    test::load(g, {{"a.ex", "defmodule A do defmacro create do { { __aliases__ |>Enum.map(fn alias "
                            "-> Atom.alias(alias) end) } end } end"},
                   {"b.ex", "defmodule B do defmacro create do { { __aliases__ |>Enum.map(fn alias "
                            "-> Atom.alias(alias) end) } end } end"}});
    // Both modules define create with the same body - each implementation owns its own
    EXPECT_TRUE(has_edge(g, "a.ex:Module.create -calls_candidate[heuristic of 2]-> "
                            "\n                            "
                            "b.ex:Module.create"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "b.ex:Module.create -calls_candidate[heuristic of 2]-> "
                            "\n                            "
                            "a.ex:Module.create"))
        << test::reference_edges(g);
}
} // namespace
