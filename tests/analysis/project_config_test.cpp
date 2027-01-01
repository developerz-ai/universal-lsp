// Build files as somebody else wrote them: nested or repeated far past what a
// tool would write. What they steer is imports, so all they may cost is imports.
#include "analysis/resolve/project_config.hpp"
#include "small_stack.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

std::string repeated(std::string_view unit, std::size_t times) {
    std::string out;
    for (std::size_t i = 0; i < times; ++i) {
        out += unit;
    }
    return out;
}

using Tried = std::vector<std::pair<std::string, std::ptrdiff_t>>;

/// The files of `name` in the order in which a project that names `conditions` tries them, each
/// with the number of its conditions that it does not name.
Tried tried(const PackageName& name, const std::vector<std::string>& conditions = {}) {
    Tried out;
    for (const auto& [file, unmet] : choices(name, conditions)) {
        out.emplace_back(file->path, unmet);
    }
    return out;
}

TEST(ProjectConfig, ExportConditionsNameTheirFirstTarget) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("p/package.json", R"({"name": "p", "exports": {
        "import": {"node": {"default": "./src/index.js"}}}})"));
    const auto* pkg = config.package_named("p");
    ASSERT_NE(pkg, nullptr);
    ASSERT_EQ(pkg->exports.size(), 1U);
    EXPECT_EQ(tried(pkg->exports[0]), (Tried{{"p/src/index.js", 0}}));
}

TEST(ProjectConfig, ExportConditionsOfItsOwnAreTold) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("p/package.json", R"({"name": "p", "exports": {
        "./*": "./src/*.js",
        "./sub/*": {"browser": {"import": "./web/*.js"}, "types": "./types/*.d.ts"},
        "./sub/a": "./a.js"}})"));
    const auto& exports = config.package_named("p")->exports;
    ASSERT_EQ(exports.size(), 3U);
    EXPECT_EQ(exports[0].name, "./sub/a");
    EXPECT_EQ(exports[1].name, "./sub/*");
    EXPECT_EQ(exports[2].name, "./*");
    EXPECT_EQ(tried(exports[1]), (Tried{{"p/types/*.d.ts", 0}, {"p/web/*.js", 1}}));
    EXPECT_EQ(tried(exports[1], {"browser"}), (Tried{{"p/web/*.js", 0}, {"p/types/*.d.ts", 0}}));
}

TEST(ProjectConfig, TheConditionsOfAProjectAreSorted) { // `choices` looks each one up
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set(
        "tsconfig.json", R"({"compilerOptions": {"customConditions": ["dev", "browser", "a"]}})"));
    const auto conditions = config.import_rules_for("src/a.ts").conditions;
    EXPECT_EQ(std::vector(conditions.begin(), conditions.end()),
              (std::vector<std::string>{"a", "browser", "dev"}));
}

TEST(ProjectConfig, EveryConditionAroundATargetIsKept) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("p/package.json", R"({"name": "p", "exports": {
        "dev": {"import": {"browser": "./web.ts"}, "default": "./server.ts"}}})"));
    const auto& name = config.package_named("p")->exports.at(0);
    EXPECT_EQ(tried(name), (Tried{{"p/server.ts", 1}, {"p/web.ts", 2}}));
    EXPECT_EQ(tried(name, {"browser"}), (Tried{{"p/web.ts", 1}, {"p/server.ts", 1}}));
}

// Each target is tried for each import of the name. Those under the fewest conditions of the
// project's own stay: what every project may take is the last to go.
TEST(ProjectConfig, TheTargetsOfAnExportAreCapped) {
    ProjectConfig config("/ws");
    std::string many;
    for (int i = 0; i < 5000; ++i) {
        const auto n = std::to_string(i);
        many += (i == 0 ? "\"c" : ", \"c") + n + "\": \"./f" + n + ".js\"";
    }
    many += R"(, "default": "./all.js")";
    ASSERT_TRUE(config.set("package.json", R"({"name": "p", "exports": {)" + many + "}}"));
    ASSERT_EQ(config.package_named("p")->exports.size(), 1U);
    const auto targets = tried(config.package_named("p")->exports[0]);
    ASSERT_EQ(targets.size(), 32U);
    EXPECT_EQ(targets[0].first, "all.js");
    EXPECT_EQ(targets[31].first, "f30.js");
}

