// Which files an import names, by paths alone (resolve/import_files.hpp), and Sass's partials,
// which the resolver finds by the same rules.
#include "analysis/resolve/import_files.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis {
namespace {

using Files = std::map<std::string, std::string>;
using Paths = std::vector<std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin());
    test::load(g, files);
    return test::reference_edges(g);
}

TEST(SassPartials, AModuleIsFoundInItsPartial) {
    const Files sheets{{"css/main.scss", "@use \"theme/colors\";\n@use 'base.scss';\n"},
                       {"css/theme/_colors.scss", "$red: red;\n"},
                       {"css/_base.scss", "$blue: blue;\n"}};
    const auto found = edges(sheets);
    EXPECT_NE(found.find("css/main.scss -imports[resolved]-> css/theme/_colors.scss\n"),
              std::string::npos)
        << found;
    EXPECT_NE(found.find("css/main.scss -imports[resolved]-> css/_base.scss\n"), std::string::npos)
        << found;
}

// "It's not clear which file to import", says Sass, and takes neither.
TEST(SassPartials, OfAFileAndAPartialOfItsNameNoneIsProven) {
    for (const auto& [file, partial] : {std::pair{"colors.scss", "_colors.scss"},
                                        std::pair{"colors/index.scss", "colors/_index.scss"}}) {
        const Files sheets{{"main.scss", "@use \"colors\";\n"},
                           {file, "$red: red;\n"},
                           {partial, "$red: blue;\n"}};
        const auto found = edges(sheets);
        EXPECT_EQ(found.find("main.scss -imports["), std::string::npos) << found;
    }
}

// Sass looks in a directory of the name last, and there for a partial or a file as well.
TEST(SassPartials, AnIndexOfTheDirectoryIsLast) {
    for (const std::vector<std::string>& there : {std::vector<std::string>{"colors/_index.scss"},
                                                  {"colors/index.scss"},
                                                  {"_colors.scss", "colors/_index.scss"},
                                                  {"_colors.scss", "colors/index.scss"},
                                                  {"colors.scss", "colors/_index.scss"}}) {
        Files sheets{{"main.scss", "@use \"theme/colors\";\n"}};
        for (const auto& path : there) {
            sheets["theme/" + path] = "$red: red;\n";
        }
        EXPECT_EQ(edges(sheets), "main.scss -imports[resolved]-> theme/" + there.front() + "\n");
    }
}

// With its ending the name is a file's or a partial's, and a directory called so is none of it.
TEST(SassPartials, ANameWithItsEndingIsNoDirectory) {
    for (const std::string index : {"index.scss", "_index.scss"}) {
        const Files sheets{{"main.scss", "@use \"colors.scss\";\n"},
                           {"colors.scss/" + index, "$red: red;\n"}};
        EXPECT_EQ(edges(sheets).find("main.scss -imports["), std::string::npos) << edges(sheets);
        auto partial = sheets;
        partial["_colors.scss"] = "$red: red;\n";
        EXPECT_EQ(edges(partial), "main.scss -imports[resolved]-> _colors.scss\n");
    }
}

// The import says no `_`: what waits for the partial has to be told by its name.
TEST(SassPartials, APartialThatComesLater) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin());
    test::load(g, {{"main.scss", "@use \"colors\";\n"}});
    test::feed(g, "_colors.scss", "$red: red;\n");
    g.settle();
    const auto found = test::reference_edges(g);
    EXPECT_NE(found.find("main.scss -imports[resolved]-> _colors.scss\n"), std::string::npos)
        << found;
    test::load(g, {{"far.scss", "@use \"lamps\";\n"}, {"lamps/_index.scss", "$dim: dim;\n"}});
    test::feed(g, "_lamps.scss", "$dim: dim;\n");
    g.settle();
    const auto then = test::reference_edges(g);
    EXPECT_NE(then.find("far.scss -imports[resolved]-> _lamps.scss\n"), std::string::npos) << then;
    EXPECT_EQ(then.find("far.scss -imports[resolved]-> lamps/"), std::string::npos) << then;
}

// `require` is no function, and half of PHP writes it as one.
TEST(PhpIncludes, InParenthesesAreImportsToo) {
    for (const std::string word : {"require", "require_once", "include", "include_once"}) {
        for (const std::string path :
             {"('till.php')", " (\"./till.php\")", "(__DIR__ . '/till.php')"}) {
            const auto found = edges({{"web/index.php", "<?php\n" + word + path + ";\n"},
                                      {"web/till.php", "<?php\nfunction open_till() {}\n"}});
            EXPECT_NE(found.find("web/index.php -imports[resolved]-> web/till.php\n"),
                      std::string::npos)
                << word << path << "\n"
                << found;
        }
    }
    EXPECT_EQ(edges({{"web/index.php", "<?php\nrequire($path);\nrequire('till' . $end);\n"},
                     {"web/till.php", "<?php\nfunction open_till() {}\n"}})
                  .find("-imports["),
              std::string::npos);
}

// Ruby looks for it beside the file and nowhere else: from the load path it is a LoadError.
TEST(RubyRequires, ARelativeOneIsOfTheFilesOwnDirectory) {
    const Files files{{"lib/desk/till.rb", "require_relative \"dep\"\n"},
                      {"lib/dep.rb", "class Dep; end\n"},
                      {"app/dep.rb", "class Dep; end\n"},
                      {"dep.rb", "class Dep; end\n"}};
    EXPECT_EQ(edges(files).find("-imports["), std::string::npos) << edges(files);
    auto beside = files;
    beside["lib/desk/dep.rb"] = "class Dep; end\n";
    EXPECT_NE(edges(beside).find("lib/desk/till.rb -imports[resolved]-> lib/desk/dep.rb\n"),
              std::string::npos)
        << edges(beside);
    auto loaded = files;
    loaded["lib/desk/till.rb"] = "require \"dep\"\n";
    EXPECT_NE(edges(loaded).find("lib/desk/till.rb -imports[resolved]-> lib/dep.rb\n"),
              std::string::npos)
        << edges(loaded);
}

