// Swift modules (resolve/imports_swift.cpp): `import Geometry` reaches the
// target's files under SwiftPM's layout, and a target's files see each other
// without importing. Any other layout keeps workspace-wide names.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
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
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"Sources/App/Models/Circle.swift", "struct Circle {}\n"},
                   {"Sources/Other/Circle.swift", "struct Circle {}\n"},
                   {"Sources/App/Views/Use.swift", "func use() { Circle() }\n"}});
    EXPECT_TRUE(has_edge(g, "Sources/App/Views/Use.swift:use -calls[resolved]-> "
                            "Sources/App/Models/Circle.swift:Circle"))
        << test::reference_edges(g);
}

TEST(SwiftModules, OwnDeclarationsShadowImportedOnes) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"Sources/Geometry/Circle.swift", "public struct Circle {}\n"},
                   {"Sources/App/Circle.swift", "struct Circle {}\n"},
                   {"Sources/App/main.swift", kUse}});
    EXPECT_TRUE(has_edge(
        g, "Sources/App/main.swift:use -calls[resolved]-> Sources/App/Circle.swift:Circle"))
        << test::reference_edges(g);
}

TEST(SwiftModules, AnotherFilesPrivateDeclarationIsNotSeen) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"Sources/App/One.swift", "private func help() {}\n"},
                   {"Sources/App/Two.swift", "func help() {}\n"},
                   {"Sources/App/main.swift", "func use() { help() }\n"}});
    EXPECT_TRUE(
        has_edge(g, "Sources/App/main.swift:use -calls[resolved]-> Sources/App/Two.swift:help"))
        << test::reference_edges(g);
}

// `extension Circle { struct Box }` declares Circle.Box, never a bare Box.
TEST(SwiftModules, AnExtensionsNestedTypeIsNotTopLevel) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(
        g, {{"Sources/App/Circle.swift", "struct Circle {}\nextension Circle { struct Box {} }\n"},
            {"Sources/App/main.swift", "func use() { Box() }\n"}});
    EXPECT_FALSE(has_edge(
        g, "Sources/App/main.swift:use -calls[resolved]-> Sources/App/Circle.swift:Circle.Box"))
        << test::reference_edges(g);
}

TEST(SwiftModules, AModulesNameQualifiesItsTypes) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    CodeGraph own{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(own, {{"a/Sources/Geometry/Circle.swift", circle},
                     {"b/Sources/Geometry/Circle.swift", circle},
                     {"b/Tests/GeometryTests/Use.swift", kUse}});
    EXPECT_TRUE(has_edge(own, "b/Tests/GeometryTests/Use.swift:use -calls[resolved]-> "
                              "b/Sources/Geometry/Circle.swift:Circle"))
        << test::reference_edges(own);
    CodeGraph two{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(two, {{"a/Sources/Geometry/Circle.swift", circle},
                     {"b/Sources/Geometry/Circle.swift", circle},
                     {"c/Sources/App/Use.swift", kUse}});
    EXPECT_EQ(test::reference_edges(two).find("[resolved]"), std::string::npos)
        << test::reference_edges(two);
}

TEST(SwiftModules, AFolderCalledTestsIsNoTargetOfItsOwn) {
    const std::string circle = "Sources/App/Circle.swift";
    const std::string use = "Sources/App/Tests/Helpers/Use.swift";
    const std::string edge = use + ":use -calls[resolved]-> " + circle + ":Circle";
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{circle, "struct Circle {}\n"},
                   {"Sources/Other/Circle.swift", "struct Circle {}\n"},
                   {use, "func use() { Circle() }\n"}});
    EXPECT_TRUE(has_edge(g, edge)) << test::reference_edges(g);
    // A manifest in it makes it a package, and the file its target's.
    test::feed(g, "Sources/App/Package.swift", "let package = 1\n");
    g.settle();
    EXPECT_EQ(test::reference_edges(g).find("[resolved]"), std::string::npos)
        << test::reference_edges(g);
    g.remove("Sources/App/Package.swift");
    g.settle();
    EXPECT_TRUE(has_edge(g, edge)) << test::reference_edges(g);
}

