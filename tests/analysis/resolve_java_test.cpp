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

TEST(Resolve, JavaStaticImportsCollectCandidatesAcrossOwners) {
    for (const auto* imported : {"run", "*"}) {
        SCOPED_TRACE(imported);
        CodeGraph g;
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

TEST(Resolve, JavaStaticImportsDoNotInheritInterfaceMethods) {
    for (const auto* imported : {"run", "*"}) {
        SCOPED_TRACE(imported);
        CodeGraph g;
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
        CodeGraph g;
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
                                           "public static void run() {} static void run(char c) {} "
                                           "protected static void run(boolean b) {} }"}});
        EXPECT_TRUE(has_edge(g, "src/app/Main.java:Main.go -calls_candidate[heuristic of 2]-> "
                                "src/p/Base.java:Base.run"))
            << test::reference_edges(g);
    }
}

TEST(Resolve, JavaStaticImportsDoNotRecoverPackageMembersAcrossAPackageBoundary) {
    for (const auto* imported : {"run", "*"}) {
        SCOPED_TRACE(imported);
        CodeGraph g;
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

} // namespace
