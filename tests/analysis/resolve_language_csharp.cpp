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

// CSharpTypeAliasUsesTheQualifiedDeclaration
TEST(Resolve, CSharpTypeAliasUsesTheQualifiedDeclaration) {
    CodeGraph g;
    test::load(g, {{"program.cs", "using Alias = Shapes.Circle; class Program { " "\n                                   "Alias Build() => new Alias();
}

""
}

, {"other.cs", "namespace Other; class Circle {}"},
    {"braced.cs", "namespace Braced { class Circle {} }"}, {
    "use.cs", "using Alias = Braced.Circle; class Uses { "
              "\n                               " Alias
              Build() = > new Alias();
}
"}});
    EXPECT_FALSE(has_edge(g, "program.cs -imports[resolved]-> other.cs"));
EXPECT_TRUE(has_edge(g, "use.cs -imports[resolved]-> braced.cs")) << test::reference_edges(g);
EXPECT_TRUE(has_edge(g, "use.cs:Uses.Build -instantiates[resolved]-> braced.cs:Braced.Circle"))
    << test::reference_edges(g);

test::load(g, {{"implementation.cs", "namespace Shapes; class Circle {}"}});
EXPECT_TRUE(has_edge(g, "program.cs -imports[resolved]-> implementation.cs"))
    << test::reference_edges(g);
EXPECT_TRUE(has_edge(g,
                     "program.cs:Program.Build -instantiates[resolved]-> implementation.cs:Circle"))
    << test::reference_edges(g);
EXPECT_FALSE(has_edge(g, "program.cs -imports[resolved]-> other.cs"));
}

// CSharpAliasesBelongToTheirNamespace
TEST(Resolve, CSharpAliasesBelongToTheirNamespace) {
    CodeGraph g;
    test::load(g, {
        {"shapes.cs", "namespace Shapes { class Circle {} class Square {} }"}, {
            "program.cs", "namespace One { using T = Shapes.Circle; "
                          "\n                                   " class First {
                T Make() = > new T();
            }
        }
        " "\n "namespace Two { using T = Shapes.Square; "
              "\n                                   " class Second {
            T Make() = > new T();
        } }"}});
    EXPECT_TRUE(has_edge(g, "program.cs:One.First.Make -instantiates[resolved]-> " "\n                            " "shapes.cs:Shapes.Circle")) << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "program.cs:Two.Second.Make -instantiates[resolved]-> " "\n                            " "shapes.cs:Shapes.Square")) << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "program.cs:Two.Second.Make -instantiates[resolved]-> " "\n                             " "shapes.cs:Shapes.Circle")) << test::reference_edges(g);
}

