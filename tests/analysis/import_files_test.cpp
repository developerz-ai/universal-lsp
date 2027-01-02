// Which files an import names, by paths alone (resolve/import_files.hpp).
#include "analysis/resolve/import_files.hpp"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis {
namespace {

using Paths = std::vector<std::string>;

class ImportFilesTest : public ::testing::Test {
protected:
    static Paths named(const resolve::ImportFiles& files, std::string_view language,
                       std::string_view importer, std::string_view spec,
                       const std::vector<std::string_view>& taken = {}) {
        const extract::FileFacts none;
        return files
            .named({.language = language,
                    .importer = importer,
                    .spec = spec,
                    .taken = taken,
                    .facts = &none})
            .files;
    }

    resolve::ProjectConfig project_{"/w"};
};

TEST_F(ImportFilesTest, AreThoseOfTheLayoutThatIsAsked) {
    ASSERT_TRUE(
        project_.set("tsconfig.json", R"({"compilerOptions":{"paths":{"@/*":["./src/*"]}}})"));
    resolve::ImportFiles before(parse::LanguageRegistry::builtin(), project_);
    resolve::ImportFiles after(parse::LanguageRegistry::builtin(), project_);
    before.add("src/till.ts");
    after.add("src/shop/till.ts");
    for (const std::string spec : {"./till", "@/till", "./till.js"}) {
        EXPECT_EQ(named(before, "typescript", "src/a.ts", spec), Paths{"src/till.ts"}) << spec;
        EXPECT_EQ(named(after, "typescript", "src/a.ts", spec), Paths{}) << spec;
    }
    EXPECT_EQ(named(after, "typescript", "src/a.ts", "@/shop/till"), Paths{"src/shop/till.ts"});
}

// A pattern puts its `*` into each of its targets: of `other.ts` it makes other.ts.js, which no
// build has made of other.ts.
TEST_F(ImportFilesTest, OfAPackageAreNamedAsItsPatternSays) {
    ASSERT_TRUE(project_.set(
        "package.json", R"({"name":"shop","exports":{"./utils/*":{"types":"./dist/utils/*.d.ts",)"
                        R"("default":"./dist/utils/*.js"},"./main":"./dist/main.d.ts"}})"));
    resolve::ImportFiles files(parse::LanguageRegistry::builtin(), project_);
    files.add("src/utils/other.ts");
    files.add("src/main.ts");
    for (const char* importer : {"app/a.ts", "app/a.js"}) {
        const auto* language =
            std::string_view(importer).ends_with(".ts") ? "typescript" : "javascript";
        EXPECT_EQ(named(files, language, importer, "shop/utils/other"),
                  Paths{"src/utils/other.ts"});
        EXPECT_EQ(named(files, language, importer, "shop/utils/other.ts"), Paths{});
        EXPECT_EQ(named(files, language, importer, "shop/main"), Paths{"src/main.ts"});
    }
}

// Node tries `.json` after `.js`, and both before a directory. A compiler asks for the ending, so
// in its files a directory is meant before.
TEST_F(ImportFilesTest, OfAScriptMayBeJsonWithoutItsEnding) {
    const auto with = [&](std::string_view importer, const std::vector<const char*>& paths) {
        resolve::ImportFiles files(parse::LanguageRegistry::builtin(), project_);
        for (const char* path : paths) {
            files.add(path);
        }
        return named(files, importer.ends_with(".ts") ? "typescript" : "javascript", importer,
                     "./cfg");
    };
    for (const char* importer : {"src/a.js", "src/a.ts"}) {
        EXPECT_EQ(with(importer, {"src/cfg.json"}), Paths{"src/cfg.json"}) << importer;
        EXPECT_EQ(with(importer, {"src/cfg.json", "src/cfg.js"}), Paths{"src/cfg.js"}) << importer;
    }
    EXPECT_EQ(with("src/a.js", {"src/cfg.json", "src/cfg/index.js"}), Paths{"src/cfg.json"});
    EXPECT_EQ(with("src/a.ts", {"src/cfg.json", "src/cfg/index.ts"}), Paths{"src/cfg/index.ts"});
}

// `./a/` and `..` are a directory, for Node, a bundler and a compiler alike, whatever stands
// beside.
TEST_F(ImportFilesTest, OfAScriptThatSaysADirectoryAreItsIndex) {
    ASSERT_TRUE(
        project_.set("tsconfig.json", R"({"compilerOptions":{"paths":{"@/*":["./src/*"]}}})"));
    resolve::ImportFiles files(parse::LanguageRegistry::builtin(), project_);
    for (const char* path : {"src/a.ts", "src/a.json", "src/a/index.ts", "src/b.ts", "index.ts"}) {
        files.add(path);
    }
    for (const char* language : {"typescript", "javascript", "tsx"}) {
        for (const auto& [importer, spec] :
             std::vector<std::pair<const char*, const char*>>{{"src/main.ts", "./a/"},
                                                              {"src/main.ts", "@/a/"},
                                                              {"src/a/x.ts", "."},
                                                              {"src/a/x.ts", "./"},
                                                              {"src/a/q/x.ts", ".."},
                                                              {"src/a/q/x.ts", "../"},
                                                              {"src/a/q/x.ts", "../../a/"}}) {
            EXPECT_EQ(named(files, language, importer, spec), Paths{"src/a/index.ts"}) << spec;
        }
        EXPECT_EQ(named(files, language, "src/main.ts", "./a"), Paths{"src/a.ts"});
        EXPECT_EQ(named(files, language, "src/main.ts", ".."), Paths{"index.ts"});
        EXPECT_EQ(named(files, language, "src/main.ts", "./b/"), Paths{}) << "it has no directory";
    }
}

TEST_F(ImportFilesTest, OfPythonHaveTheModulesThatAreTaken) {
    resolve::ImportFiles files(parse::LanguageRegistry::builtin(), project_);
    for (const char* path : {"app/__init__.py", "app/till.py", "main.py"}) {
        files.add(path);
    }
    EXPECT_EQ(named(files, "python", "main.py", "app", {"till", "VERSION"}),
              (Paths{"app/__init__.py", "app/till.py"}));
}

// One file may be all that is here, and another thing what is meant.
TEST_F(ImportFilesTest, OfWhatIsNotClearAreAGuess) {
    resolve::ImportFiles files(parse::LanguageRegistry::builtin(), project_);
    for (const char* path : {"tools/json.py", "tools/till.py", "colors.scss", "_colors.scss",
                             "_lamps.scss", "tools/run.py"}) {
        files.add(path);
    }
    const extract::FileFacts none;
    const auto found = [&](std::string_view language, std::string_view importer,
                           std::string_view spec) {
        return files.named({.language = language,
                            .importer = importer,
                            .spec = spec,
                            .taken = {},
                            .facts = &none});
    };
    const auto json = found("python", "tools/run.py", "json");
    EXPECT_EQ(json.files, Paths{"tools/json.py"});
    EXPECT_TRUE(json.perhaps);
    EXPECT_FALSE(found("python", "tools/run.py", "till").perhaps);
    EXPECT_FALSE(found("python", "tools/run.py", "requests").perhaps) << "there is nothing";
    const auto colors = found("scss", "main.scss", "colors");
    EXPECT_EQ(colors.files, (Paths{"_colors.scss", "colors.scss"}));
    EXPECT_TRUE(colors.perhaps);
    EXPECT_FALSE(found("scss", "main.scss", "lamps").perhaps);
}

// Python looks for the directory first, so beside a package it never gets to the file.
TEST_F(ImportFilesTest, OfPythonAPackageHidesAModuleOfItsName) {
    resolve::ImportFiles files(parse::LanguageRegistry::builtin(), project_);
    for (const char* path :
         {"app/__init__.py", "app/till.py", "app/till/__init__.py", "app/lamp.py", "main.py"}) {
        files.add(path);
    }
    EXPECT_EQ(named(files, "python", "main.py", "app.till", {"open"}),
              Paths{"app/till/__init__.py"});
    EXPECT_EQ(named(files, "python", "main.py", "app", {"till", "lamp"}),
              (Paths{"app/__init__.py", "app/lamp.py", "app/till/__init__.py"}));
}

// And the file before a directory without an `__init__.py`. A file has no modules, only names.
TEST_F(ImportFilesTest, OfPythonAModuleHidesADirectoryOfItsName) {
    resolve::ImportFiles files(parse::LanguageRegistry::builtin(), project_);
    for (const char* path : {"app.py", "app/lamp.py", "app/till.py", "app/till/open.py",
                             "app/desk/open.py", "main.py"}) {
        files.add(path);
    }
    EXPECT_EQ(named(files, "python", "main.py", "app", {"lamp"}), Paths{"app.py"});
    EXPECT_EQ(named(files, "python", "main.py", "app.lamp"), Paths{});
    EXPECT_EQ(named(files, "python", "app/lamp.py", ".till", {"open"}), Paths{"app/till.py"});
    EXPECT_EQ(named(files, "python", "app/lamp.py", ".till.open"), Paths{});
    // The dots of a relative import say the directory, whatever file is beside it.
    EXPECT_EQ(named(files, "python", "app/lamp.py", ".", {"till"}), Paths{"app/till.py"});
    EXPECT_EQ(named(files, "python", "app/desk/open.py", "..", {"till"}), Paths{"app/till.py"});
    EXPECT_EQ(named(files, "python", "app/lamp.py", ".desk.open"), Paths{"app/desk/open.py"});
}

// Nor does it take a directory without an `__init__.py` while a root behind it has the file.
TEST_F(ImportFilesTest, OfPythonADirectoryOfTheRootAndAModuleBelowSrcAreAGuess) {
    resolve::ImportFiles files(parse::LanguageRegistry::builtin(), project_);
    for (const char* path : {"shop/till.py", "src/shop.py", "main.py"}) {
        files.add(path);
    }
    const extract::FileFacts none;
    const std::vector<std::string_view> taken{"till"};
    const auto found = files.named({.language = "python",
                                    .importer = "main.py",
                                    .spec = "shop",
                                    .taken = taken,
                                    .facts = &none});
    EXPECT_EQ(found.files, (Paths{"shop/till.py", "src/shop.py"}));
    EXPECT_TRUE(found.perhaps);
}

// Node refuses it, and what it says is plain all the same: a move follows it, and writes no other.
TEST_F(ImportFilesTest, OfAPackageAreFoundThoughItsExportsCloseThem) {
    ASSERT_TRUE(project_.set("p/package.json",
                             R"({"name":"p","exports":{"./*":"./src/*.js","./internal/*":null}})"));
    resolve::ImportFiles files(parse::LanguageRegistry::builtin(), project_);
    files.add("p/src/internal/till.js");
    EXPECT_EQ(named(files, "javascript", "app/a.js", "p/internal/till"),
              Paths{"p/src/internal/till.js"});
}

// What stands at the other end of an alias says whether it is a directory, not how the alias is
// spelled. One that leads out of the workspace leads to nothing in it.
TEST_F(ImportFilesTest, OfAnAliasAreWhatItsTargetSays) {
    ASSERT_TRUE(project_.set("tsconfig.json", R"({"compilerOptions":{"paths":{
        "till/":["./src/till.ts"],"src":["./src/"],"far":["../far"]}}})"));
    ASSERT_TRUE(project_.set("app/tsconfig.json", R"({"compilerOptions":{"baseUrl":"../.."}})"));
    resolve::ImportFiles files(parse::LanguageRegistry::builtin(), project_);
    for (const char* path : {"src/till.ts", "src.ts", "src/index.ts", "index.ts", "kit.ts"}) {
        files.add(path);
    }
    EXPECT_EQ(named(files, "typescript", "a.ts", "till/"), Paths{"src/till.ts"});
    EXPECT_EQ(named(files, "typescript", "a.ts", "src"), Paths{"src/index.ts"});
    EXPECT_EQ(named(files, "typescript", "a.ts", "far"), Paths{});
    EXPECT_EQ(named(files, "typescript", "app/a.ts", "kit"), Paths{});
}

// Relative to the `baseUrl` that the importer has in the end, whichever config of the chain says
// it, else to the config that has the `paths`: getPathsBasePath of TypeScript 6.0.3.
TEST_F(ImportFilesTest, OfAnAliasAreBelowTheBaseUrlOfTheWholeChain) {
    const auto set = [&](const char* path, const char* text) {
        ASSERT_TRUE(project_.set(path, text)) << path;
    };
    set("tsconfig.json",
        R"({"compilerOptions":{"baseUrl":"./src","paths":{"@of-root":["x.ts"]}}})");
    set("app/tsconfig.json",
        R"({"extends":"../tsconfig.json","compilerOptions":{"paths":{"@x":["x.ts"]}}})");
    set("web/tsconfig.json", R"({"extends":"../tsconfig.json","compilerOptions":{"baseUrl":"."}})");
    set("kit/tsconfig.json", R"({"compilerOptions":{"paths":{"@x":["x.ts"]}}})");
    set("kit/sub/tsconfig.json", R"({"extends":"../tsconfig.json"})");
    resolve::ImportFiles files(parse::LanguageRegistry::builtin(), project_);
    for (const char* path : {"src/x.ts", "app/x.ts", "web/x.ts", "kit/x.ts", "kit/sub/x.ts"}) {
        files.add(path);
    }
    EXPECT_EQ(named(files, "typescript", "app/a.ts", "@x"), Paths{"src/x.ts"});
    EXPECT_EQ(named(files, "typescript", "a.ts", "@of-root"), Paths{"src/x.ts"});
    EXPECT_EQ(named(files, "typescript", "web/a.ts", "@of-root"), Paths{"web/x.ts"});
    EXPECT_EQ(named(files, "typescript", "kit/sub/a.ts", "@x"), Paths{"kit/x.ts"});
}

// `/opt/sdk` is not the workspace's `opt/sdk`.
TEST_F(ImportFilesTest, OfAnIncludeAreNotInADirectoryOutsideOfTheWorkspace) {
    ASSERT_TRUE(project_.set("compile_commands.json",
                             R"([{"file":"src/a.c","command":"cc -I/opt/sdk -Iinc -c src/a.c"}])"));
    resolve::ImportFiles files(parse::LanguageRegistry::builtin(), project_);
    for (const char* path : {"opt/sdk/till.h", "inc/till.h", "opt/sdk/desk.h"}) {
        files.add(path);
    }
    const auto included = [&](std::string_view spec) {
        const extract::FileFacts none;
        return files
            .named({.language = "c",
                    .importer = "src/a.c",
                    .spec = spec,
                    .taken = {},
                    .angled = true,
                    .facts = &none})
            .files;
    };
    EXPECT_EQ(included("till.h"), Paths{"inc/till.h"});
    EXPECT_EQ(included("desk.h"), Paths{});
}

/// What an include of `importer` names in `project`.
Paths included(const resolve::ProjectConfig& project, std::string_view importer,
               std::string_view spec, bool angled) {
    resolve::ImportFiles files(parse::LanguageRegistry::builtin(), project);
    for (const char* path :
         {"inc/till.h", "src/till.h", "src/lamp.h", "src/math.h", "time.h", "include/time.h",
          "include/desk.h", "src/glib.h", "lib/shop/oven.h", "lib/shop/bell.h"}) {
        files.add(path);
    }
    const extract::FileFacts none;
    return files
        .named({.language = "c",
                .importer = importer,
                .spec = spec,
                .taken = {},
                .angled = angled,
                .facts = &none})
        .files;
}

// No compiler looks beside the file for `<till.h>`: the build names a directory, or the system has
// it.
TEST_F(ImportFilesTest, OfAnAngledIncludeAreThoseThatACompilerFinds) {
    EXPECT_EQ(included(project_, "src/b.c", "lamp.h", true), Paths{"src/lamp.h"})
        << "nothing else has it";
    EXPECT_EQ(included(project_, "src/b.c", "math.h", true), Paths{}) << "the system's";
    EXPECT_EQ(included(project_, "src/b.c", "math.h", false), Paths{"src/math.h"});
    EXPECT_EQ(included(project_, "src/b.c", "time.h", true), Paths{"include/time.h"});
    EXPECT_EQ(included(project_, "src/glib.h", "glib.h", true), Paths{}) << "never itself";
    EXPECT_EQ(included(project_, "lib/shop/bell.h", "shop/bell.h", true), Paths{}) << "nor so";
    EXPECT_EQ(included(project_, "src/b.c", "shop/bell.h", true), Paths{"lib/shop/bell.h"});
}

// Which of `include` and the root a build looks in first, no command here says.
TEST_F(ImportFilesTest, OfAnIncludeThatTwoDirectoriesHaveAreNoOneFile) {
    resolve::ImportFiles files(parse::LanguageRegistry::builtin(), project_);
    for (const char* path : {"include/till.h", "till.h", "include/desk.h"}) {
        files.add(path);
    }
    const extract::FileFacts none;
    const auto of = [&](std::string_view importer, std::string_view spec, bool angled) {
        return files.named({.language = "c",
                            .importer = importer,
                            .spec = spec,
                            .taken = {},
                            .angled = angled,
                            .facts = &none});
    };
    for (const bool angled : {true, false}) {
        const auto two = of("src/a.c", "till.h", angled);
        EXPECT_EQ(two.files, (Paths{"include/till.h", "till.h"}));
        EXPECT_TRUE(two.perhaps);
        EXPECT_FALSE(of("src/a.c", "desk.h", angled).perhaps);
    }
    const auto beside = of("main.c", "till.h", false);
    EXPECT_EQ(beside.files, Paths{"till.h"}) << "a compiler looks beside the file first";
    EXPECT_FALSE(beside.perhaps);
}

// A compile command says every directory that is looked in, and what they have not is of a place
// that is not indexed.
TEST_F(ImportFilesTest, OfAFileWithACompileCommandAreInItsDirectories) {
    ASSERT_TRUE(project_.set(
        "compile_commands.json",
        R"([{"directory":"/w","file":"src/a.c","command":"cc -Iinc src/a.c"},)"
        R"({"directory":"/w","file":"src/b.c","command":"cc src/b.c"},)"
        R"({"directory":"/w","file":"src/far.c","command":"cc -I/usr/inc -I/w src/far.c"}])"));
    EXPECT_EQ(included(project_, "src/a.c", "till.h", true), Paths{"inc/till.h"});
    EXPECT_EQ(included(project_, "src/a.c", "till.h", false), Paths{"src/till.h"});
    for (const char* importer : {"src/a.c", "src/b.c"}) {
        for (const char* spec : {"lamp.h", "desk.h", "time.h", "shop/oven.h"}) {
            EXPECT_EQ(included(project_, importer, spec, true), Paths{}) << importer << spec;
        }
        EXPECT_EQ(included(project_, importer, "lamp.h", false), Paths{"src/lamp.h"}) << importer;
        EXPECT_EQ(included(project_, importer, "desk.h", false), Paths{}) << importer;
    }
    EXPECT_EQ(included(project_, "src/far.c", "src/lamp.h", true), Paths{"src/lamp.h"});
    EXPECT_EQ(included(project_, "src/far.c", "lamp.h", true), Paths{});
    // A header has none, nor has a source that came since: another's are a guess, as `include` is.
    EXPECT_EQ(included(project_, "src/glib.h", "till.h", true), Paths{"inc/till.h"});
    EXPECT_EQ(included(project_, "src/new.c", "desk.h", true), Paths{"include/desk.h"});
    EXPECT_EQ(included(project_, "src/new.c", "lamp.h", true), Paths{});
}

// `-iquote` says where `"till.h"` is, before every `-I`, and nothing of `<till.h>`.
TEST_F(ImportFilesTest, OfAQuoteDirectoryAreForNoAngledInclude) {
    ASSERT_TRUE(project_.set(
        "compile_commands.json",
        R"([{"directory":"/w","file":"app/a.c","command":"cc -iquote src -Iinc app/a.c"},)"
        R"({"directory":"/w","file":"app/b.c","command":"cc -isystem src -Iinc app/b.c"},)"
        R"({"directory":"/w","file":"app/c.c","command":"cc -Iinc -iquotesrc app/c.c"}])"));
    for (const char* importer : {"app/a.c", "app/c.c"}) {
        EXPECT_EQ(included(project_, importer, "till.h", true), Paths{"inc/till.h"}) << importer;
        EXPECT_EQ(included(project_, importer, "till.h", false), Paths{"src/till.h"}) << importer;
        EXPECT_EQ(included(project_, importer, "lamp.h", true), Paths{}) << importer;
        EXPECT_EQ(included(project_, importer, "lamp.h", false), Paths{"src/lamp.h"}) << importer;
    }
    EXPECT_EQ(included(project_, "app/b.c", "till.h", true), Paths{"inc/till.h"});
    EXPECT_EQ(included(project_, "app/b.c", "lamp.h", true), Paths{"src/lamp.h"});
    // A header borrows them all, and app/b.c looks in src for both kinds.
    EXPECT_EQ(included(project_, "app/a.h", "till.h", true), Paths{"inc/till.h"});
    EXPECT_EQ(included(project_, "app/a.h", "lamp.h", true), Paths{"src/lamp.h"});
}

// Tried with GCC 16 and clang 22: both say "ignoring duplicate directory" of the `-I`.
TEST_F(ImportFilesTest, OfADirectoryThatIsTheSystemsTooAreLast) {
    ASSERT_TRUE(project_.set(
        "compile_commands.json",
        R"([{"directory":"/w","file":"app/a.c","command":"cc -Isrc -Iinc -isystem src app/a.c"}])"));
    for (const bool angled : {true, false}) {
        EXPECT_EQ(included(project_, "app/a.c", "till.h", angled), Paths{"inc/till.h"});
        EXPECT_EQ(included(project_, "app/a.c", "lamp.h", angled), Paths{"src/lamp.h"});
    }
}

// The directories of a compile command are of the file, wherever it goes.
TEST_F(ImportFilesTest, OfAMovedSourceFollowItsCompileCommand) {
    ASSERT_TRUE(
        project_.set("compile_commands.json",
                     R"([{"directory":"/w","file":"src/a.cpp","command":"c++ -Iinc src/a.cpp"},)"
                     R"({"directory":"/w","file":"src/b.cpp","command":"c++ -Ialt src/b.cpp"}])"));
    project_.move_compiled([](std::string_view path) {
        return path == "src/a.cpp" ? std::string("lib/a.cpp") : std::string(path);
    });
    EXPECT_EQ(project_.include_dirs_for("lib/a.cpp"), Paths{"inc"});
    EXPECT_EQ(project_.include_dirs_for("src/b.cpp"), Paths{"alt"});
}

TEST(ImportNames, OfPythonsLibraryAndOfTheSystem) {
    for (const char* module : {"time", "os", "asyncio"}) {
        EXPECT_TRUE(resolve::of_pythons_library(module)) << module;
    }
    for (const char* module : {"till", "", "time.sleep"}) {
        EXPECT_FALSE(resolve::of_pythons_library(module)) << module;
    }
    EXPECT_TRUE(resolve::of_the_system("stdio.h"));
    EXPECT_FALSE(resolve::of_the_system("till/open.h"));
}

} // namespace
} // namespace ulsp::analysis
