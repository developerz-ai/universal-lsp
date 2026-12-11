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

TEST(Resolve, CSharpAliasTargetSearchesFromItsNamespaceOutward) {
    CodeGraph g;
    test::load(g, {{"local.cs", "namespace A.B { class Circle {} }"},
                   {"root.cs", "namespace B { class Circle {} }"},
                   {"program.cs", "namespace A { using T = B.Circle; "
                                  "namespace Inner { using U = B.Circle; "
                                  "class D { U Inner() => new U(); } } "
                                  "class C { T Make() => new T(); } }"},
                   {"file.cs", "namespace A; using T = B.Circle; "
                               "class D { T File() => new T(); }"}});
    for (const auto* source :
         {"program.cs:A.C.Make", "program.cs:A.Inner.D.Inner", "file.cs:D.File"}) {
        EXPECT_TRUE(
            has_edge(g, std::string(source) + " -instantiates[resolved]-> local.cs:A.B.Circle"))
            << test::reference_edges(g);
        EXPECT_FALSE(
            has_edge(g, std::string(source) + " -instantiates[resolved]-> root.cs:B.Circle"));
    }

    g.remove("local.cs");
    g.settle();
    EXPECT_TRUE(has_edge(g, "program.cs:A.C.Make -instantiates[resolved]-> root.cs:B.Circle"))
        << test::reference_edges(g);
}

TEST(Resolve, CSharpStaticReceiverUsesTheAliasFromItsNamespace) {
    CodeGraph g;
    test::load(g,
               {{"shapes.cs", "namespace Shapes { class Circle { public static void Run() {} } }"},
                {"program.cs", "namespace First { using T = Missing.Type; class A {} } "
                               "namespace Second { using T = Shapes.Circle; "
                               "class B { void Use() => T.Run(); } }"}});
    EXPECT_TRUE(
        has_edge(g, "program.cs:Second.B.Use -calls[resolved]-> shapes.cs:Shapes.Circle.Run"))
        << test::reference_edges(g);
}

TEST(Resolve, CSharpValueReceiverShadowsTypeAlias) {
    CodeGraph g;
    test::load(g, {{"shapes.cs", "namespace Shapes { class Circle { static void Run() {} } }"},
                   {"program.cs", "using T = Shapes.Circle; class Local { public void Run() {} } "
                                  "class Empty {} class Program { void Use(Local T) => T.Run(); "
                                  "void Missing(Empty T) => T.Run(); }"}});
    EXPECT_TRUE(has_edge(g, "program.cs:Program.Use -calls[heuristic]-> program.cs:Local.Run"))
        << test::reference_edges(g);
    EXPECT_FALSE(
        has_edge(g, "program.cs:Program.Use -calls[resolved]-> shapes.cs:Shapes.Circle.Run"));
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("program.cs:Program.Missing -calls")) << edge;
    }
}

TEST(Resolve, CSharpConflictingLocalReceiverTypesStillHideTheAlias) {
    CodeGraph g;
    test::load(g,
               {{"shapes.cs", "namespace Shapes { class Circle { public static void Run() {} } }"},
                {"program.cs", "using T = Shapes.Circle; "
                               "class Left { public void Run() {} } "
                               "class Right { public void Run() {} } "
                               "class Program { "
                               "void Use() { { Left T = new Left(); T.Run(); } "
                               "{ Right T = new Right(); T.Run(); } } "
                               "void AliasOnly() => T.Run(); }"}});
    EXPECT_TRUE(has_edge(g, "program.cs:Program.AliasOnly -calls[resolved]-> "
                            "shapes.cs:Shapes.Circle.Run"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("program.cs:Program.Use -calls") &&
                     edge.ends_with("shapes.cs:Shapes.Circle.Run"))
            << edge;
    }
}

