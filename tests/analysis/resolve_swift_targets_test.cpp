// Which files a SwiftPM target has where its Package.swift says more than a directory: `exclude:`,
// `sources:`, and two targets that share one. What a manifest takes out is not given back by the
// default layout, `Sources/<Target>/`.
#include "../../analysis/src/resolve/file_set.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

/// The uses of a package whose manifest declares `targets`.
std::string edges(const std::string& targets, Files files) {
    files["Package.swift"] =
        "import PackageDescription\nlet package = Package(\n  name: \"Shapes\",\n  targets: [" +
        targets + "])\n";
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

/// Whether `from` calls something for certain, and then `to` where that is told.
bool sure(const std::string& found, const std::string& from, const std::string& to = {}) {
    return found.find(from + " -calls[resolved]-> " + to) != std::string::npos;
}

TEST(SwiftTargets, TheLayoutGivesNoFileBack) {
    struct Case {
        std::string targets;
        std::string dir;
        std::string out; // the file that is in no target
    };

    const std::string shapes = "Sources/Shapes/";
    for (const auto& [targets, dir, out] : std::vector<Case>{
             {".target(name: \"Shapes\", path: \"Sources/Shapes\", exclude: [\"Old.swift\"])",
              shapes, shapes + "Old.swift"},
             {".target(name: \"Shapes\", path: \"Sources/Shapes\",\n"
              "        sources: [\"Kept.swift\", \"Near.swift\"])",
              shapes, shapes + "Old.swift"},
             {".target(name: \"ShapesKit\", path: \"Sources/Shapes\", exclude: [\"Old.swift\"])",
              shapes, shapes + "Old.swift"},
             {".target(name: \"Shapes\", path: \"Source\")", "Source/", shapes + "Old.swift"},
         }) {
        const auto found =
            edges(targets, {{dir + "Kept.swift", "public struct Kept {}\nfunc own() {}\n"},
                            {dir + "Near.swift", "func near() { own() }\nfunc stale() { Old() }\n"},
                            {out, "public struct Old {}\nfunc alone() {}\n"},
                            {"Tests/Use/Use.swift", "import Shapes\nimport ShapesKit\n"
                                                    "func kept() { Kept() }\n"
                                                    "func old() { Old() }\n"}});
        EXPECT_TRUE(sure(found, "Use.swift:kept", dir + "Kept.swift:Kept\n")) << targets << found;
        EXPECT_TRUE(sure(found, "Near.swift:near", dir + "Kept.swift:own\n")) << targets << found;
        EXPECT_FALSE(sure(found, "Use.swift:old")) << targets << found;
        EXPECT_FALSE(sure(found, "Near.swift:stale")) << targets << found;
    }
    // What one target takes out may be another's.
    const auto core = edges(".target(name: \"All\", path: \"Sources\", exclude: [\"Core\"]),\n"
                            ".target(name: \"Core\")",
                            {{"Sources/Core/One.swift", "public func one() {}\n"},
                             {"Sources/Far.swift", "import Core\nfunc far() { one() }\n"}});
    EXPECT_TRUE(sure(core, "Sources/Far.swift:far", "Sources/Core/One.swift:one\n")) << core;
}

TEST(SwiftTargets, TwoOfOneDirectoryAreTwoModules) {
    const std::string tools = ".target(name: \"Tools\", path: \"Sources/Shapes\",\n"
                              "        sources: [\"Tools\"], dependencies: [\"Shapes\"])";
    for (const std::string shapes :
         {".target(name: \"Shapes\", path: \"Sources/Shapes\", sources: [\"Base\"]),\n",
          ".target(name: \"Shapes\", exclude: [\"Tools\"]),\n"}) {
        const auto found =
            edges(shapes + tools,
                  {{"Sources/Shapes/Base/Log.swift", "public struct Shown {}\nfunc log() {}\n"},
                   {"Sources/Shapes/Base/Near.swift", "func near() { log() }\n"},
                   {"Sources/Shapes/Tools/Tool.swift",
                    "import Shapes\nfunc use() { Shown() }\nfunc go() { log() }\n"}});
        const std::string log = "Sources/Shapes/Base/Log.swift:";
        EXPECT_TRUE(sure(found, "Near.swift:near", log + "log\n")) << shapes << found;
        EXPECT_TRUE(sure(found, "Tool.swift:use", log + "Shown\n")) << shapes << found;
        EXPECT_FALSE(sure(found, "Tool.swift:go")) << shapes << found; // it is `internal` there
    }
}

TEST(SwiftTargets, NilIsNoListAndAnEmptyOneHasNothing) {
    struct Case {
        std::string sources;
        bool has;
    };

    for (const auto& [sources, has] : std::vector<Case>{{"nil", true},
                                                        {" nil ", true},
                                                        {"[]", false},
                                                        {"small ? [\"Kept.swift\"] : nil", false},
                                                        {"nilFiles", false}}) {
        for (const std::string place : {"", "path: \"Source\", ", "path: nil, "}) {
            const std::string dir = place == "path: \"Source\", " ? "Source/" : "Sources/Shapes/";
            const auto target = ".target(name: \"Shapes\", " + place + "sources: " + sources + ")";
            const auto found =
                edges(target, {{dir + "Kept.swift", "public struct Kept {}\n"},
                               {"Tests/Use/Use.swift", "import Shapes\nfunc use() { Kept() }\n"}});
            EXPECT_EQ(sure(found, "Use.swift:use", dir + "Kept.swift:Kept\n"), has)
                << target << "\n"
                << found;
        }
    }
}

// Asked of every declaration that a name may mean: told anew each time, swift-nio took a quarter
// longer to index.
TEST(SwiftTargets, WhereAFileIsIsWorkedOutOnce) {
    resolve::FileSet files;
    const auto file = files.add("lib/Sources/Shapes/Kept.swift");
    const auto* home = &files.swift_home(file);
    EXPECT_EQ(home->root, "lib/Sources/Shapes");
    EXPECT_EQ(home->name, "Shapes");
    EXPECT_EQ(home->package, "lib");
    const auto more = files.add("lib/Sources/Shapes/More.swift");
    EXPECT_TRUE(files.swift_home(more).same_target(files.swift_home(file)));
    EXPECT_EQ(&files.swift_home(file), home) << "another file came: nothing moved";
}

TEST(SwiftTargets, WhereAFileIsFollowsTheManifests) {
    resolve::FileSet files;
    const auto file = files.add("App/Sources/Deep/Sources/Shapes/Kept.swift");
    EXPECT_EQ(files.swift_home(file).root, "App/Sources/Deep");
    // No target is declared: a package that starts there is enough.
    const auto manifest = files.add("App/Sources/Deep/Package.swift");
    EXPECT_EQ(files.swift_home(file).root, "App/Sources/Deep/Sources/Shapes");
    EXPECT_EQ(files.swift_home(file).package, "App/Sources/Deep");

    const resolve::SwiftTarget all{.name = "All",
                                   .dir = "App/Sources/Deep/Sources",
                                   .placed = true,
                                   .without = {},
                                   .only = {}};
    EXPECT_TRUE(files.declare("App/Sources/Deep", {all}));
    EXPECT_EQ(files.swift_home(file).root, "App/Sources/Deep/Sources");
    EXPECT_EQ(files.swift_home(file).names, std::vector<std::string>{"All"});

    files.remove(manifest);
    EXPECT_EQ(files.swift_home(file).root, "App/Sources/Deep");
}

} // namespace
