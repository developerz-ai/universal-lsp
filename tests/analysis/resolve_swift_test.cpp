// Swift modules (resolve/imports_swift.cpp): `import Geometry` reaches the
// target's files under SwiftPM's layout, and a target's files see each other
// without importing. Any other layout keeps workspace-wide names.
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

constexpr const char* kUse = "import Geometry\nfunc use() { Circle() }\n";

TEST(SwiftModules, AnImportReachesEveryFileOfItsTarget) {
    CodeGraph g;
    test::load(g, {{"Sources/Geometry/Round/Circle.swift", "public struct Circle {}\n"},
                   {"Sources/Other/Circle.swift", "public struct Circle {}\n"},
                   {"Sources/App/main.swift", kUse}});
    EXPECT_TRUE(has_edge(
        g, "Sources/App/main.swift -imports[resolved]-> Sources/Geometry/Round/Circle.swift"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "Sources/App/main.swift:use -calls[resolved]-> "
                            "Sources/Geometry/Round/Circle.swift:Circle"))
        << test::reference_edges(g);
    EXPECT_EQ(test::reference_edges(g).find("Sources/Other"), std::string::npos);
}

TEST(SwiftModules, ATargetsFilesSeeEachOther) {
    CodeGraph g;
    test::load(g, {{"Sources/App/Models/Circle.swift", "struct Circle {}\n"},
                   {"Sources/Other/Circle.swift", "struct Circle {}\n"},
                   {"Sources/App/Views/Use.swift", "func use() { Circle() }\n"}});
    EXPECT_TRUE(has_edge(g, "Sources/App/Views/Use.swift:use -calls[resolved]-> "
                            "Sources/App/Models/Circle.swift:Circle"))
        << test::reference_edges(g);
}

TEST(SwiftModules, OwnDeclarationsShadowImportedOnes) {
    CodeGraph g;
    test::load(g, {{"Sources/Geometry/Circle.swift", "public struct Circle {}\n"},
                   {"Sources/App/Circle.swift", "struct Circle {}\n"},
                   {"Sources/App/main.swift", kUse}});
    EXPECT_TRUE(has_edge(
        g, "Sources/App/main.swift:use -calls[resolved]-> Sources/App/Circle.swift:Circle"))
        << test::reference_edges(g);
}

TEST(SwiftModules, AnotherFilesPrivateDeclarationIsNotSeen) {
    CodeGraph g;
    test::load(g, {{"Sources/App/One.swift", "private func help() {}\n"},
                   {"Sources/App/Two.swift", "func help() {}\n"},
                   {"Sources/App/main.swift", "func use() { help() }\n"}});
    EXPECT_TRUE(
        has_edge(g, "Sources/App/main.swift:use -calls[resolved]-> Sources/App/Two.swift:help"))
        << test::reference_edges(g);
}

// `extension Circle { struct Box }` declares Circle.Box, never a bare Box.
TEST(SwiftModules, AnExtensionsNestedTypeIsNotTopLevel) {
    CodeGraph g;
    test::load(
        g, {{"Sources/App/Circle.swift", "struct Circle {}\nextension Circle { struct Box {} }\n"},
            {"Sources/App/main.swift", "func use() { Box() }\n"}});
    EXPECT_FALSE(has_edge(
        g, "Sources/App/main.swift:use -calls[resolved]-> Sources/App/Circle.swift:Circle.Box"))
        << test::reference_edges(g);
}

TEST(SwiftModules, AModulesNameQualifiesItsTypes) {
    CodeGraph g;
    test::load(g,
               {{"Sources/Geometry/Circle.swift", "public struct Circle {}\n"},
                {"Sources/App/Circle.swift", "struct Circle {}\n"},
                {"Sources/App/main.swift", "import Geometry\nfunc use() { Geometry.Circle() }\n"}});
    EXPECT_TRUE(has_edge(
        g, "Sources/App/main.swift:use -calls[resolved]-> Sources/Geometry/Circle.swift:Circle"))
        << test::reference_edges(g);
}

