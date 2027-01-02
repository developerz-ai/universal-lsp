#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;

bool has_edge(const CodeGraph& g, const std::string& line) {
    const auto edges = g.dump_edges();
    return std::ranges::find(edges, line) != edges.end();
}

TEST(Resolve, JavaStaticImportsCollectCandidatesAcrossOwners) {
    for (const auto* imported : {"run", "*"}) {
        SCOPED_TRACE(imported);
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"src/p/A.java", "package p; public class A { "
                                        "public static void run(int value) {} }"},
                       {"src/p/B.java", "package p; public class B { "
                                        "public static void run(String value) {} }"},
                       {"src/app/Main.java", std::string("package app; import static p.A.") +
                                                 imported + "; import static p.B." + imported +
                                                 "; class Main { void go() { run(\"x\"); } }"}});
        for (const auto* owner : {"A", "B"}) {
            EXPECT_TRUE(has_edge(g, std::string("src/app/Main.java:Main.go "
                                                "-calls_candidate[heuristic of 2]-> src/p/") +
                                        owner + ".java:" + owner + ".run"))
                << test::reference_edges(g);
        }
    }
}

// `record Point(int x)` makes `x()`: who calls that uses the component.
TEST(Resolve, JavaACallOfARecordsAccessorIsOfTheComponent) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(
        g,
        {{"src/p/Point.java", "package p; public record Point(int x, int... rest) "
                              "implements Comparable<Point> {\n"
                              "  int sum() { return x() + this.x() + rest().length; }\n"
                              "  public int compareTo(Point other) { return other.x(); }\n}\n"},
         {"src/p/Line.java", "package p; public record Line(Point start) {\n"
                             "  int left() { return start().x(); }\n}\n"},
         {"src/p/Shape.java", "package p; public interface Shape { int area(); }\n"},
         {"src/p/Square.java", "package p; public record Square(int area) implements Shape {}\n"},
         {"src/p/Box.java", "package p; public class Box extends lib.Holder {\n  int size;\n"
                            "  int twice() { return size() * 2; }\n}\n"},
         {"src/app/Main.java", "package app; import p.*; class Main {\n"
                               "  int go(Point p) { return p.x(); }\n"
                               "  int more(Point p) { return p.x(1); }\n"
                               "  int far(Line line) { return line.start().x(); }\n"
                               "  int of(Square s) { return s.area(); }\n}\n"}});
    const std::string x = " -calls[resolved]-> src/p/Point.java:Point.x";
    for (const std::string from :
         {"src/p/Point.java:Point.sum", "src/p/Point.java:Point.compareTo",
          "src/p/Line.java:Line.left", "src/app/Main.java:Main.go", "src/app/Main.java:Main.far"}) {
        EXPECT_TRUE(has_edge(g, from + x)) << from << "\n" << test::reference_edges(g);
    }
    const auto edges = test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "src/p/Point.java:Point.sum -calls[resolved]-> "
                            "src/p/Point.java:Point.rest"))
        << edges;
    for (const std::string from : {"src/p/Line.java:Line.left", "src/app/Main.java:Main.far"}) {
        EXPECT_TRUE(has_edge(g, from + " -calls[resolved]-> src/p/Line.java:Line.start")) << edges;
    }
    EXPECT_TRUE(has_edge(g, "src/app/Main.java:Main.of -calls[resolved]-> "
                            "src/p/Square.java:Square.area"))
        << edges;
    EXPECT_TRUE(has_edge(g, "src/p/Square.java:Square.area -overrides[resolved]-> "
                            "src/p/Shape.java:Shape.area"))
        << "who asks for the interface's finds the call\n"
        << edges;
    EXPECT_EQ(edges.find("Main.more -calls"), std::string::npos) << "an accessor takes nothing\n"
                                                                 << edges;
    EXPECT_EQ(edges.find("Box.twice -calls"), std::string::npos)
        << "a field makes no method: that is the library's\n"
        << edges;
}

// A variable is no function: `item()` is the method, whatever else is called `item` there.
TEST(Resolve, JavaABareCallIsOfNoVariable) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"Near.java", "class Near { void show() {} }\n"},
                   {"Far.java", "class Far { void show() {} }\n"},
                   {"Desk.java", "class Desk {\n  Far item;\n  Near item() { return null; }\n"
                                 "  void field() { item().show(); }\n"
                                 "  void local() { Far item = null; item().show(); }\n"
                                 "  void given(Far item) { item().show(); }\n"
                                 "  void held(Far item) { var near = item(); near.show(); }\n"
                                 "  void itself() { var item = item(); item.show(); }\n}\n"}});
    for (const std::string from : {"field", "local", "given", "held", "itself"}) {
        EXPECT_TRUE(
            has_edge(g, "Desk.java:Desk." + from + " -calls[resolved]-> Near.java:Near.show"))
            << from << "\n"
            << test::reference_edges(g);
    }
}