/// Whether the project of `file` takes `other`, by the tsconfig at the root and in app/.
bool one_project(std::string_view root, std::string_view app, std::string_view file,
                 std::string_view other) {
    ProjectConfig config("/ws");
    for (const auto& [path, text] :
         {std::pair{"tsconfig.json", root}, std::pair{"app/tsconfig.json", app}}) {
        EXPECT_TRUE(text.empty() || config.set(path, text)) << text;
    }
    return config.one_project(file, other);
}

TEST(ProjectConfig, AProjectTakesTheFilesItSays) {
    constexpr std::string_view all = "{}";
    // By default all below, and the nearest that takes a file is its project.
    EXPECT_TRUE(one_project(all, "", "app/a.ts", "lib/b.ts"));
    EXPECT_FALSE(one_project(all, all, "app/a.ts", "lib/b.ts"));
    EXPECT_TRUE(one_project(all, all, "app/a.ts", "app/src/b.ts"));
    EXPECT_TRUE(one_project(all, all, "lib/a.ts", "app/b.ts")) << "the root's takes app/ too";
    EXPECT_FALSE(one_project("", all, "app/a.ts", "lib/b.ts"));
    // `files` alone is a list, and with an empty one the project is of others (`references`).
    EXPECT_FALSE(one_project(R"({"files": [], "references": []})", "", "a.ts", "b.ts"));
    EXPECT_TRUE(one_project(R"({"files": ["a.ts", "b.ts"]})", "", "a.ts", "b.ts"));
    EXPECT_FALSE(one_project(R"({"files": ["a.ts"]})", "", "a.ts", "b.ts"));
    // The patterns: a directory with all in it, `*` in one name, `**` at any depth.
    const auto takes = [&](std::string_view include, std::string_view other) {
        return one_project("", R"({"include": [)" + std::string(include) + "]}", "app/src/a.ts",
                           other);
    };
    EXPECT_TRUE(takes(R"("src")", "app/src/deep/b.ts"));
    EXPECT_TRUE(takes(R"("./src/", "../types")", "types/b.d.ts"));
    EXPECT_FALSE(takes(R"("src")", "app/lib/b.ts"));
    EXPECT_FALSE(takes(R"("src")", "app/srcs/b.ts"));
    EXPECT_TRUE(takes(R"("src/*")", "app/src/b.ts"));
    EXPECT_FALSE(takes(R"("src/*")", "app/src/deep/b.ts"));
    EXPECT_TRUE(takes(R"("**/*.d.ts", "src")", "app/b/c/d.d.ts"));
    EXPECT_TRUE(takes(R"("src/**/b/*.ts")", "app/src/b/c/b/d.ts"));
    EXPECT_FALSE(takes(R"("src/**/b/*.ts")", "app/src/b/c/d.ts"));
    EXPECT_FALSE(takes(R"("../../elsewhere", "src")", "lib/b.ts")) << "outside of the workspace";
    // What is excluded, but for what `files` names.
    constexpr std::string_view but =
        R"({"include": ["**/*"], "exclude": ["**/dist", "gen/*.ts"], "files": ["dist/own.ts"]})";
    EXPECT_FALSE(one_project("", but, "app/a.ts", "app/x/dist/b.ts"));
    EXPECT_FALSE(one_project("", but, "app/a.ts", "app/gen/b.ts"));
    EXPECT_TRUE(one_project("", but, "app/a.ts", "app/gen/deep/b.ts"));
    EXPECT_TRUE(one_project("", but, "app/a.ts", "app/dist/own.ts"));
    // The lists of the one it extends are read where that one stands.
    EXPECT_TRUE(one_project(R"({"include": ["lib"]})", R"({"extends": "../tsconfig.json"})",
                            "app/a.ts", "lib/b.ts"));
    EXPECT_FALSE(one_project(R"({"include": ["lib"]})", R"({"extends": "./tsconfig.json"})",
                             "app/a.ts", "lib/b.ts"))
        << "of itself";
}

// Without an `exclude` what a build writes is left out, as TypeScript 6.0.3 has it of each of
// these.
TEST(ProjectConfig, AProjectLeavesOutWhatItsBuildMakes) {
    const auto takes = [](std::string_view base, std::string_view config) {
        return one_project(base, config, "app/src/a.ts", "app/dist/old.d.ts");
    };
    EXPECT_TRUE(takes("", "{}"));
    EXPECT_FALSE(takes("", R"({"compilerOptions": {"outDir": "dist"}})"));
    EXPECT_FALSE(takes("", R"({"include": ["**/*"], "compilerOptions": {"outDir": "./dist/"}})"));
    EXPECT_FALSE(takes("", R"({"compilerOptions": {"outDir": "out", "declarationDir": "dist"}})"));
    EXPECT_TRUE(takes("", R"({"exclude": ["lib"], "compilerOptions": {"outDir": "dist"}})"));
    EXPECT_TRUE(takes("", R"({"exclude": [], "compilerOptions": {"outDir": "dist"}})"));
    EXPECT_TRUE(takes("", R"({"files": ["src/a.ts", "dist/old.d.ts"],
                              "compilerOptions": {"outDir": "dist"}})"));
    // Of the one it extends as well, where it says no other, and `null` is one.
    constexpr std::string_view base = R"({"compilerOptions": {"outDir": "app/dist"}})";
    EXPECT_FALSE(takes(base, R"({"extends": "../tsconfig.json"})"));
    EXPECT_TRUE(takes(base, R"({"extends": "../tsconfig.json",
                                "compilerOptions": {"outDir": null}})"));
    EXPECT_TRUE(takes(base, R"({"extends": "../tsconfig.json",
                                "compilerOptions": {"outDir": "../../out"}})"));
}