/// A manifest whose targets are written as `targets`.
std::string manifest(const std::string& targets) {
    return "import PackageDescription\nlet package = Package(\n  name: \"Shapes\",\n"
           "  products: [.library(name: \"Shapes\", targets: [\"Shapes\"])],\n  targets: [" +
           targets + "])\n";
}

// `path:` says where a target's files are, and `Sources/Core` is a folder of it then.
TEST(SwiftModules, AManifestSaysWhereATargetIs) {
    const std::map<std::string, std::string> files{
        {"Package.swift",
         manifest(".target(name: \"Shapes\", path: \"Source\", exclude: [\"Info.plist\"]),\n"
                  "Target.testTarget(name: \"ShapesTests\", dependencies: [\"Shapes\"],\n"
                  "                  path: \"./Tests/\")")},
        {"Source/Core/Circle.swift", "struct Circle {}\npublic struct Shown {}\n"},
        {"Source/Views/Use.swift", "func use() { Circle() }\n"},
        {"Tests/Deep/CircleTests.swift", "@testable import Shapes\nfunc test() { Circle() }\n"},
        {"Tests/Plain.swift",
         "import Shapes\nfunc shown() { Shown() }\nfunc hidden() { Circle() }\n"},
        {"Example/Circle.swift", "struct Circle {}\nstruct Shown {}\n"}};
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    const std::string circle = " -calls[resolved]-> Source/Core/Circle.swift:";
    EXPECT_TRUE(has_edge(g, "Source/Views/Use.swift:use" + circle + "Circle"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "Tests/Deep/CircleTests.swift:test" + circle + "Circle"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "Tests/Plain.swift:shown" + circle + "Shown"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "Tests/Plain.swift:hidden" + circle + "Circle"))
        << test::reference_edges(g);
}

// What a manifest takes out of a target is in none, wherever the target's files are.
TEST(SwiftModules, AManifestSaysWhichFilesATargetHasNot) {
    const std::string use = "import Shapes\nfunc kept() { Kept() }\nfunc unused() { Unused() }\n"
                            "func deep() { Deep() }\n";

    struct Written {
        std::string target;
        std::string dir;
    };

    for (const auto& [target, dir] : std::vector<Written>{
             {"name: \"Shapes\", path: \"Source\", exclude: [\"Unused.swift\", \"./Old/\"]",
              "Source"},
             {"name: \"Shapes\", exclude: [\"Unused.swift\", \"Old\"]", "Sources/Shapes"},
             {"name: \"Shapes\", path: \"Source\", sources: [\"Kept.swift\"]", "Source"},
             {"name: \"Shapes\", dependencies: [], sources: [\"Kept.swift\"]", "Sources/Shapes"},
             {"name: \"Shapes\", path: \".\", exclude: [\"Unused.swift\", \"Old\", \"Tests\"]", ""},
         }) {
        const auto at = dir.empty() ? "" : dir + "/";
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"Package.swift", manifest(".target(" + target + ")")},
                       {at + "Kept.swift", "public struct Kept {}\nstruct Own {}\n"},
                       {at + "Near.swift", "func near() { Own() }\n"},
                       {at + "Unused.swift", "public struct Unused {}\n"},
                       {at + "Old/Deep.swift", "public struct Deep {}\n"},
                       {"Tests/Use/Use.swift", use}});
        const auto found = test::reference_edges(g);
        EXPECT_TRUE(
            has_edge(g, "Tests/Use/Use.swift:kept -calls[resolved]-> " + at + "Kept.swift:Kept"))
            << target << "\n"
            << found;
        for (const std::string from : {"unused", "deep"}) {
            EXPECT_EQ(found.find("Use.swift:" + from + " -calls[resolved]"), std::string::npos)
                << target << "\n"
                << found;
        }
        EXPECT_EQ(has_edge(g, at + "Near.swift:near -calls[resolved]-> " + at + "Kept.swift:Own"),
                  target.find("sources:") == std::string::npos)
            << target << "\n"
            << found;
    }
}

