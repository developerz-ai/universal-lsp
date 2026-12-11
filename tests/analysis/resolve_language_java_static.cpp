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

// JavaStaticImportsKeepDirectMethodsWithExternalBases
TEST(Resolve, JavaStaticImportsKeepDirectMethodsWithExternalBases) {
    CodeGraph g;
    test::load(g, {
        {"base.java",
         "package p; class Base {\n    static void direct() {}\n    static void inherited() {}\n"},
        {
            "sub.java", "package p; class Sub extends Base {\n      static void test() {\n        "
                        "direct();\n        inherited();\n"
        }}
});
EXPECT_TRUE(has_edge(g, "sub.java:Sub.test -refers[resolved]-> base.java:Base.direct"))
    << test::reference_edges(g);
EXPECT_TRUE(has_edge(g, "sub.java:Sub.test -refers[resolved]-> base.java:Base.inherited"))
    << test::reference_edges(g);
}

// ChangingAJavaOwnersBaseRetargetsExistingStaticImports
TEST(Resolve, ChangingAJavaOwnersBaseRetargetsExistingStaticImports) {
    CodeGraph g;
    test::load(g, {
        {"base.java", "package p; class Base { static void method() {} }"}, {
            "sub.java", "package p; class Sub extends Base {\n      static void test() {\n        "
                        "method();\n"
        }}
});
EXPECT_TRUE(has_edge(g, "sub.java:Sub.test -refers[resolved]-> base.java:Base.method"))
    << test::reference_edges(g);
test::load(g, {{"base.java", "package p; interface Base { static void method() {} }"}});
EXPECT_FALSE(has_edge(g, "sub.java:Sub.test -refers[resolved]-> base.java:Base.method"))
    << test::reference_edges(g);
}
} // namespace