// `../tsconfig.base.json` is not read, and what the `tsconfig.json` beside it says is of others.
TEST(ProjectConfig, ATsconfigByAnotherNameIsNotTheOneBesideIt) {
    const auto app = [](std::string_view extends) {
        ProjectConfig config("/ws");
        EXPECT_TRUE(config.set("tsconfig.json", R"({"files": [], "compilerOptions": {
            "module": "nodenext", "paths": {"@/*": ["./lib/*"]}, "customConditions": ["x"]}})"));
        EXPECT_TRUE(
            config.set("app/tsconfig.json", R"({"extends": ")" + std::string(extends) + "\"}"));
        const auto rules = config.import_rules_for("app/a.ts");
        return std::tuple{config.one_project("app/a.ts", "app/b.ts"), rules.paths.size(),
                          rules.conditions.size(), config.takes_whole_paths("app/a.ts")};
    };
    const std::tuple said_there{false, std::size_t{1}, std::size_t{1}, true};
    EXPECT_EQ(app("../tsconfig.json"), said_there);
    EXPECT_EQ(app("../tsconfig"), said_there);
    const std::tuple its_own{true, std::size_t{0}, std::size_t{0}, false};
    EXPECT_EQ(app("../tsconfig.base.json"), its_own);
    EXPECT_EQ(app("../tsconfig.base"), its_own);
}

// TypeScript asks the configs above a file one after the other, and the first that takes it governs
// it. What the nearest one says is of the files that it takes, and of those that none takes.
TEST(ProjectConfig, WhatHoldsForAFileIsOfTheProjectThatTakesIt) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("tsconfig.json", R"({"include": ["app/a.ts"], "compilerOptions": {
        "module": "nodenext", "paths": {"@root": ["./lib"]}}})"));
    ASSERT_TRUE(config.set("app/tsconfig.json", R"({"exclude": ["a.ts", "c.ts"],
        "compilerOptions": {"paths": {"@app": ["./lib"]}}})"));
    const auto said = [&](std::string_view file) {
        return std::pair(config.import_rules_for(file).paths.front().first,
                         config.takes_whole_paths(file));
    };
    EXPECT_EQ(said("app/a.ts"), (std::pair{std::string("@root"), true}));
    EXPECT_EQ(said("app/b.ts"), (std::pair{std::string("@app"), false}));
    EXPECT_EQ(said("app/c.ts"), (std::pair{std::string("@app"), false}));
}