TEST(Resolve, JavaStaticImportsDoNotInheritInterfaceMethods) {
    for (const auto* imported : {"run", "*"}) {
        SCOPED_TRACE(imported);
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(
            g, {{"src/p/I.java", "package p; public interface I { static void run() {} }"},
                {"src/p/Child.java", "package p; public class Child implements I { "
                                     "public static void run(int value) {} }"},
                {"src/app/Main.java", std::string("package app; import static p.Child.") +
                                          imported + "; class Main { void go() { run(1); } }"},
                {"src/app/Direct.java", std::string("package app; import static p.I.") + imported +
                                            "; class Direct { void go() { run(); } }"}});
        EXPECT_TRUE(
            has_edge(g, "src/app/Main.java:Main.go -calls[resolved]-> src/p/Child.java:Child.run"))
            << test::reference_edges(g);
        EXPECT_TRUE(
            has_edge(g, "src/app/Direct.java:Direct.go -calls[resolved]-> src/p/I.java:I.run"))
            << test::reference_edges(g);
    }
}

TEST(Resolve, JavaStaticImportsFollowMemberAccessibility) {
    for (const auto* imported : {"run", "*"}) {
        SCOPED_TRACE(imported);
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        const auto caller = [imported](std::string_view package, std::string_view cls) {
            return "package " + std::string(package) + "; import static p.Child." + imported +
                   "; class " + std::string(cls) + " { void go() { run(1); } }";
        };
        test::load(g,
                   {{"src/p/Base.java", "package p; public class Base { "
                                        "private static void run() {} static void run(char c) {} "
                                        "protected static void run(boolean b) {} }"},
                    {"src/p/Child.java", "package p; public class Child extends Base { "
                                         "public static void run(int value) {} }"},
                    {"src/p/Near.java", caller("p", "Near")},
                    {"src/app/Main.java", caller("app", "Main")}});
        EXPECT_TRUE(
            has_edge(g, "src/app/Main.java:Main.go -calls[resolved]-> src/p/Child.java:Child.run"))
            << test::reference_edges(g);
        EXPECT_TRUE(has_edge(g, "src/p/Near.java:Near.go -calls_candidate[heuristic of 3]-> "
                                "src/p/Child.java:Child.run"))
            << test::reference_edges(g);
        test::load(g, {{"src/p/Base.java", "package p; public class Base { "
                                           "public static void run(long v) {} "
                                           "static void run(char c) {} "
                                           "protected static void run(boolean b) {} }"}});
        EXPECT_TRUE(has_edge(g, "src/app/Main.java:Main.go -calls_candidate[heuristic of 2]-> "
                                "src/p/Base.java:Base.run"))
            << test::reference_edges(g);
    }
}

TEST(Resolve, JavaStaticImportsDoNotRecoverPackageMembersAcrossAPackageBoundary) {
    for (const auto* imported : {"run", "*"}) {
        SCOPED_TRACE(imported);
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g,
                   {{"src/p/Base.java", "package p; public class Base { "
                                        "static void run() {} }"},
                    {"src/q/Middle.java", "package q; import p.Base; "
                                          "public class Middle extends Base {}"},
                    {"src/p/Child.java", "package p; import q.Middle; "
                                         "public class Child extends Middle { "
                                         "public static void run(int value) {} }"},
                    {"src/p/Main.java", std::string("package p; import static p.Child.") +
                                            imported + "; class Main { void go() { run(1); } }"}});
        EXPECT_TRUE(
            has_edge(g, "src/p/Main.java:Main.go -calls[resolved]-> src/p/Child.java:Child.run"))
            << test::reference_edges(g);
    }
}

