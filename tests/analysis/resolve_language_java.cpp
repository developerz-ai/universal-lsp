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

// JavaOwnerWildcardImportsOnlyNestedTypes
TEST(Resolve, JavaOwnerWildcardImportsOnlyNestedTypes) {
    CodeGraph g;
    test::load(g, {{"pack1/cls1.java", "package pack1; class cls1 {\n  class Nested {} }"},
                   {"pack2/cls2.java", "package pack2; class cls2 {\n      class Nested {} }"}});
    EXPECT_TRUE(has_edge(g, "pack1/cls1.java:cls1 -imports[wildcard]-> pack2/cls2.java:Nested"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "pack2/cls2.java:cls2 -imports[wildcard]-> pack1/cls1.java:Nested"))
        << test::reference_edges(g);
    EXPECT_TRUE(
        has_edge(g, "pack1/cls1.java:cls1.Nested -refers[resolved]-> pack2/cls2.java:cls2.Nested"))
        << test::reference_edges(g);
    EXPECT_TRUE(
        has_edge(g, "pack2/cls2.java:cls2.Nested -refers[resolved]-> pack1/cls1.java:cls1.Nested"))
        << test::reference_edges(g);
}

// JavaStaticImportsFindInheritedMembers
TEST(Resolve, JavaStaticImportsFindInheritedMembers) {
    CodeGraph g;
    test::load(g, {
        {"base.java", "package p; class Base {\n  static void method() {} }"}, {
            "sub.java",
                "package p; class Sub extends Base {\n      static void override() { method(); }"
        }}
});
EXPECT_TRUE(has_edge(g, "sub.java:Sub.override -refers[resolved]-> base.java:Base.method"))
    << test::reference_edges(g);
}

// JavaStaticImportIncludesInheritedOverloads
TEST(Resolve, JavaStaticImportIncludesInheritedOverloads) {
    CodeGraph g;
    test::load(g, {
        {"base.java", "package p; class Base {\n    static void overload(int x) {}\n    static "
                      "void overload(String s) {}\n"},
        {
            "sub.java", "package p; class Sub extends Base {\n      void test() {\n        "
                        "overload(42);\n        overload(\"hi\");\n"
        }}
});
EXPECT_TRUE(has_edge(g, "sub.java:Sub.test -refers[resolved]-> base.java:Base.overload(int)"))
    << test::reference_edges(g);
EXPECT_TRUE(has_edge(g, "sub.java:Sub.test -refers[resolved]-> base.java:Base.overload(String)"))
    << test::reference_edges(g);
}

// JavaStaticImportsHideOnlyMatchingInheritedSignatures
TEST(Resolve, JavaStaticImportsHideOnlyMatchingInheritedSignatures) {
    CodeGraph g;
    test::load(g, {
        {"base.java",
         "package p; class Base {\n  static void foo() {}\n  static void bar(int) {}\n"},
        {
            "sub.java",
                "package p; class Sub extends Base {\n      static void hide() {\n        // only "
                "'bar' is hidden, not 'foo'\n        static int bar(int x) { return x; }\n"
        }}
});
EXPECT_TRUE(has_edge(g, "sub.java:Sub.hide -refers[resolved]-> base.java:Base.foo"))
    << test::reference_edges(g);
EXPECT_FALSE(has_edge(g, "sub.java:Sub.hide -refers[resolved]-> base.java:Base.bar"))
    << test::reference_edges(g);
}
} // namespace