// A directory may have both. `extends` says which of them, and is not of the other one.
TEST(ProjectConfig, ATsconfigIsNotTheJsconfigBesideIt) {
    const auto config = [](std::string_view alias) {
        return R"({"files": [], "compilerOptions": {"module": "nodenext", "paths": {")" +
               std::string(alias) + R"(": ["./a"]}}})";
    };
    using Files = std::vector<std::pair<std::string, std::string>>;
    /// The alias that app/a.ts has, whether app/b.ts is of its project, and how paths are written.
    const auto app = [](const Files& files, std::string_view extends) {
        ProjectConfig project("/ws");
        for (const auto& [path, text] : files) {
            EXPECT_TRUE(project.set(path, text));
        }
        EXPECT_TRUE(
            project.set("app/tsconfig.json", R"({"extends": ")" + std::string(extends) + "\"}"));
        const auto rules = project.import_rules_for("app/a.ts");
        return std::tuple{rules.paths.empty() ? std::string() : rules.paths.front().first,
                          project.one_project("app/a.ts", "app/b.ts"),
                          project.takes_whole_paths("app/a.ts")};
    };
    const std::tuple its_own{std::string(), true, false};
    const std::pair js{std::string("base/jsconfig.json"), config("js")};
    const std::pair ts{std::string("base/tsconfig.json"), config("ts")};
    EXPECT_EQ(app({js}, "../base/tsconfig.json"), its_own);
    EXPECT_EQ(app({ts}, "../base/jsconfig.json"), its_own);
    for (const auto& both : {Files{js, ts}, Files{ts, js}}) {
        EXPECT_EQ(app(both, "../base/tsconfig.json"), (std::tuple{std::string("ts"), false, true}));
        EXPECT_EQ(app(both, "../base/jsconfig.json"), (std::tuple{std::string("js"), false, true}));
        // In their own directory the tsconfig.json counts, and without it the other one.
        ProjectConfig project("/ws");
        for (const auto& [path, text] : both) {
            EXPECT_TRUE(project.set(path, text));
        }
        EXPECT_EQ(project.import_rules_for("base/a.js").paths.front().first, "ts");
        project.remove("base/tsconfig.json");
        EXPECT_EQ(project.import_rules_for("base/a.js").paths.front().first, "js");
        project.remove("base/jsconfig.json");
        EXPECT_TRUE(project.import_rules_for("base/a.js").paths.empty());
        EXPECT_TRUE(project.one_project("base/a.js", "lib/b.js")) << "no config is left";
    }
}

TEST(ProjectConfig, WithoutATsconfigAPackageIsAProject) {
    ProjectConfig config("/ws");
    EXPECT_TRUE(config.one_project("a/x.js", "b/y.js"));
    ASSERT_TRUE(config.set("a/package.json", R"({"name": "a"})"));
    EXPECT_FALSE(config.one_project("a/x.js", "b/y.js"));
    EXPECT_TRUE(config.one_project("a/x.js", "a/lib/y.js"));
    ASSERT_TRUE(config.set("a/lib/tsconfig.json", "{}"));
    EXPECT_FALSE(config.one_project("a/x.js", "a/lib/y.js"));
}

// Read for every use of a name that another file declares for all.
TEST(ProjectConfig, APatternOfManyStarsIsReadOnce) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("tsconfig.json",
                           R"({"include": [")" + repeated("**/*a*a*a*b/", 300) + R"(**/x.ts"]})"));
    const auto deep = repeated(repeated("a", 200) + "/", 300);
    EXPECT_FALSE(config.one_project("y.ts", deep + "x.ts"));
}

TEST(ProjectConfig, ExportConditionsNestedWithoutEndNameNoTarget) {
    test::on_a_stack_of(std::size_t{1} << 20U, [] {
        ProjectConfig config("/ws");
        constexpr std::size_t depth = 200'000;
        for (const std::string& exports :
             {repeated(R"({"source":)", depth) + R"("./x.js")" + repeated("}", depth),
              R"({"./sub":)" + repeated(R"({"import":)", depth) + "{}" + repeated("}", depth) +
                  "}"}) {
            ASSERT_TRUE(config.set("package.json", R"({"name": "p", "exports": )" + exports + "}"));
            EXPECT_TRUE(config.package_named("p")->exports.empty());
        }
    });
}