TEST(Resolve, JavaStaticImportsCheckTheOwnerAndItsEnclosingTypes) {
    for (const auto* imported : {"run", "*"}) {
        SCOPED_TRACE(imported);
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        const auto caller = [imported](std::string_view package, std::string_view owner) {
            return "package " + std::string(package) + "; import static p." + std::string(owner) +
                   "." + imported + "; class Main { void go() { run(); } }";
        };
        test::load(g,
                   {{"src/p/Tools.java", "package p; class Tools { public static void run() {} }"},
                    {"src/p/Outer.java", "package p; class Outer { public static class Nested { "
                                         "public static void run() {} } }"},
                    {"src/p/Main.java", caller("p", "Tools")},
                    {"src/app/Main.java", caller("app", "Tools")}});
        EXPECT_TRUE(
            has_edge(g, "src/p/Main.java:Main.go -calls[resolved]-> src/p/Tools.java:Tools.run"))
            << test::reference_edges(g);
        EXPECT_FALSE(
            has_edge(g, "src/app/Main.java:Main.go -calls[resolved]-> src/p/Tools.java:Tools.run"))
            << test::reference_edges(g);
        test::load(g, {{"src/app/Main.java", caller("app", "Outer.Nested")}});
        const std::string nested =
            "src/app/Main.java:Main.go -calls[resolved]-> src/p/Outer.java:Outer.Nested.run";
        EXPECT_FALSE(has_edge(g, nested)) << test::reference_edges(g);
        test::load(
            g, {{"src/p/Outer.java", "package p; public class Outer { public static class Nested { "
                                     "public static void run() {} } }"}});
        EXPECT_TRUE(has_edge(g, nested)) << test::reference_edges(g);
        test::load(g, {{"src/p/Outer.java",
                        "package p; public class Outer { private static class Nested { "
                        "public static void run() {} } }"}});
        EXPECT_FALSE(has_edge(g, nested)) << test::reference_edges(g);
    }
}

TEST(Resolve, JavaNamedStaticImportsKeepIndexedCandidatesAlongsideExternalOverloads) {
    for (const bool indexed_first : {false, true}) {
        SCOPED_TRACE(indexed_first);
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        const std::string indexed = "import static p.Tools.max; ";
        const std::string external = "import static java.lang.Math.max; ";
        test::load(g,
                   {{"src/p/Tools.java", "package p; public class Tools { "
                                         "public static void max(String value) {} }"},
                    {"src/app/Main.java",
                     "package app; " + (indexed_first ? indexed + external : external + indexed) +
                         "class Main { void go() { max(\"x\"); } }"}});
        EXPECT_TRUE(has_edge(g, "src/app/Main.java:Main.go -calls_candidate[heuristic of 1]-> "
                                "src/p/Tools.java:Tools.max"))
            << test::reference_edges(g);
    }
}

TEST(Resolve, JavaStaticImportCallsKeepNamedAndWildcardCandidatesThatTakeAsMany) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(
        g, {{"src/p/A.java", "package p; public class A { public static void run(String s) {} }"},
            {"src/p/B.java", "package p; public class B { public static void run(int x) {} }"},
            {"src/app/Main.java", "package app; import static p.A.run; import static p.B.*; "
                                  "class Main { void go() { run(1); } }"}});
    for (const auto* owner : {"A", "B"}) {
        EXPECT_TRUE(has_edge(g, std::string("src/app/Main.java:Main.go "
                                            "-calls_candidate[heuristic of 2]-> src/p/") +
                                    owner + ".java:" + owner + ".run"))
            << test::reference_edges(g);
    }
}

TEST(Resolve, JavaNamedStaticImportShadowsWildcardWithTheSameParameters) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"src/p/A.java", "package p; public class A { public static void run(int x) {} }"},
                {"src/p/B.java", "package p; public class B { public static void run(int y) {} }"},
                {"src/app/Main.java", "package app; import static p.B.*; import static p.A.run; "
                                      "class Main { void go() { run(1); } }"}});
    EXPECT_TRUE(has_edge(g, "src/app/Main.java:Main.go -calls[resolved]-> src/p/A.java:A.run"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(
        g, "src/app/Main.java:Main.go -calls_candidate[heuristic of 2]-> src/p/B.java:B.run"));
}

TEST(Resolve, JavaNamedStaticImportKeepsWildcardWithUnknownParameterType) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/p/A.java", "package p; import left.*; public class A { "
                                    "public static void run(Value x) {} }"},
                   {"src/p/B.java", "package p; import right.*; public class B { "
                                    "public static void run(Value y) {} }"},
                   {"src/app/Main.java", "package app; import static p.A.run; import static p.B.*; "
                                         "class Main { void go() { run(null); } }"}});
    for (const auto* owner : {"A", "B"}) {
        EXPECT_TRUE(has_edge(g, std::string("src/app/Main.java:Main.go "
                                            "-calls_candidate[heuristic of 2]-> src/p/") +
                                    owner + ".java:" + owner + ".run"))
            << test::reference_edges(g);
    }
}