TEST(Resolve, CSharpAmbiguousAliasReturnsOnlyStaticMemberCandidates) {
    CodeGraph g;
    test::load(g, {{"first.cs", "namespace Shapes { class Circle { static void Run() {} } }"},
                   {"second.cs", "namespace Shapes { class Circle { void Run() {} } }"},
                   {"program.cs", "using T = Shapes.Circle; class Program { "
                                  "void Use() => T.Run(); void Missing() => T.Unknown(); }"},
                   {"unrelated.cs", "class Other { static void Unknown() {} }"}});
    EXPECT_TRUE(has_edge(g, "program.cs:Program.Use -calls_candidate[heuristic of 1]-> "
                            "first.cs:Shapes.Circle.Run"))
        << test::reference_edges(g);
    for (const auto& edge : g.dump_edges()) {
        if (edge.starts_with("program.cs:Program.") && edge.find(" -calls") != std::string::npos) {
            EXPECT_EQ(edge, "program.cs:Program.Use -calls_candidate[heuristic of 1]-> "
                            "first.cs:Shapes.Circle.Run");
        }
    }
}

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

TEST(Resolve, JavaOwnerWildcardImportsOnlyNestedTypes) {
    CodeGraph g;
    test::load(
        g, {{"src/p/Outer.java", "package p; public class Outer { "
                                 "public static class Nested {} public void run() {} }"},
            {"src/p/Tools.java", "package p; public class Tools { public static void run() {} }"},
            {"src/app/Main.java", "package app; import p.Outer.*; import static p.Tools.*; "
                                  "class Main { void go() { new Nested(); run(); } }"}});
    EXPECT_TRUE(has_edge(
        g, "src/app/Main.java:Main.go -instantiates[resolved]-> src/p/Outer.java:Outer.Nested"))
        << test::reference_edges(g);
    EXPECT_TRUE(
        has_edge(g, "src/app/Main.java:Main.go -calls[resolved]-> src/p/Tools.java:Tools.run"))
        << test::reference_edges(g);
    EXPECT_FALSE(
        has_edge(g, "src/app/Main.java:Main.go -calls[resolved]-> src/p/Outer.java:Outer.run"))
        << test::reference_edges(g);
}

TEST(Resolve, JavaStaticImportsFindInheritedMembers) {
    for (const auto* imported : {"run", "*"}) {
        SCOPED_TRACE(imported);
        CodeGraph g;
        test::load(
            g, {{"src/p/Base.java", "package p; public class Base { public static void run() {} }"},
                {"src/p/Child.java", "package p; public class Child extends Base {}"},
                {"src/app/Main.java", std::string("package app; import static p.Child.") +
                                          imported + "; class Main { void go() { run(); } }"}});
        const std::string call =
            "src/app/Main.java:Main.go -calls[resolved]-> src/p/Base.java:Base.run";
        EXPECT_TRUE(has_edge(g, call)) << test::reference_edges(g);
        test::load(g,
                   {{"src/p/Base.java", "package p; public class Base { public void run() {} }"}});
        EXPECT_FALSE(has_edge(g, call)) << test::reference_edges(g);
    }
}

TEST(Resolve, JavaStaticImportIncludesInheritedOverloads) {
    for (const auto* imported : {"run", "*"}) {
        SCOPED_TRACE(imported);
        CodeGraph g;
        test::load(
            g, {{"src/p/Base.java", "package p; public class Base { public static void run() {} }"},
                {"src/p/Child.java", "package p; public class Child extends Base { "
                                     "public static void run(int value) {} }"},
                {"src/app/Main.java", std::string("package app; import static p.Child.") +
                                          imported + "; class Main { void go() { run(); } }"}});
        const auto edges = g.dump_edges();
        EXPECT_TRUE(has_edge(g, "src/app/Main.java:Main.go -calls_candidate[heuristic of 2]-> "
                                "src/p/Base.java:Base.run"))
            << ::testing::PrintToString(edges);
        EXPECT_FALSE(has_edge(g, "src/app/Main.java:Main.go -calls[resolved]-> "
                                 "src/p/Child.java:Child.run"))
            << ::testing::PrintToString(edges);
    }
}