TEST(ProjectConfig, AHeaderBorrowsEachIncludeDirectoryOnce) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("compile_commands.json", R"([
        {"directory": "/ws", "file": "a.c", "command": "cc -Iinc -I lib -c a.c"},
        {"directory": "/ws", "file": "b.c", "arguments": ["cc", "-Ilib", "-Iother", "-c", "b.c"]},
        {"directory": "/ws", "file": "a.c", "command": "cc -Ilate -c a.c"}])"));
    ASSERT_TRUE(config.set("sub/compile_commands.json", R"([
        {"directory": "/ws", "file": "sub/c.c", "command": "cc -Iinc -Isub/inc -c sub/c.c"}])"));
    using Dirs = std::vector<std::string>;
    EXPECT_EQ(config.include_dirs_for("a.c"), (Dirs{"inc", "lib"}));
    EXPECT_EQ(config.include_dirs_for("b.c"), (Dirs{"lib", "other"}));
    EXPECT_EQ(config.include_dirs_for("a.h"), (Dirs{"inc", "lib", "other", "late", "sub/inc"}));
    config.remove("compile_commands.json");
    EXPECT_EQ(config.include_dirs_for("a.h"), (Dirs{"inc", "sub/inc"}));
}

// An entry may be of a file that is gone, where another one moves to: that one's is meant.
TEST(ProjectConfig, AFileThatMovesKeepsItsIncludeDirectories) {
    const auto moved = [](std::string_view from, const std::string& to) {
        ProjectConfig config("/ws");
        const auto entry = [](std::string_view file, std::string_view dir) {
            return R"({"directory": "/ws", "file": ")" + std::string(file) +
                   R"(", "command": "cc -I)" + std::string(dir) + "\"}";
        };
        EXPECT_TRUE(config.set("compile_commands.json",
                               "[" + entry(from, "inc") + "," + entry(to, "alt") + "]"));
        config.move_compiled(
            [&](std::string_view path) { return path == from ? to : std::string(path); });
        return config.include_dirs_for(to);
    };
    EXPECT_EQ(moved("src/a.c", "lib/a.c"), std::vector<std::string>{"inc"});
    EXPECT_EQ(moved("lib/a.c", "src/a.c"), std::vector<std::string>{"inc"});
}

// The same where another database has the entry of the file that is gone, whichever is read first.
TEST(ProjectConfig, AFileThatMovesTakesThePlaceOfOneInAnotherDatabase) {
    for (const auto& [has, stale] : {std::pair{"build/", ""}, std::pair{"", "build/"}}) {
        ProjectConfig config("/ws");
        ASSERT_TRUE(config.set(std::string(has) + "compile_commands.json", R"([
            {"directory": "/ws", "file": "src/a.c", "command": "cc -Iinc"}])"));
        ASSERT_TRUE(config.set(std::string(stale) + "compile_commands.json", R"([
            {"directory": "/ws", "file": "lib/a.c", "command": "cc -Ialt"},
            {"directory": "/ws", "file": "lib/b.c", "command": "cc -Ialt"}])"));
        config.move_compiled([](std::string_view path) {
            return path == "src/a.c" ? std::string("lib/a.c") : std::string(path);
        });
        EXPECT_EQ(config.include_dirs_for("lib/a.c"), std::vector<std::string>{"inc"}) << has;
        EXPECT_EQ(config.include_dirs_for("lib/b.c"), std::vector<std::string>{"alt"}) << has;
    }
}