// One whose files a manifest works out as it runs is not told, and nothing about it is certain.
TEST(SwiftModules, AListAManifestWorksOutTellsNoTarget) {
    for (const std::string list : {"exclude: unused", "sources: [\"Kept.swift\"] + more"}) {
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"Package.swift",
                        manifest(".target(name: \"Shapes\", path: \"Source\", " + list + ")")},
                       {"Source/Unused.swift", "public struct Unused {}\n"},
                       {"Tests/Use/Use.swift", "import Shapes\nfunc use() { Unused() }\n"}});
        EXPECT_EQ(test::reference_edges(g).find("[resolved]"), std::string::npos)
            << list << "\n"
            << test::reference_edges(g);
    }
}

// `path: "."` is the whole package, at the root of the workspace too, but its manifest.
TEST(SwiftModules, ATargetMayBeTheWholePackage) {
    for (const std::string at : {"", "lib/"}) {
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{at + "Package.swift",
                        manifest(".target(name: \"Shapes\", path: \".\", exclude: [\"Tests\"])")},
                       {at + "Circle.swift", "public struct Circle {}\nstruct Own {}\n"},
                       {at + "Views/Near.swift", "func near() { Own() }\nfunc of() { package }\n"},
                       {at + "Tests/ShapesTests/Use.swift",
                        "import Shapes\nfunc use() { Circle() }\nfunc hidden() { Own() }\n"}});
        const auto found = test::reference_edges(g);
        EXPECT_TRUE(
            has_edge(g, at + "Views/Near.swift:near -calls[resolved]-> " + at + "Circle.swift:Own"))
            << found;
        EXPECT_TRUE(has_edge(g, at + "Tests/ShapesTests/Use.swift:use -calls[resolved]-> " + at +
                                    "Circle.swift:Circle"))
            << found;
        EXPECT_EQ(found.find("Use.swift:hidden -calls[resolved]"), std::string::npos) << found;
        EXPECT_EQ(found.find("[resolved]-> " + at + "Package.swift:package"), std::string::npos)
            << found;
    }
}

// Of two directories one inside the other, the inner one is the file's.
TEST(SwiftModules, TheInnermostDirectoryAManifestNamesIsTheTargets) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"lib/Package.swift", manifest(".target(name: \"All\", path: \"Sources\"),"
                                               ".target(name: \"Core\", path: \"Sources/Core\")")},
                {"lib/Sources/Core/One.swift", "public func one() {}\nfunc own() {}\n"},
                {"lib/Sources/Core/Near.swift", "func near() { own() }\n"},
                {"lib/Sources/Far.swift", "import Core\nfunc far() { one() }\n"
                                          "func other() { own() }\n"}});
    const std::string into = " -calls[resolved]-> lib/Sources/Core/One.swift:";
    EXPECT_TRUE(has_edge(g, "lib/Sources/Core/Near.swift:near" + into + "own"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "lib/Sources/Far.swift:far" + into + "one"))
        << test::reference_edges(g);
    EXPECT_EQ(test::reference_edges(g).find("Far.swift:other -calls[resolved]"), std::string::npos)
        << test::reference_edges(g);
}

// The manifest is a file like any other: it is saved, it goes, and it comes after the rest.
TEST(SwiftModules, ASaveOfTheManifestMovesTheTargets) {
    const std::string at = manifest(".target(name: \"Shapes\", path: \"Source\")");
    const std::string edge = "Tests/Use.swift:use -calls[resolved]-> Source/Circle.swift:Circle";
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"Source/Circle.swift", "public struct Circle {}\n"},
                   {"Other/Circle.swift", "public struct Circle {}\n"},
                   {"Tests/Use.swift", "import Shapes\nfunc use() { Circle() }\n"}});
    EXPECT_FALSE(has_edge(g, edge));
    const auto save = [&](const std::string& path, const std::string& text) {
        test::feed(g, path, text);
        g.settle();
    };
    save("Package.swift", at);
    EXPECT_TRUE(has_edge(g, edge)) << test::reference_edges(g);
    save("Package.swift", manifest(".target(name: \"Shapes\", path: \"Other\")"));
    EXPECT_FALSE(has_edge(g, edge)) << test::reference_edges(g);
    save("Package.swift", at);
    EXPECT_TRUE(has_edge(g, edge)) << test::reference_edges(g);
    // A package inside takes the files, and gives them back.
    save("Source/Package.swift", "let package = 1\n");
    EXPECT_FALSE(has_edge(g, edge)) << test::reference_edges(g);
    g.remove("Source/Package.swift");
    g.settle();
    EXPECT_TRUE(has_edge(g, edge)) << test::reference_edges(g);
    // A file that comes is the target's as well.
    g.remove("Source/Circle.swift");
    g.settle();
    EXPECT_FALSE(has_edge(g, edge)) << test::reference_edges(g);
    save("Source/Circle.swift", "public struct Circle {}\n");
    EXPECT_TRUE(has_edge(g, edge)) << test::reference_edges(g);
    g.remove("Package.swift");
    g.settle();
    EXPECT_FALSE(has_edge(g, edge)) << test::reference_edges(g);
}