// CSharpAliasTargetSearchesFromItsNamespaceOutward
TEST(Resolve, CSharpAliasTargetSearchesFromItsNamespaceOutward) {
    CodeGraph g;
    test::load(g, {
        {"local.cs", "namespace A.B { class Circle {} }"},
            {"root.cs", "namespace B { class Circle {} }"}, {
            "program.cs", "namespace A { using T = B.Circle; "
                          "\n                                   " namespace Inner {
                using U = B.Circle;
                " "\n "class D { U Inner() => new U(); } } "
                      "\n                                   " class C {
                    T Make() = > new T();
                }
            }
            "},
            {
                "file.cs", "namespace A; using T = B.Circle; "
                           "\n                               " class D {
                    T File() = > new T();
                } "}});
                    for (const auto* source :
                         {"program.cs:A.C.Make", "program.cs:A.Inner.D.Inner", "file.cs:D.File"}) {
                    EXPECT_TRUE(has_edge(g, std::string(source) +
                                                " -instantiates[resolved]-> local.cs:A.B.Circle"))
                        << test::reference_edges(g);
                    EXPECT_FALSE(has_edge(g, std::string(source) +
                                                 " -instantiates[resolved]-> root.cs:B.Circle"));
                }

                g.remove("local.cs");
                g.settle();
                EXPECT_TRUE(
                    has_edge(g, "program.cs:A.C.Make -instantiates[resolved]-> root.cs:B.Circle"))
                    << test::reference_edges(g);
            }

            // CSharpStaticReceiverUsesTheAliasFromItsNamespace
            TEST(Resolve, CSharpStaticReceiverUsesTheAliasFromItsNamespace) {
                CodeGraph g;
    test::load(g,
              {
                    {"shapes.cs",
                     "namespace Shapes { class Circle { public static void Run() {} } }"},
                        {"program.cs", "namespace First { using T = Missing.Type; class A {} } "
                                       "\n                                " namespace Second{
                                           using T = Shapes.Circle;
                    " "\n "class B { void Use() => T.Run(); } }"}
            });
            EXPECT_TRUE(has_edge(
                g, "program.cs:Second.B.Use -calls[resolved]-> shapes.cs:Shapes.Circle.Run"))
                << test::reference_edges(g);
        }

        // CSharpValueReceiverShadowsTypeAlias
        TEST(Resolve, CSharpValueReceiverShadowsTypeAlias) {
            CodeGraph g;
    test::load(g, {
                {"shapes.cs", "namespace Shapes { class Circle { static void Run() {} } }"},
                    {"program.cs",
                     "using T = Shapes.Circle; class Local { public void Run() {} } "
                     "\n                                   " class Empty{} class Program{
                         void Use(Local T) = > T.Run();
                " "\n "void Missing(Empty T) => T.Run(); }"}
        });
        EXPECT_TRUE(has_edge(g, "program.cs:Program.Use -calls[heuristic]-> program.cs:Local.Run"))
            << test::reference_edges(g);
        EXPECT_FALSE(
            has_edge(g, "program.cs:Program.Use -calls[resolved]-> shapes.cs:Shapes.Circle.Run"));
        for (const auto& edge : g.dump_edges()) {
            EXPECT_FALSE(edge.starts_with("program.cs:Program.Missing -calls")) << edge;
        }
}

// CSharpConflictingLocalReceiverTypesStillHideTheAlias
TEST(Resolve, CSharpConflictingLocalReceiverTypesStillHideTheAlias) {
        CodeGraph g;
    test::load(g,
              {{"shapes.cs", "namespace Shapes { class Circle { public static void Run() {} } }"},
               {"program.cs", "using T = Shapes.Circle; " "\n                                "class Left { public void Run() {} } " "\n                                "class Right { public void Run() {} } " "\n                                "class Program { " "\n                                "void Use() { { Left T = new Left(); T.Run(); } " "\n                                "{ Right T = new Right(); T.Run(); }
}

" "\n "void AliasOnly() => T.Run(); }"
}
});
EXPECT_TRUE(has_edge(g, "program.cs:Program.AliasOnly -calls[resolved]-> "
                        "\n                            "
                        "shapes.cs:Shapes.Circle.Run"))
    << test::reference_edges(g);
for (const auto& edge : g.dump_edges()) {
    EXPECT_FALSE(edge.starts_with("program.cs:Program.Use -calls") &&
                 edge.ends_with("shapes.cs:Shapes.Circle.Run"))
        << edge;
}
}

// CSharpAmbiguousAliasReturnsOnlyStaticMemberCandidates
TEST(Resolve, CSharpAmbiguousAliasReturnsOnlyStaticMemberCandidates) {
    CodeGraph g;
    test::load(g, {{"first.cs", "namespace Shapes { class Circle { static void Run() {} } }"},
                   {"second.cs", "namespace Shapes { class Circle { void Run() {} } }"},
                   {"program.cs", "using T = Shapes.Circle; class Program { " "\n                                   "void Use() => T.Run(); void Missing() => T.Unknown();
}

"},
{
    "unrelated.cs", "class Other { static void Unknown() {} }"
}
});
EXPECT_TRUE(has_edge(g, "program.cs:Program.Use -calls_candidate[heuristic of 1]-> "
                        "\n                            "
                        "first.cs:Shapes.Circle.Run"))
    << test::reference_edges(g);
for (const auto& edge : g.dump_edges()) {
    if (edge.starts_with("program.cs:Program.") && edge.find(" -calls") != std::string::npos) {
        EXPECT_EQ(edge, "program.cs:Program.Use -calls_candidate[heuristic of 1]-> "
                        "\n                             "
                        "first.cs:Shapes.Circle.Run");
    }
}
}

// CSharpAliasCallsRefreshWhenStaticModifierChanges
TEST(Resolve, CSharpAliasCallsRefreshWhenStaticModifierChanges) {
    CodeGraph g;
    const auto with_static = "namespace Shapes { class Circle { static void Run() {} } }";
    test::load(
        g, {{"shapes.cs", with_static},
            {"program.cs", "using T = Shapes.Circle; class Program { void Use() => T.Run(); }"}});
    const auto call = "program.cs:Program.Use -calls[resolved]-> shapes.cs:Shapes.Circle.Run";
    EXPECT_TRUE(has_edge(g, call)) << test::reference_edges(g);
    test::load(g, {{"shapes.cs", "namespace Shapes { class Circle { void Run() {} } }"}});
    EXPECT_FALSE(has_edge(g, call)) << test::reference_edges(g);
    test::load(g, {{"shapes.cs", with_static}});
    EXPECT_TRUE(has_edge(g, call)) << test::reference_edges(g);
}
} // namespace
