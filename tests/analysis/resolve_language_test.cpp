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

// A using-directive names a namespace; a class of that namespace reached
// through the include chain is certain. Keep the alternatives when the
// translation-unit lookup is incomplete or ambiguous.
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
    EXPECT_TRUE(
        has_edge(g, "actual.cpp:actual -references[resolved]-> store.hpp:lib::detail::Store"));
    EXPECT_FALSE(has_edge(
        g, "actual.cpp:actual -references_candidate[heuristic of 2]-> unrelated.hpp:app::Store"));
    for (const std::string_view from :
         {"unseen.cpp:unseen", "late.cpp:late", "sibling.cpp:outside", "competing.cpp:competing"}) {
        SCOPED_TRACE(from);
        EXPECT_TRUE(has_edge(
            g, std::string(from) +
                   " -references_candidate[heuristic of 2]-> store.hpp:lib::detail::Store"));
        EXPECT_TRUE(
            has_edge(g, std::string(from) +
                            " -references_candidate[heuristic of 2]-> unrelated.hpp:app::Store"));
    }
}

// A global-scope using-directive sees the namespace of an included header,
// even though the header's export table holds no namespaced definitions and
// the same-file proof rejects any source containing '#'. Competing or absent
// includes keep every alternative, as above.
TEST(Resolve, CppGlobalScopeUsingDirectiveResolvesThroughInclude) {
    CodeGraph g;
    test::load(g, {{"widget.hpp", "namespace app {\n"
                                  "class Widget { public: int size() const { return 0; } };\n"
                                  "}\n"},
                   {"other.hpp", "namespace other { class Widget {}; }\n"},
                   {"use.cpp", "#include \"widget.hpp\"\n"
                               "using namespace app;\n"
                               "int measure(const Widget& w) { return w.size(); }\n"},
                   {"no_include.cpp", "using namespace app;\n"
                                      "int measure(const Widget& w) { return 0; }\n"}});
    EXPECT_TRUE(has_edge(g, "use.cpp:measure -references[resolved]-> widget.hpp:app::Widget"))
        << testing::PrintToString(g.dump_edges());
    EXPECT_FALSE(has_edge(g, "use.cpp:measure -references_candidate[heuristic of 2]-> "
                             "other.hpp:other::Widget"));
    EXPECT_FALSE(has_edge(g, "no_include.cpp:measure -references[resolved]-> "
                             "widget.hpp:app::Widget"));
}

TEST(Resolve, CppIncludedNamespaceDoesNotOverrideLocalOrLateInclude) {
    CodeGraph g;
    test::load(g, {{"widget.hpp", "namespace app { class Widget {}; }\n"},
                   {"local.cpp", "#include \"widget.hpp\"\nusing namespace app;\n"
                                 "class Widget {}; void local(Widget&) {}\n"},
                   {"late_include.cpp", "namespace app {} class Widget {};\n"
                                        "using namespace app; void early(Widget&) {}\n"
                                        "#include \"widget.hpp\"\n"},
                   {"late_only.cpp", "namespace app {}\n"
                                     "using namespace app; void early(Widget&) {}\n"
                                     "#include \"widget.hpp\"\n"}});
    for (const auto* source :
         {"local.cpp:local", "late_include.cpp:early", "late_only.cpp:early"}) {
        EXPECT_FALSE(
            has_edge(g, std::string(source) + " -references[resolved]-> widget.hpp:app::Widget"))
            << test::reference_edges(g);
    }
    EXPECT_TRUE(
        has_edge(g, "late_include.cpp:early -references[resolved]-> late_include.cpp:Widget"))
        << test::reference_edges(g);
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

TEST(Resolve, CppIncludedNamespaceVisibilityRegression) {
    CodeGraph g;
    test::load(g, {{"store.hpp", std::string(1024, '\n') +
                                     "\nnamespace lib { class Store { public: int size(); }; }\n"},
                   {"main.cpp", "#include \"store.hpp\"\nusing namespace lib;\n"
                                "void run(const Store&) {}\n"},
                   {"other.hpp", "namespace other { class Store {}; }\n"}});
    const std::string edge = "main.cpp:run -references[resolved]-> store.hpp:lib::Store";
    EXPECT_TRUE(has_edge(g, edge)) << test::reference_edges(g);
    test::feed(g, "main.cpp",
               "namespace lib {}\nusing namespace lib;\n"
               "void run(const Store&) {}\n#include \"store.hpp\"\n");
    g.settle();
    EXPECT_FALSE(has_edge(g, edge)) << test::reference_edges(g);
}

TEST(Resolve, CppLocalDeclarationShadowsIncludedNamespaceType) {
    CodeGraph g;
    test::load(g, {{"store.hpp", "namespace lib { class Store {}; }\n"},
                   {"local.cpp", "#include \"store.hpp\"\nnamespace { using namespace lib;\n"
                                 "class Store {}; void run(const Store&) {} }\n"}});
    EXPECT_FALSE(has_edge(g, "local.cpp:run -references[resolved]-> store.hpp:lib::Store"))
        << test::reference_edges(g);
}

TEST(Resolve, CppReceiverProofDoesNotEscapeItsSignatureScope) {
    CodeGraph g;
    test::load(g, {{"store.hpp", "namespace lib { class Store { public: int size(); }; }\n"},
                   {"other.hpp", "namespace other { class Store { public: int size(); }; }\n"},
                   {"main.cpp", "#include \"store.hpp\"\nnamespace { using namespace lib;\n"
                                "int inside(const Store& s) { return s.size(); } }\n"
                                "int outside(const Store& s) { return s.size(); }\n"}});
    EXPECT_TRUE(has_edge(g, "main.cpp:inside -calls[heuristic]-> store.hpp:lib::Store::size"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "main.cpp:outside -calls[heuristic]-> store.hpp:lib::Store::size"))
        << test::reference_edges(g);
}

} // namespace