TEST(SwiftModules, AnImportOfOneDeclarationShowsThatOne) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"Sources/Geometry/Circle.swift", "public struct Circle {}\n"},
                   {"Sources/Geometry/Square.swift",
                    "public struct Square { public static func make() {} }\n"},
                   {"Sources/App/main.swift",
                    "import struct Geometry.Circle\n"
                    "func one() { Circle() }\nfunc two() { Square() }\n"
                    "func three() { Square.make() }\nfunc four() { Geometry.Square() }\n"}});
    EXPECT_TRUE(has_edge(g, "Sources/App/main.swift:one -calls[resolved]-> "
                            "Sources/Geometry/Circle.swift:Circle"))
        << test::reference_edges(g);
    for (const std::string from : {"two", "three", "four"}) {
        EXPECT_EQ(test::reference_edges(g).find("main.swift:" + from + " -calls[resolved]"),
                  std::string::npos)
            << test::reference_edges(g);
    }
}

// `import Foundation` is the SDK's unless the package depends on the other
// package here, and no file read here says so.
TEST(SwiftModules, AnotherPackagesTargetIsOnlyACandidate) {
    const std::string target = "vendor/Sources/Foundation/URL.swift";
    const auto candidate = [&](const std::string& found, const std::string& from,
                               const std::string& to) {
        return found.find(from + " -calls_candidate[heuristic of 1]-> " + target + to + "\n") !=
               std::string::npos;
    };
    for (const std::string from : {"Sources/App/main.swift", "App/main.swift"}) {
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{target, "public struct URL { public static func make() {} }\n"},
                       {from, "import Foundation\nfunc one() { URL() }\n"
                              "func two() { Foundation.URL() }\nfunc three() { URL.make() }\n"}});
        const auto found = test::reference_edges(g);
        EXPECT_EQ(found.find("[resolved]"), std::string::npos) << found;
        EXPECT_EQ(found.find("[name_unique]"), std::string::npos) << found;
        EXPECT_TRUE(candidate(found, ":one", ":URL")) << found;
        EXPECT_TRUE(candidate(found, ":two", ":URL")) << found;
        EXPECT_TRUE(candidate(found, ":three", ":URL.make")) << found;
    }
}

TEST(SwiftModules, AFileAddedToATargetReachesItsImporters) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"App/Circle.swift", "struct Circle {}\n"},
                   {"App/Use.swift", "func use() { Circle() }\n"}});
    EXPECT_TRUE(
        has_edge(g, "App/Use.swift:use -calls_candidate[heuristic of 1]-> App/Circle.swift:Circle"))
        << test::reference_edges(g);
}

// Two modules each with a Circle: a member belongs to the one in sight.
TEST(SwiftModules, MembersFollowTheModuleOfTheirType) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    const std::string circle =
        "public struct Circle {\n  public static func make() {}\n  func scale() {}\n}\n";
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