TEST(SwiftModules, APackagePrefersItsOwnTargetAndNeverGuessesBetweenTwo) {
    const std::string circle = "public struct Circle {}\n";
    CodeGraph own;
    test::load(own, {{"a/Sources/Geometry/Circle.swift", circle},
                     {"b/Sources/Geometry/Circle.swift", circle},
                     {"b/Tests/GeometryTests/Use.swift", kUse}});
    EXPECT_TRUE(has_edge(own, "b/Tests/GeometryTests/Use.swift:use -calls[resolved]-> "
                              "b/Sources/Geometry/Circle.swift:Circle"))
        << test::reference_edges(own);
    CodeGraph two;
    test::load(two, {{"a/Sources/Geometry/Circle.swift", circle},
                     {"b/Sources/Geometry/Circle.swift", circle},
                     {"c/Sources/App/Use.swift", kUse}});
    EXPECT_EQ(test::reference_edges(two).find("[resolved]"), std::string::npos)
        << test::reference_edges(two);
}

TEST(SwiftModules, AFileAddedToATargetReachesItsImporters) {
    CodeGraph g;
    test::load(g, {{"Sources/App/main.swift", kUse}});
    EXPECT_EQ(test::reference_edges(g), "");
    test::load(g, {{"Sources/Geometry/Deep/Round/Circle.swift", "public struct Circle {}\n"}});
    EXPECT_TRUE(has_edge(g, "Sources/App/main.swift:use -calls[resolved]-> "
                            "Sources/Geometry/Deep/Round/Circle.swift:Circle"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "Sources/App/main.swift -imports[resolved]-> "
                            "Sources/Geometry/Deep/Round/Circle.swift"))
        << test::reference_edges(g);
}

TEST(SwiftModules, OutsideTheLayoutAUniqueNameIsOnlyACandidate) {
    CodeGraph g;
    test::load(g, {{"App/Circle.swift", "struct Circle {}\n"},
                   {"App/Use.swift", "func use() { Circle() }\n"}});
    EXPECT_TRUE(
        has_edge(g, "App/Use.swift:use -calls_candidate[heuristic of 1]-> App/Circle.swift:Circle"))
        << test::reference_edges(g);
}

// Two modules each with a Circle: a member belongs to the one in sight.
TEST(SwiftModules, MembersFollowTheModuleOfTheirType) {
    CodeGraph g;
    const std::string circle =
        "public struct Circle {\n  static func make() {}\n  func scale() {}\n}\n";
    test::load(
        g, {{"Sources/Geometry/Circle.swift", circle},
            {"Sources/Shapes/Circle.swift", circle},
            {"Sources/Shapes/Circle+Grow.swift", "extension Circle { func grow() { scale() } }\n"},
            {"Sources/App/main.swift", "import Geometry\nfunc use() { Circle.make() }\n"}});
    EXPECT_TRUE(has_edge(g, "Sources/Shapes/Circle+Grow.swift:Circle.grow -calls[resolved]-> "
                            "Sources/Shapes/Circle.swift:Circle.scale"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "Sources/App/main.swift:use -calls[resolved]-> "
                            "Sources/Geometry/Circle.swift:Circle.make"))
        << test::reference_edges(g);
}

TEST(SwiftModules, AnInheritedCallCrossesFiles) {
    CodeGraph g;
    test::load(
        g, {{"Sources/App/Base.swift", "class Base { func audit() {} }\n"},
            {"Sources/App/Derived.swift", "class Derived: Base { func save() { audit() } }\n"}});
    EXPECT_TRUE(has_edge(g, "Sources/App/Derived.swift:Derived.save -calls[resolved]-> "
                            "Sources/App/Base.swift:Base.audit"))
        << test::reference_edges(g);
}

} // namespace
