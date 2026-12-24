// What a Go import binds when the statement gives it no name (resolve/imports_native.cpp).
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

TEST(Resolve, GoMajorVersionIsNoPackageName) {
    // `v2` is the version of the module, and `.v3` gopkg.in's: the package is what stands
    // before it. A first version is written by no path, so `v1` is a name.
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"go.mod", "module example.com/shop/v2\n\ngo 1.21\n"},
                {"shop.go", "package shop\n\nfunc Open() {}\n"},
                {"till/v3/till.go", "package till\n\nfunc Count() {}\n"},
                {"api/v1/api.go", "package v1\n\nfunc Serve() {}\n"},
                {"other/open.go", "package other\n\nfunc Open() {}\n"},
                {"cmd/main.go", "package main\n\nimport (\n\t\"example.com/shop/v2\"\n"
                                "\t\"example.com/shop/v2/api/v1\"\n"
                                "\t\"example.com/shop/v2/till/v3\"\n\t\"gopkg.in/open.v3\"\n)\n\n"
                                "func a() { shop.Open() }\nfunc b() { v1.Serve() }\n"
                                "func c() { till.Count() }\nfunc d() { open.Open() }\n"}});
    EXPECT_TRUE(has_edge(g, "cmd/main.go:a -calls[resolved]-> shop.go:Open"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "cmd/main.go:b -calls[resolved]-> api/v1/api.go:Serve"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "cmd/main.go:c -calls[resolved]-> till/v3/till.go:Count"))
        << test::reference_edges(g);
    EXPECT_EQ(test::reference_edges(g).find("cmd/main.go:d -calls"), std::string::npos)
        << test::reference_edges(g);
}

} // namespace