TEST(Resolve, JavaStaticImportsHideOnlyMatchingInheritedSignatures) {
    for (const auto* imported : {"run", "*"}) {
        SCOPED_TRACE(imported);
        CodeGraph g;
        const auto caller = [imported](std::string_view args) {
            return std::string("package app; import static p.Child.") + imported +
                   "; class Main { void go() { run(" + std::string(args) + "); } }";
        };
        test::load(g, {{"src/p/Base.java", "package p; class Base { public static void run() {} }"},
                       {"src/p/Child.java", "package p; public class Child extends Base { "
                                            "public static void run() {} }"},
                       {"src/app/Main.java", caller("")}});
        const std::string resolved =
            "src/app/Main.java:Main.go -calls[resolved]-> src/p/Child.java:Child.run";
        EXPECT_TRUE(has_edge(g, resolved)) << test::reference_edges(g);
        EXPECT_FALSE(has_edge(g, "src/app/Main.java:Main.go -calls_candidate[heuristic of 2]-> "
                                 "src/p/Base.java:Base.run"))
            << test::reference_edges(g);

        test::load(g, {{"src/p/Base.java", "package p; class Base { "
                                           "public static void run(int original) {} }"},
                       {"src/p/Child.java", "package p; public class Child extends Base { "
                                            "public static void run(int renamed) {} }"},
                       {"src/app/Main.java", caller("1")}});
        EXPECT_TRUE(has_edge(g, resolved)) << test::reference_edges(g);
        test::load(g, {{"src/p/Child.java", "package p; public class Child extends Base { "
                                            "public static void run(long different) {} }"}});
        EXPECT_TRUE(has_edge(g, "src/app/Main.java:Main.go -calls_candidate[heuristic of 2]-> "
                                "src/p/Base.java:Base.run"))
            << test::reference_edges(g);
    }
}

TEST(Resolve, JavaStaticImportsKeepDirectMethodsWithExternalBases) {
    for (const auto* imported : {"run", "*"}) {
        SCOPED_TRACE(imported);
        CodeGraph g;
        test::load(g,
                   {{"src/p/Child.java", "package p; public class Child extends ExternalBase { "
                                         "public static void run() {} }"},
                    {"src/app/Main.java", std::string("package app; import static p.Child.") +
                                              imported + "; class Main { void go() { run(); } }"}});
        EXPECT_TRUE(has_edge(g, "src/app/Main.java:Main.go -calls[resolved]-> "
                                "src/p/Child.java:Child.run"))
            << test::reference_edges(g);
    }
}

TEST(Resolve, ChangingAJavaOwnersBaseRetargetsExistingStaticImports) {
    for (const auto* imported : {"run", "*"}) {
        SCOPED_TRACE(imported);
        CodeGraph g;
        test::load(
            g, {{"src/p/Base.java", "package p; public class Base { public static void run() {} }"},
                {"src/p/Peer.java", "package p; public class Peer { public static void run() {} }"},
                {"src/p/Child.java", "package p; public class Child extends Base {}"},
                {"src/app/Main.java", std::string("package app; import static p.Child.") +
                                          imported + "; class Main { void go() { run(); } }"}});
        const std::string before =
            "src/app/Main.java:Main.go -calls[resolved]-> src/p/Base.java:Base.run";
        ASSERT_TRUE(has_edge(g, before)) << test::reference_edges(g);
        test::feed(g, "src/p/Child.java", "package p; public class Child extends Peer {}");
        g.settle();
        EXPECT_FALSE(has_edge(g, before)) << test::reference_edges(g);
        EXPECT_TRUE(
            has_edge(g, "src/app/Main.java:Main.go -calls[resolved]-> src/p/Peer.java:Peer.run"))
            << test::reference_edges(g);
    }
}