TEST(SwiftModules, AnotherTargetSeesWhatIsPublic) {
    const auto found = [](const std::string& there, const std::string& head,
                          const std::string& body) {
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"Sources/Geometry/Shapes.swift", there},
                       {"Sources/App/main.swift", head + "\nfunc use() { " + body + " }\n"}});
        const std::string from = "Sources/App/main.swift:use -calls";
        for (const auto& edge : g.dump_edges()) {
            if (edge.starts_with(from)) {
                return edge.substr(from.size(), edge.find("->") - from.size());
            }
        }
        return std::string();
    };
    const std::string certain = "[resolved]";
    const std::string plain = "import Geometry";
    const std::string testable = "@testable import Geometry";
    for (const std::string hidden : {"func f() {}", "internal func f() {}"}) {
        EXPECT_EQ(found(hidden, plain, "f()"), "") << hidden;
        EXPECT_EQ(found(hidden, plain, "Geometry.f()"), "") << hidden;
        EXPECT_EQ(found(hidden, testable, "f()"), certain) << hidden;
    }
    EXPECT_EQ(found("private func f() {}", testable, "f()"), "");
    EXPECT_EQ(found("public func f() {}", plain, "f()"), certain);
    EXPECT_EQ(found("package func f() {}", plain, "f()"), certain);
    const std::string internal = "public struct Circle { static func make() {} }";
    EXPECT_EQ(found(internal, plain, "Circle.make()"), "");
    EXPECT_EQ(found(internal, testable, "Circle.make()"), certain);
    EXPECT_EQ(
        found("public struct Circle { public static func make() {} }", plain, "Circle.make()"),
        certain);
    EXPECT_EQ(found("struct Circle { public static func make() {} }", plain, "Circle.make()"), "");
    EXPECT_EQ(found("public struct Circle {}\npublic extension Circle { static func make() {} }",
                    plain, "Circle.make()"),
              "_candidate[heuristic of 1]")
        << "the facts do not say what the extension is";
}

// `package` stops at the package: an import of another's target does not show it, neither
// by name nor on a value, whatever the type of the value shows.
TEST(SwiftModules, APackageDeclarationStaysInItsPackage) {
    const std::string there = "package func f() {}\npackage struct Square {}\n"
                              "public struct Circle {\n  public init() {}\n"
                              "  public static func make() {}\n  package static func grow() {}\n"
                              "  package func scale() {}\n  public func area() {}\n}\n";
    const std::string use = "import Geometry\n"
                            "func bare() { f() }\nfunc through() { Geometry.f() }\n"
                            "func made() { Square() }\nfunc member() { Circle.grow() }\n"
                            "func valued(c: Circle) { c.scale() }\n"
                            "func open(c: Circle) { c.area() }\n";
    const auto edges = [&](const std::string& target) {
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"Package.swift", "// swift-tools-version:5.9\n"},
                       {"vendor/Package.swift", "// swift-tools-version:5.9\n"},
                       {target, there},
                       {"Sources/App/main.swift", use}});
        return test::reference_edges(g);
    };
    const auto same = edges("Sources/Geometry/Shapes.swift");
    const auto other = edges("vendor/Sources/Geometry/Shapes.swift");
    for (const std::string from : {"bare", "through", "made", "member", "valued"}) {
        const auto line = "Sources/App/main.swift:" + from + " -calls";
        EXPECT_NE(same.find(line + "[resolved]"), std::string::npos) << from << "\n" << same;
        EXPECT_EQ(other.find(line), std::string::npos) << from << "\n" << other;
    }
    EXPECT_NE(other.find("main.swift:open -calls_candidate"), std::string::npos) << other;
}

TEST(SwiftModules, AChangedAccessLevelReachesTheCallers) {
    const std::string use = "func use() { f() }\n";
    for (const std::string now : {"private func f() {}\n", "func f() {}\n"}) {
        std::map<std::string, std::string> files{{"Sources/App/f.swift", "public func f() {}\n"},
                                                 {"Sources/App/use.swift", use},
                                                 {"Sources/Cli/main.swift", "import App\n" + use}};
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, files);
        files["Sources/App/f.swift"] = now;
        test::feed(g, "Sources/App/f.swift", now);
        g.settle();
        CodeGraph fresh{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(fresh, files);
        EXPECT_EQ(test::reference_edges(g), test::reference_edges(fresh)) << now;
    }
}

TEST(SwiftModules, AnInheritedCallCrossesFiles) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(
        g, {{"Sources/App/Base.swift", "class Base { func audit() {} }\n"},
            {"Sources/App/Derived.swift", "class Derived: Base { func save() { audit() } }\n"}});
    EXPECT_TRUE(has_edge(g, "Sources/App/Derived.swift:Derived.save -calls[resolved]-> "
                            "Sources/App/Base.swift:Base.audit"))
        << test::reference_edges(g);
}

} // namespace