TEST(Resolve, JavaSingleIdentifierWildcardImportsPackageTypes) {
    constexpr std::string_view source = "package app; import p.*; class Main extends Base {}";
    const auto facts = test::extract("java", source);
    ASSERT_EQ(facts.imports.size(), 1U);
    EXPECT_EQ(facts.str(facts.imports.spec.front()), "p.*");

    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/p/Base.java", "package p; public class Base {}"},
                   {"src/app/Main.java", std::string(source)}});
    EXPECT_TRUE(has_edge(g, "src/app/Main.java:Main -extends[resolved]-> src/p/Base.java:Base"))
        << test::reference_edges(g);
}

TEST(Resolve, JavaExternalStaticWildcardsKeepIndexedCallsUncertain) {
    for (const auto* spec : {"max", "*"}) {
        SCOPED_TRACE(spec);
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(
            g, {{"src/p/Tools.java", "package p; public class Tools { "
                                     "public static void max(String value) {} }"},
                {"src/app/Main.java", std::string("package app; import static p.Tools.") + spec +
                                          "; import static java.lang.Math.*; "
                                          "class Main { void go() { max(1, 2); } }"}});
        EXPECT_TRUE(has_edge(g, "src/app/Main.java:Main.go -calls_candidate[heuristic of 1]-> "
                                "src/p/Tools.java:Tools.max"))
            << test::reference_edges(g);
    }
}

TEST(Resolve, JavaStaticImportsHideOnlyProvenExternalParameterTypes) {
    for (const auto* spec : {"run", "*"}) {
        SCOPED_TRACE(spec);
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(
            g, {{"src/p/Base.java", "package p; public class Base { "
                                    "public static void run(String x) {} }"},
                {"src/p/Child.java", "package p; public class Child extends Base { "
                                     "public static void run(String renamed) {} }"},
                {"src/app/Main.java", std::string("package app; import static p.Child.") + spec +
                                          "; class Main { void go() { run(\"x\"); } }"}});
        const std::string direct =
            "src/app/Main.java:Main.go -calls[resolved]-> src/p/Child.java:Child.run";
        EXPECT_TRUE(has_edge(g, direct)) << test::reference_edges(g);
        test::load(g,
                   {{"src/p/Child.java", "package p; public class Child extends Base { "
                                         "public static void run(java.lang.String renamed) {} }"}});
        EXPECT_TRUE(has_edge(g, direct)) << test::reference_edges(g);
        test::load(g, {{"src/p/Child.java", "package p; import external.String; "
                                            "public class Child extends Base { "
                                            "public static void run(String different) {} }"}});
        EXPECT_TRUE(has_edge(g, "src/app/Main.java:Main.go -calls_candidate[heuristic of 2]-> "
                                "src/p/Base.java:Base.run"))
            << test::reference_edges(g);
        test::load(g, {{"src/p/Child.java", "package p; import external.*; "
                                            "public class Child extends Base { "
                                            "public static void run(String unknown) {} }"}});
        EXPECT_TRUE(has_edge(g, "src/app/Main.java:Main.go -calls_candidate[heuristic of 2]-> "
                                "src/p/Base.java:Base.run"))
            << test::reference_edges(g);
        test::load(
            g, {{"src/p/Base.java", "package p; import external.Payload; "
                                    "public class Base { public static void run(Payload x) {} }"},
                {"src/p/Child.java", "package p; import external.Payload; "
                                     "public class Child extends Base { "
                                     "public static void run(Payload renamed) {} }"}});
        EXPECT_TRUE(has_edge(g, direct)) << test::reference_edges(g);
    }
}

// A case label names a constant whenever the selector's type is a constant type,
// however its name is spaced, and a local hides it only from its own declarator on.
TEST(Resolve, JavaCaseLabelsReadTheFieldTheSelectorAllows) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/a/Use.java",
                    "package a;\nclass Use {\n  static final int MAX = 1;\n"
                    "  void spaced(java . lang . Integer n) { switch (n) { case MAX -> {} "
                    "default -> {} } }\n"
                    "  int later(int n) { final int first = switch (n) { case MAX -> 1; "
                    "default -> 0; }, MAX = 2; return first + MAX; }\n}\n"}});
    for (const auto* from : {"spaced", "later"}) {
        EXPECT_TRUE(has_edge(g, std::string("src/a/Use.java:Use.") + from +
                                    " -reads[resolved]-> src/a/Use.java:Use.MAX"))
            << test::reference_edges(g);
    }
}