// Blanks may stand around the dots of a name, and a line may end there.
TEST(PythonImports, WithBlanksInAName) {
    for (const std::string code :
         {"import app . till", "from app . till import open", "import app. \\\n    till as t"}) {
        const auto found =
            edges({{"main.py", code + "\n"}, {"app/till.py", "def open():\n    pass\n"}});
        EXPECT_NE(found.find("main.py -imports[resolved]-> app/till.py\n"), std::string::npos)
            << code << "\n"
            << found;
    }
}

// What a module is run for has no name, and is needed all the same.
TEST(ScriptRequires, OfEveryForm) {
    for (const std::string code :
         {"require('./till');", "try { require('./till'); } catch {}", "if (x) require('./till');",
          "require(`./till`);", "const { open } = require(`./till`);", "import(`./till`);",
          "module.require('./till');", "const till = module.require('./till');",
          "import(/* webpackChunkName: \"a\" */ './till');", "import(\n  // lazy\n  './till'\n);",
          "const { open } = await import(/* a */ /* b */ './till');", "require(/* a */ './till');",
          "const till = require(/* a */ './till');", "module.require(/* a */ `./till`);",
          "import('./till' /* a */);"}) {
        for (const std::string file : {"src/main.js", "src/main.ts", "src/main.tsx"}) {
            const auto found =
                edges({{file, code + "\n"}, {"src/till.js", "module.exports = { open() {} };\n"}});
            EXPECT_NE(found.find(file + " -imports[resolved]-> src/till.js\n"), std::string::npos)
                << code << "\n"
                << found;
        }
    }
    for (const std::string code :
         {"require(`./${name}`);", "require(name);", "import(/* './till' */ name, './till');",
          "shop.require('./till');", "function load(require) { require('./till'); }",
          "function load(module) { module.require('./till'); }"}) {
        const auto found = edges(
            {{"src/main.js", code + "\n"}, {"src/till.js", "module.exports = { open() {} };\n"}});
        EXPECT_EQ(found.find("-imports["), std::string::npos) << code << "\n" << found;
    }
}

TEST(ScriptRequires, OfJsonThatComesLater) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin());
    test::load(g, {{"src/main.js", "const cfg = require('./cfg');\n"}});
    test::feed(g, "src/cfg.json", "{\"a\": 1}\n");
    g.settle();
    const auto found = test::reference_edges(g);
    EXPECT_NE(found.find("src/main.js -imports[resolved]-> src/cfg.json\n"), std::string::npos)
        << found;
}

// Wherever a value may stand, each `require` is one import, with a name for it or without.
TEST(LuaRequires, OfEveryForm) {
    const std::vector<std::string> forms{"local t = %",
                                         "local t, u = %, 1",
                                         "local a, t = 1, %",
                                         "%",
                                         "return %",
                                         "return 1, %",
                                         "return %, 1",
                                         "%.setup({})",
                                         "%:open()",
                                         "local k = %.K",
                                         "print(%.K)",
                                         "%()",
                                         "M.t = %",
                                         "t = %",
                                         "M.a, M.b = 1, %",
                                         "local m = { till = % }",
                                         "local m = { % }",
                                         "m[%] = 1",
                                         "if % then end",
                                         "if x then % end",
                                         "x = y and %",
                                         "for _, v in % do end",
                                         "for _, v in ipairs(%) do end",
                                         "local function f() return % end",
                                         "local f = function() %.setup() end",
                                         "local function f() M.t = % end"};
    const auto filled = [](std::string form, const std::string& with) {
        return form.replace(form.find('%'), 1, with) + "\n";
    };
    const auto expect_one = [](const std::string& file, const std::string& till,
                               const std::string& code) {
        const auto found = edges({{file, code}, {till, "return { K = 1 }\n"}});
        EXPECT_NE(found.find(file + " -imports[resolved]-> " + till + "\n"), std::string::npos)
            << code << found;
        const auto facts = test::extract(file.substr(file.find('.') + 1), code);
        EXPECT_EQ(facts.imports.size(), 1U) << code;
    };
    for (const auto& form : forms) {
        for (const std::string call : {"require('app.till')", "require 'app.till'"}) {
            expect_one("main.lua", "app/till.lua", filled(form, call));
        }
        expect_one("main.luau", "app/till.luau", filled(form, "require('./app/till')"));
    }
    for (const std::string code : {"local ok, t = pcall(require, '%')", "pcall(require, '%')",
                                   "local t = vim.F.npcall(require, '%')"}) {
        expect_one("main.lua", "app/till.lua", filled(code, "app.till"));
        expect_one("main.luau", "app/till.luau", filled(code, "./app/till"));
    }
    for (const std::string code :
         {"load('app.till')", "local t = require(name)", "M.require('app.till')",
          "require('app.' .. name)", "pcall(load, 'app.till')"}) {
        const auto found = edges({{"main.lua", code + "\n"}, {"app/till.lua", "return {}\n"}});
        EXPECT_EQ(found.find("-imports["), std::string::npos) << code << "\n" << found;
    }
}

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