TEST(Resolve, KotlinQualifiedReceiverFindsLexicalNestedType) {
    CodeGraph g;
    test::load(g, {{"src/p/Outer.kt", "package p\nclass Outer { class Nested { fun run() {} } }"},
                   {"src/p/Main.kt", "package p\nfun use(x: Outer.Nested) = x.run()"}});
    EXPECT_TRUE(
        has_edge(g, "src/p/Main.kt:use -calls[heuristic]-> src/p/Outer.kt:Outer.Nested.run"))
        << test::reference_edges(g);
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

// A using-directive names a namespace, but does not prove a type lookup by
// itself. Keep the alternatives when translation-unit lookup is incomplete.
TEST(Resolve, CppUsingNamespaceTypeLookupsStayConservative) {
    CodeGraph g;
    test::load(g, {{"store.hpp", "namespace lib::detail { class Store {}; }\n"},
                   {"wrapper.hpp", "#include \"store.hpp\"\n"},
                   {"unrelated.hpp", "namespace app { class Store {}; }\n"},
                   {"competing_wrapper.hpp", "#include \"unrelated.hpp\"\n"},
                   {"actual.cpp", "#include \"wrapper.hpp\"\n"
                                  "namespace { using namespace lib::detail;\n"
                                  "void actual(const Store&) {} }\n"},
                   {"unseen.cpp", "using namespace lib::detail;\n"
                                  "void unseen(const Store&) {}\n"},
                   {"late.cpp", "#include \"wrapper.hpp\"\n"
                                "namespace { void late(const Store&) {}\n"
                                "using namespace lib::detail; }\n"},
                   {"sibling.cpp", "#include \"wrapper.hpp\"\n"
                                   "namespace sibling { using namespace lib::detail; }\n"
                                   "void outside(const Store&) {}\n"},
                   {"competing.cpp", "#include \"wrapper.hpp\"\n"
                                     "#include \"competing_wrapper.hpp\"\n"
                                     "using namespace lib::detail; using namespace app;\n"
                                     "void competing(const Store&) {}\n"}});
    for (const std::string_view from : {"actual.cpp:actual", "unseen.cpp:unseen", "late.cpp:late",
                                        "sibling.cpp:outside", "competing.cpp:competing"}) {
        SCOPED_TRACE(from);
        EXPECT_TRUE(has_edge(
            g, std::string(from) +
                   " -references_candidate[heuristic of 2]-> store.hpp:lib::detail::Store"));
        EXPECT_TRUE(
            has_edge(g, std::string(from) +
                            " -references_candidate[heuristic of 2]-> unrelated.hpp:app::Store"));
    }
}

TEST(Resolve, CppSameFileUsingDirectiveResolvesAVisibleSignatureType) {
    CodeGraph g;
    test::load(g, {{"main.cpp", "namespace lib { class Store {}; }\n"
                                "namespace { using namespace lib;\n"
                                "void run(const Store&) {} }\n"},
                   {"independent.cpp", "namespace other { class Store {}; }\n"}});
    const std::string edge = "main.cpp:run -references[resolved]-> main.cpp:lib::Store";
    ASSERT_TRUE(has_edge(g, edge)) << testing::PrintToString(g.dump_edges());

    test::feed(g, "main.cpp",
               "namespace lib { class Store {}; }\n"
               "namespace { void run(const Store&) {}\n"
               "using namespace lib; }\n");
    g.settle();
    EXPECT_FALSE(has_edge(g, edge));
    EXPECT_TRUE(has_edge(g, "main.cpp:run -references_candidate[heuristic of 2]-> "
                            "main.cpp:lib::Store"));
}

TEST(Resolve, CppSameFileUsingDirectiveRejectsIncompleteVisibility) {
    CodeGraph g;
    test::load(g, {{"late.cpp", "namespace lib { class Store {}; }\n"
                                "namespace { void run(const Store&) {}\n"
                                "using namespace lib; }\n"},
                   {"outside.cpp", "namespace lib { class Store {}; }\n"
                                   "namespace { using namespace lib; }\n"
                                   "void run(const Store&) {}\n"},
                   {"conditional.cpp", "namespace lib { class Store {}; }\n"
                                       "namespace {\n#if ENABLE\nusing namespace lib;\n"
                                       "#endif\nvoid run(const Store&) {} }\n"},
                   {"competing.cpp", "namespace lib { class Store {}; }\n"
                                     "namespace other { class Store {}; }\n"
                                     "namespace { using namespace lib; using namespace other;\n"
                                     "void run(const Store&) {} }\n"},
                   {"later_type.cpp", "namespace lib {}\n"
                                      "namespace { using namespace lib;\n"
                                      "void run(const Store&) {} }\n"
                                      "namespace lib { class Store {}; }\n"},
                   {"alias.cpp", "namespace lib { class Store {}; }\n"
                                 "namespace { using namespace lib;\n"
                                 "using Store = int;\nvoid run(const Store&) {} }\n"}});
    for (const std::string_view file : {"late.cpp", "outside.cpp", "conditional.cpp",
                                        "competing.cpp", "later_type.cpp", "alias.cpp"}) {
        SCOPED_TRACE(file);
        EXPECT_FALSE(has_edge(g, std::string(file) + ":run -references[resolved]-> " +
                                     std::string(file) + ":lib::Store"));
    }
}

TEST(Resolve, CppIndirectUsing) {
    // Case 1: header using statements through >1 include level
    CodeGraph g;
    test::load(
        g, {{"use.hpp", "namespace a { int f(); }\nusing namespace a;\n"},
            {"wrapper.hpp", "#include \"use.hpp\"\n"},
            {"indirect_using.cpp", "#include \"wrapper.hpp\"\n"
                                   "void test_indirect() { int result = f(); (void)result; }\n"}});
    EXPECT_TRUE(has_edge(
        g, "indirect_using.cpp:test_indirect -references_candidate[heuristic of 1]-> use.hpp:a::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppOutsideDirectives) {
    // Case 2: transitive directives from files outside the TU do not contribute targets
    CodeGraph g;
    test::load(g, {{"test_a.hpp", "namespace a { int f(); }\n"},
                   {"test_b.hpp", "namespace b { int g(); }\n"},
                   {"outside.cpp", "#include \"test_a.hpp\"\n"
                                   "using namespace b;\n"
                                   "void test_outside() { int x = f(); (void)x; }\n"}});
    // Only a::f should be reachable (via transitive include)
    EXPECT_TRUE(has_edge(
        g, "outside.cpp:test_outside -references_candidate[heuristic of 1]-> test_a.hpp:a::f"))
        << test::reference_edges(g);
    // b::g should NOT be reachable because test_b.hpp is not included
    EXPECT_FALSE(has_edge(
        g, "outside.cpp:test_outside -references_candidate[heuristic of 1]-> test_b.hpp:b::g"))
        << test::reference_edges(g);
}

TEST(Resolve, CppNamespaceAliases) {
    // Case 3: namespace aliases in directives and qualified calls
    CodeGraph g;
    test::load(g, {{"filesystem.hpp", "namespace fs { int f(); }\n"},
                   {"aliases.cpp", "#include \"filesystem.hpp\"\n"
                                   "namespace fs = std::filesystem;\n"
                                   "using namespace fs;\n"
                                   "void test_aliases() { int x = fs::f(); (void)x; }\n"}});
    EXPECT_TRUE(has_edge(
        g, "aliases.cpp:test_aliases -references_candidate[heuristic of 1]-> filesystem.hpp:fs::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppInlineNamespaces) {
    // Case 4: inline namespaces
    CodeGraph g;
    test::load(g, {{"inline_ns.hpp", "namespace a { inline namespace v1 { int f(); } }\n"},
                   {"inline.cpp", "#include \"inline_ns.hpp\"\n"
                                  "void test_inline() { int x = a::f(); (void)x; }\n"}});
    EXPECT_TRUE(has_edge(
        g, "inline.cpp:test_inline -references_candidate[heuristic of 1]-> inline_ns.hpp:a::v1::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppADL) {
    // Case 5: argument-dependent lookup
    CodeGraph g;
    test::load(g, {{"arg_directive.hpp", "namespace arg { struct T {}; int f(const T&); }\n"},
                   {"adl.cpp", "#include \"arg_directive.hpp\"\n"
                               "void call_f() { arg::T t; f(t); }\n"}});
    // The resolver should treat f(t) as a name-only guess (candidate),
    // NOT perform full ADL resolution.
    EXPECT_TRUE(has_edge(
        g, "adl.cpp:call_f -references_candidate[heuristic of 1]-> arg_directive.hpp:arg::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppClassUsing) {
    // Case 6: class member using declarations (using Base::f;) and using-enum (using enum E;)
    CodeGraph g;
    test::load(
        g,
        {{"base.hpp",
          "namespace base { enum class E { Val1, Val2 }; struct Base { int f(); int val; }; }\n"},
         {"derived.hpp", "namespace derived { using base::Base::f; using enum base::E; struct "
                         "Derived : base::Base { int g(); }; }\n"},
         {"class_using.cpp", "#include \"base.hpp\"\n"
                             "#include \"derived.hpp\"\n"
                             "void test_class_using() { derived::Derived d; int x = d.f(); "
                             "(void)x; derived::E e = derived::E::Val1; (void)e; }\n"}});
    // using Base::f should make f visible in derived scope
    EXPECT_TRUE(has_edge(g, "class_using.cpp:test_class_using -references_candidate[heuristic of "
                            "1]-> base.hpp:base::Base::f"))
        << test::reference_edges(g);
    // using enum should bring Val1, Val2 into derived scope
    EXPECT_TRUE(has_edge(g, "class_using.cpp:test_class_using -references_candidate[heuristic of "
                            "1]-> base.hpp:base::E::Val1"))
        << test::reference_edges(g);
}

TEST(Resolve, CppLambdas) {
    // Case 7: block-scope reach inside lambdas and nested classes
    CodeGraph g;
    test::load(g, {{"outer_ns.hpp", "namespace outer { int f(); }\n"},
                   {"lambdas.cpp",
                    "#include \"outer_ns.hpp\"\n"
                    "void test_lambdas() { using namespace outer; auto lambda1 = []() { return "
                    "f(); }; struct NestedInsideLambda { void method() { return f(); } }; auto "
                    "lambda2 = []() { struct NestedInLambda { int f(); }; }; }\n"}});
    // The using directive in the enclosing function applies to lambda body by position
    EXPECT_TRUE(has_edge(
        g,
        "lambdas.cpp:test_lambdas -references_candidate[heuristic of 1]-> outer_ns.hpp:outer::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppIllformedClassBody) {
    // Case 8: using namespace inside class body (ill-formed C++)
    // The ill-formed using directive should not produce a false certain edge;
    // ambiguous targets remain candidates.
    CodeGraph g;
    test::load(g, {{"illformed_base.hpp", "namespace lib { struct Store {}; }\n"},
                   {"illformed_class.hpp", "class MyClass { public: };\n"},
                   {"illformed.cpp", "#include \"illformed_base.hpp\"\n"
                                     "#include \"illformed_class.hpp\"\n"
                                     "namespace app { struct Store {}; }\n"
                                     "void test_illformed() { lib::Store s; (void)s; }\n"}});
    // Even though using namespace lib in class body is ill-formed,
    // the resolver should not produce a certain edge - only candidates.
    EXPECT_TRUE(has_edge(g, "illformed.cpp:test_illformed -references_candidate[heuristic of 1]-> "
                            "illformed_base.hpp:lib::Store"))
        << test::reference_edges(g);
    // Ambiguous target (app::Store) should also remain a candidate
    EXPECT_TRUE(has_edge(g, "illformed.cpp:test_illformed -references_candidate[heuristic of 1]-> "
                            "illformed.cpp:app::Store"))
        << test::reference_edges(g);
    // No certain edge should be produced
    EXPECT_FALSE(has_edge(g, "illformed.cpp:test_illformed -references[resolved]->"))
        << test::reference_edges(g);
}

} // namespace