// A simple `Integer` is java.lang's only when nothing in the package shadows it: the
// package's `enum Integer` wins over java.lang's on-demand import, and its labels are
// its constants. A single-type import of java.lang.Integer wins over the package's:
// then nothing proves the label, and it is a candidate, never a certain constant.
TEST(Resolve, JavaCaseLabelsOfASimpleBoxedNameFollowWhatTheNameMeans) {
    for (const bool here : {true, false}) {
        for (const bool imported : {false, true}) {
            if (here && imported) {
                continue; // the import and the file's own `Integer` clash: no Java program
            }
            SCOPED_TRACE(std::to_string(here) + std::to_string(imported));
            const std::string shadow = "enum Integer { RED }\n";
            std::string use = "package a;\n";
            use.append(imported ? "import java.lang.Integer;\n" : "")
                .append(here ? shadow : "")
                .append(
                    "class Use {\n  static final int RED = 2;\n"
                    "  void local(Integer n) { final int RED = 1; "
                    "switch (n) { case RED -> {} default -> {} } }\n"
                    "  void field(Integer n) { switch (n) { case RED -> {} default -> {} } }\n}\n");
            std::string other = "package a;\n";
            other.append(here ? "" : "public ").append(here ? "" : shadow);
            CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
            test::load(g, {{"src/a/Use.java", use}, {"src/a/Other.java", other}});
            const auto edge = [](std::string line, std::string_view kind, std::string_view to) {
                return line.append(kind).append(to);
            };
            const auto red =
                std::string(here ? "src/a/Use.java" : "src/a/Other.java").append(":Integer.RED");
            for (const auto* from : {"local", "field"}) {
                const auto caller = std::string("src/a/Use.java:Use.").append(from);
                // With the import, java.lang's Integer: nothing proves the label.
                EXPECT_EQ(has_edge(g, edge(caller, " -reads_candidate[heuristic of 2]-> ", red)),
                          imported)
                    << test::reference_edges(g);
                EXPECT_EQ(has_edge(g, edge(caller, " -reads[resolved]-> ", red)), !imported)
                    << test::reference_edges(g);
                EXPECT_FALSE(
                    has_edge(g, edge(caller, " -reads[resolved]-> ", "src/a/Use.java:Use.RED")))
                    << test::reference_edges(g);
            }
        }
    }
}

// An enhanced for's variable is in scope in its body, not in the iterable it reads.
TEST(Resolve, JavaEnhancedForVariableStartsAtItsBody) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/a/Color.java", "package a;\npublic enum Color { RED }\n"},
                   {"src/a/Use.java",
                    "package a;\nclass Use {\n  static final int RED = 1;\n  Color color;\n"
                    "  void f() { for (int color : switch (color) { case RED -> new int[0]; "
                    "default -> new int[0]; }) {} }\n}\n"}});
    EXPECT_TRUE(has_edge(g, "src/a/Use.java:Use.f -reads[resolved]-> src/a/Color.java:Color.RED"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "src/a/Use.java:Use.f -reads[resolved]-> src/a/Use.java:Use.RED"))
        << test::reference_edges(g);
}

// A label's constants are looked for among the selector language's: rows of
// the name in any other language are never read, however many there are.
std::uint64_t case_label_work(int foreign) {
    std::map<std::string, std::string> files;
    for (int i = 0; i < foreign; ++i) {
        files["src/m" + std::to_string(i) + ".rs"] = "pub const RED: u8 = 1;\n";
    }
    std::string use = "package a;\nclass Use {\n  int next() { return 0; }\n";
    for (int i = 0; i < 20; ++i) {
        use += "  void f" + std::to_string(i) + "() { switch (next()) { case RED: } }\n";
    }
    files["src/a/Use.java"] = use + "}\n";
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return g.resolver().stats().candidates_examined;
}

TEST(Resolve, JavaCaseLabelsNeverScanAnotherLanguagesConstants) {
    EXPECT_EQ(case_label_work(400), case_label_work(0));
}

// A variable is no class called the same, whatever says its type.
TEST(Resolve, JavaALocalIsNoTypeOfItsName) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"tools.java", "class tools { static int pick(int n) { return n; } }\n"},
                {"Use.java", "class Use {\n"
                             "  int parameter(Rows tools) { return tools.pick(1); }\n"
                             "  int held(Rows r) { var tools = r; return tools.pick(2); }\n"
                             "  int meant() { return tools.pick(3); }\n}\n"
                             "class Base { protected Rows tools; }\n"
                             "class Low extends Base { int own() { return tools.pick(4); } }\n"}});
    for (const auto& edge : g.dump_edges()) {
        EXPECT_EQ(edge.find("-calls[resolved]->") != std::string::npos,
                  edge.starts_with("Use.java:Use.meant -calls"))
            << edge;
    }
    EXPECT_TRUE(has_edge(g, "Use.java:Use.meant -calls[resolved]-> tools.java:tools.pick"))
        << test::reference_edges(g);
}

} // namespace