TEST(ProjectConfig, AnIncludeDirectoryMayBeTheWorkspaceItself) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("compile_commands.json", R"([
        {"directory": "/ws/build", "file": "../a.c", "command": "cc -I/ws -I/ws/inc -c ../a.c"},
        {"directory": "/ws/build", "file": "../b.c", "command": "cc -I.. -I/ws2/inc -c ../b.c"},
        {"directory": "/ws", "file": "c.c", "command": "cc -I. -I../far -I/usr/inc -c c.c -I"}])"));
    using Dirs = std::vector<std::string>;
    EXPECT_EQ(config.include_dirs_for("a.c"), (Dirs{"", "inc"}));
    EXPECT_EQ(config.include_dirs_for("b.c"), (Dirs{"", "/ws2/inc"}));
    EXPECT_EQ(config.include_dirs_for("c.c"), (Dirs{"", "/far", "/usr/inc"}));
}

// Nothing in it is indexed, and what a compiler finds there it does not look for behind it.
TEST(ProjectConfig, AnIncludeDirectoryOutsideOfTheWorkspaceKeepsItsPlace) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("compile_commands.json", R"([
        {"directory": "/ws", "file": "a.c",
         "command": "cc -isystem /usr/inc -I/opt/sdk/ -Iinc -I/usr/inc -iquote ../far -c a.c"}])"));
    using Dirs = std::vector<std::string>;
    for (const char* file : {"a.c", "a.h"}) {
        EXPECT_EQ(config.include_dirs_for(file), (Dirs{"/far", "/opt/sdk", "inc", "/usr/inc"}));
        EXPECT_EQ(config.include_dirs_for(file, true), (Dirs{"/opt/sdk", "inc", "/usr/inc"}));
        EXPECT_FALSE(config.lacks_include_dirs(file));
    }
    ASSERT_TRUE(config.set("compile_commands.json", R"([
        {"directory": "/ws", "file": "a.c", "command": "cc -I/opt/sdk -c a.c"}])"));
    EXPECT_TRUE(config.lacks_include_dirs("a.h"));
}

// `inc` of a build in /tmp/build is /tmp/build/inc, and `../ws/inc` of one beside is in here.
TEST(ProjectConfig, ARelativePathIsOfTheDirectoryTheBuildRunsIn) {
    ProjectConfig config("/srv/ws");
    ASSERT_TRUE(config.set("compile_commands.json", R"([
        {"directory": "/tmp/build", "file": "/srv/ws/src/a.c", "command": "cc -Iinc -I/srv/ws/lib"},
        {"directory": "/srv/ws-build", "file": "../ws/src/b.c", "command": "cc -I../ws/inc -Iinc"},
        {"directory": "/srv/ws/build", "file": "../src/c.c", "command": "cc -I../inc -Iinc"}])"));
    using Dirs = std::vector<std::string>;
    EXPECT_EQ(config.include_dirs_for("src/a.c"), (Dirs{"/tmp/build/inc", "lib"}));
    EXPECT_EQ(config.include_dirs_for("src/b.c"), (Dirs{"inc", "/srv/ws-build/inc"}));
    EXPECT_EQ(config.include_dirs_for("src/c.c"), (Dirs{"inc", "build/inc"}));
}

// What a response file says is not read, so such a command does not say all the directories.
TEST(ProjectConfig, ACommandWithAResponseFileIsNotWhole) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("compile_commands.json", R"([
        {"directory": "/ws", "file": "a.c", "command": "cc -Iinc @includes.rsp -c a.c"},
        {"directory": "/ws", "file": "b.c", "command": "cc -c b.c"}])"));
    EXPECT_FALSE(config.compiled("a.c"));
    EXPECT_TRUE(config.compiled("b.c"));
    EXPECT_FALSE(config.compiled("a.h"));
    EXPECT_EQ(config.include_dirs_for("a.c"), std::vector<std::string>{"inc"});
    ASSERT_TRUE(config.set("compile_commands.json", R"([
        {"directory": "/ws", "file": "b.c", "command": "cc -Ialt -c b.c"},
        {"directory": "/ws", "file": "a.c", "command": "cc -Iinc @includes.rsp -c a.c"}])"));
    EXPECT_EQ(config.include_dirs_for("a.c"), (std::vector<std::string>{"alt", "inc"}))
        << "a known limit: its own is before";
}

