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

TEST(Resolve, CSharpTypeAliasUsesTheQualifiedDeclaration) {
    CodeGraph g;
    test::load(g, {{"program.cs", "using Alias = Shapes.Circle; class Program { "
                                  "Alias Build() => new Alias(); }"},
                   {"other.cs", "namespace Other; class Circle {}"},
                   {"braced.cs", "namespace Braced { class Circle {} }"},
                   {"use.cs", "using Alias = Braced.Circle; class Uses { "
                              "Alias Build() => new Alias(); }"}});
    EXPECT_FALSE(has_edge(g, "program.cs -imports[resolved]-> other.cs"));
    EXPECT_TRUE(has_edge(g, "use.cs -imports[resolved]-> braced.cs")) << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "use.cs:Uses.Build -instantiates[resolved]-> braced.cs:Braced.Circle"))
        << test::reference_edges(g);

    test::load(g, {{"implementation.cs", "namespace Shapes; class Circle {}"}});
    EXPECT_TRUE(has_edge(g, "program.cs -imports[resolved]-> implementation.cs"))
        << test::reference_edges(g);
    EXPECT_TRUE(
        has_edge(g, "program.cs:Program.Build -instantiates[resolved]-> implementation.cs:Circle"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "program.cs -imports[resolved]-> other.cs"));
}

TEST(Resolve, CSharpAliasesBelongToTheirNamespace) {
    CodeGraph g;
    test::load(g, {{"shapes.cs", "namespace Shapes { class Circle {} class Square {} }"},
                   {"program.cs", "namespace One { using T = Shapes.Circle; "
                                  "class First { T Make() => new T(); } } "
                                  "namespace Two { using T = Shapes.Square; "
                                  "class Second { T Make() => new T(); } }"}});
    EXPECT_TRUE(has_edge(g, "program.cs:One.First.Make -instantiates[resolved]-> "
                            "shapes.cs:Shapes.Circle"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "program.cs:Two.Second.Make -instantiates[resolved]-> "
                            "shapes.cs:Shapes.Square"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "program.cs:Two.Second.Make -instantiates[resolved]-> "
                             "shapes.cs:Shapes.Circle"))
        << test::reference_edges(g);
}

TEST(Resolve, ElixirListImplementationsOwnTheSameBodyCalls) {
    CodeGraph g;
    test::load(g, {{"impl.ex", "defmodule Helper do\n  def value(), do: 1\nend\n"
                               "defimpl Proto, for: [Thing, Other] do\n"
                               "  def run(), do: Helper.value()\nend\n"}});
    for (const auto name : {"Thing", "Other"}) {
        EXPECT_TRUE(has_edge(g, "impl.ex:Proto." + std::string(name) +
                                    ".run -calls[resolved]-> impl.ex:Helper.value"))
            << test::reference_edges(g);
    }
}

TEST(Resolve, KotlinQualifiedReceiverDoesNotUseTheImportedShortName) {
    CodeGraph g;
    test::load(g, {{"src/acme/Shape.kt", "package acme\nclass Shape { fun area() = 1 }\n"},
                   {"src/other/Shape.kt", "package other\nclass Shape { fun area() = 2 }\n"},
                   {"src/app/App.kt", "package app\nimport other.Shape\n"
                                      "fun exact(x: acme.Shape) = x.area()\n"
                                      "fun short(x: Shape) = x.area()\n"
                                      "fun missing(x: absent.Shape) = x.area()\n"}});
    const auto edges = g.dump_edges();
    EXPECT_TRUE(
        has_edge(g, "src/app/App.kt:exact -calls[heuristic]-> src/acme/Shape.kt:Shape.area"))
        << ::testing::PrintToString(edges);
    EXPECT_TRUE(
        has_edge(g, "src/app/App.kt:short -calls[heuristic]-> src/other/Shape.kt:Shape.area"))
        << ::testing::PrintToString(edges);
    for (const auto& edge : edges) {
        if (edge.starts_with("src/app/App.kt:exact -calls")) {
            EXPECT_EQ(edge.find("src/other/Shape.kt"), std::string::npos) << edge;
        }
        EXPECT_FALSE(edge.starts_with("src/app/App.kt:missing -calls")) << edge;
    }

    // The selected class may disappear without any change to the file's
    // short definition names. Its callers must drop the edge and stay parked.
    test::feed(g, "src/acme/Shape.kt", "package moved\nclass Shape { fun area() = 1 }\n");
    g.settle();
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("src/app/App.kt:exact -calls")) << edge;
    }

    // An exact class without the member cannot borrow it from another Shape.
    test::feed(g, "src/acme/Shape.kt", "package acme\nclass Shape\n");
    g.settle();
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("src/app/App.kt:exact -calls")) << edge;
    }
}

TEST(Resolve, KotlinQualifiedReceiversFindJavaDeclarations) {
    CodeGraph g;
    test::load(
        g,
        {{"src/main/java/acme/Base.java", "package acme; public class Base { "
                                          "public void inherited() {} }"},
         {"src/main/java/acme/Shape.java", "package acme; public class Shape extends Base { "
                                           "public void direct() {} }"},
         {"src/main/kotlin/other/Shape.kt", "package other\nclass Shape { fun inherited() {} }"},
         {"src/main/kotlin/app/Main.kt", "package app\nimport other.Shape\n"
                                         "fun use(x: acme.Shape) { x.direct(); x.inherited() }"}});
    EXPECT_TRUE(has_edge(g, "src/main/kotlin/app/Main.kt:use -calls[heuristic]-> "
                            "src/main/java/acme/Shape.java:Shape.direct"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "src/main/kotlin/app/Main.kt:use -calls[heuristic]-> "
                            "src/main/java/acme/Base.java:Base.inherited"))
        << test::reference_edges(g);
}

} // namespace