// Each is tried for each include: 40 000 of them took a minute for 200 small files.
TEST(ProjectConfig, IncludeDirectoriesAreCapped) {
    ProjectConfig config("/ws");
    std::string db = "[";
    std::string own = "cc";
    for (int i = 0; i < 5000; ++i) {
        const std::string n = std::to_string(i);
        db += R"({"directory": "/ws", "file": "f)" + n + R"(.c", "command": "cc -Id)" + n + "\"},";
        own += " -Io" + n;
    }
    db += R"({"directory": "/ws", "file": "own.c", "command": ")" + own + "\"}]";
    ASSERT_TRUE(config.set("compile_commands.json", db));
    EXPECT_EQ(config.include_dirs_for("a.h").size(), ProjectConfig::max_include_dirs);
    EXPECT_EQ(config.include_dirs_for("own.c").size(), ProjectConfig::max_include_dirs);
    EXPECT_EQ(config.include_dirs_for("f4999.c"), std::vector<std::string>{"d4999"});
}

// What a package closes is told from what is not read, and from a package without `exports`.
TEST(ProjectConfig, NamesThatAPackageCloses) {
    const auto closed = [](const std::string& fields) {
        ProjectConfig config("/ws");
        EXPECT_TRUE(config.set("package.json", R"({"name": "p", )" + fields + "}"));
        return config.package_named("p")->closed;
    };
    using Names = std::vector<std::string>;
    EXPECT_EQ(closed(R"("exports": {"./*": "./src/*.js", "./internal/*": null})"),
              Names{"./internal/*"});
    EXPECT_EQ(closed(R"("imports": {"#db": {"node": null, "default": null}})"), Names{"#db"});
    EXPECT_EQ(closed(R"("exports": {"./a": {"node": "./a.js", "default": null}})"), Names{});
    EXPECT_EQ(closed(R"("exports": null)"), Names{});
    EXPECT_EQ(closed(R"("main": "a.js")"), Names{});
}

TEST(ProjectConfig, WhereAPathIsWrittenWithItsEnding) {
    const auto whole = [](const std::string& options) {
        ProjectConfig config("/ws");
        EXPECT_TRUE(config.set("tsconfig.json", R"({"compilerOptions": {)" + options + "}}"));
        return config.takes_whole_paths("src/a.ts");
    };
    EXPECT_TRUE(whole(R"("module": "NodeNext")"));
    EXPECT_TRUE(whole(R"("moduleResolution": "node16")"));
    EXPECT_TRUE(whole(R"("module": "node18")"));
    EXPECT_FALSE(whole(R"("moduleResolution": "node10")"));
    EXPECT_FALSE(whole(R"("moduleResolution": "node")"));
    EXPECT_FALSE(whole(R"("module": "nodenext", "moduleResolution": "bundler")"));
    EXPECT_FALSE(whole(""));

    ProjectConfig config("/ws");
    EXPECT_FALSE(config.takes_whole_paths("a.ts"));
    ASSERT_TRUE(config.set("tsconfig.json", R"({"compilerOptions": {"module": "nodenext"}})"));
    ASSERT_TRUE(config.set("app/tsconfig.json", R"({"extends": "../tsconfig.json"})"));
    EXPECT_TRUE(config.takes_whole_paths("app/src/a.ts"));
    ASSERT_TRUE(config.set("web/tsconfig.json", R"({"extends": "./tsconfig.json"})")); // itself
    EXPECT_FALSE(config.takes_whole_paths("web/a.ts"));

    // Each option is taken from the config that says it: `module` is not `moduleResolution`.
    ASSERT_TRUE(
        config.set("tsconfig.json", R"({"compilerOptions": {"moduleResolution": "node16"}})"));
    ASSERT_TRUE(config.set("app/tsconfig.json", R"({"extends": "../tsconfig.json",
        "compilerOptions": {"module": "esnext"}})"));
    EXPECT_TRUE(config.takes_whole_paths("app/src/a.ts"));
    ASSERT_TRUE(config.set("tsconfig.json", R"({"compilerOptions": {"module": "node16"}})"));
    EXPECT_FALSE(config.takes_whole_paths("app/src/a.ts"));
}

} // namespace
} // namespace ulsp::analysis::resolve
